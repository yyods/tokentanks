package main

import (
	"bufio"
	"bytes"
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// A server is a computer that is always on and that SSH reaches from everywhere. The panel calls it, wherever the panel is
// (PRD 7.10): it connects over SSH with a key of its own, and that key can start nothing on the server but
// "tokentanks-reporter panel". This command only joins the connection to the reporter that runs there all the time, over a
// socket in its folder, which nobody else can open. So a round survives a lost connection.
//
// Both sides write lines. The reporter writes "usage {...}" or "computer {...}", with the messages that every computer sends
// (7.3, 7.6), and the panel answers with the status, such as "204". Neither side minds a line that it does not know.
const (
	overSSH     = "ssh" // in config.json, in place of the panel's address. Then the key is the public one of the panel
	socketFile  = "panel.sock"
	longestLine = 4096
)

var (
	farTimeout = 15 * time.Second // the panel may be on the other side of the world, behind a phone. The tests shorten it
	findsRun   = 10 * time.Second // the reporter may just be starting again, after an update
)

func (c config) isCalled() bool { return c.Panel == overSSH }

// link is the connection that the panel keeps open to this computer.
type link struct {
	one  sync.Mutex                 // one message after the other
	now  atomic.Pointer[connection] // nil: the panel is not connected
	news chan struct{}              // the panel has just connected
}

type connection struct {
	net.Conn
	answers chan []byte
	over    chan struct{}
}

// listenForPanel opens the socket. Only one reporter runs at a time, so a socket that is there is from one that has crashed.
func (a app) listenForPanel() (net.Listener, error) {
	path := filepath.Join(a.home, socketFile)
	os.Remove(path)
	return net.Listen("unix", path)
}

// serve takes everybody who comes to the socket: the panel, and other copies of this program, which have a message for it.
func (l *link) serve(listener net.Listener) {
	for {
		conn, err := listener.Accept()
		if errors.Is(err, net.ErrClosed) {
			return
		}
		if err != nil { // the computer has too many files open, for example
			time.Sleep(time.Second)
			continue
		}
		go func() {
			defer conn.Close()
			in := bufio.NewReaderSize(conn, longestLine)
			conn.SetDeadline(time.Now().Add(sendTimeout))
			first, err := in.ReadSlice('\n')
			switch {
			case err != nil:
			case string(first) == "panel\n":
				l.hold(conn, in)
			default:
				answer := l.pass(first)
				conn.SetDeadline(time.Now().Add(sendTimeout))
				conn.Write(answer)
			}
		}()
	}
}

// hold keeps a connection of the panel until it ends. The panel has only one at a time. So when a new one comes, the one
// before is dead, although this computer may not have noticed.
func (l *link) hold(conn net.Conn, in *bufio.Reader) {
	// The time is for networks in which the panel gets none from the internet
	if _, err := fmt.Fprintf(conn, "TokenTanks 1 %d\n", time.Now().Unix()); err != nil {
		return
	}
	conn.SetDeadline(time.Time{})
	this := &connection{conn, make(chan []byte, 1), make(chan struct{})}
	defer close(this.over)
	if before := l.now.Swap(this); before != nil {
		before.Close()
	}
	defer l.now.CompareAndSwap(this, nil)
	select {
	case l.news <- struct{}{}:
	default:
	}
	for {
		line, err := in.ReadSlice('\n')
		if err != nil { // it has ended, or the line is too long to be one of the panel's
			return
		}
		if answerLine.Match(line) {
			select {
			case this.answers <- bytes.Clone(line):
			default: // nobody has asked
			}
		}
	}
}

// pass hands a message to the panel and returns its answer. When there is none, the connection is dead, and the panel makes
// a new one as soon as it notices.
func (l *link) pass(message []byte) (answer []byte) {
	l.one.Lock()
	defer l.one.Unlock()
	if this := l.now.Load(); this != nil {
		select {
		case <-this.answers: // to nothing
		default:
		}
		this.SetWriteDeadline(time.Now().Add(farTimeout))
		if _, err := this.Write(message); err == nil {
			select {
			case answer = <-this.answers:
				return answer
			case <-this.over:
			case <-time.After(farTimeout):
			}
		}
		this.Close()
	}
	return []byte("502\n")
}

// panel is what the panel's key starts on a server. What it prints before the reporter's first line is one the panel leaves
// out, because the user's shell may print something, too.
func (a app) panel(stdin io.Reader, stdout io.Writer) int {
	var conn net.Conn
	var err error
	for end := time.Now().Add(findsRun); ; time.Sleep(200 * time.Millisecond) {
		if conn, err = net.Dial("unix", filepath.Join(a.home, socketFile)); err == nil || time.Now().After(end) {
			break
		}
	}
	if err != nil {
		fmt.Fprintln(stdout, "problem The reporter does not run there")
		return 1
	}
	defer conn.Close()
	fmt.Fprintln(conn, "panel")
	go func() {
		io.Copy(conn, stdin)
		conn.Close()
	}()
	io.Copy(stdout, conn)
	return 0
}

var answerLine = regexp.MustCompile(`^([1-5]\d\d)(?: ([^\r\n]+))?\n$`)

// hand gives a message to the reporter that runs here, which passes it on to the panel. So every copy of this program can
// reach the panel, and no other user of this computer.
func hand(ctx context.Context, socket, path string, message []byte) (status int, answer []byte, err error) {
	conn, err := (&net.Dialer{Timeout: sendTimeout}).DialContext(ctx, "unix", socket)
	if err != nil {
		return 0, nil, nothingRuns
	}
	defer conn.Close()
	defer context.AfterFunc(ctx, func() { conn.Close() })()
	line := []byte(nil)
	_, err = conn.Write(slices.Concat([]byte(strings.TrimPrefix(path, "/api/v1/")+" "), message, []byte("\n")))
	if err == nil {
		line, err = bufio.NewReaderSize(conn, longestLine).ReadSlice('\n')
	}
	parts := answerLine.FindSubmatch(line)
	switch {
	case ctx.Err() != nil:
		return 0, nil, panelIsAway
	case err != nil || parts == nil: // it has just ended
		return 0, nil, nothingRuns
	}
	status, _ = strconv.Atoi(string(parts[1]))
	return status, parts[2], nil
}

// ---- The panel's key on this computer

const (
	keyNote = "TokenTanks panel" // the end of the line, by which this program finds it again
	keyType = "ssh-ed25519"      // every OpenSSH has one of this kind
	// This key can start this one command, and open no terminal, no ports and no files
	keyMay = `restrict,command="exec ~/.tokentanks/tokentanks-reporter panel" `
)

// A public key, as it stands in such a file: its type once more, and 32 bytes.
var goodKey = regexp.MustCompile(`^AAAAC3NzaC1lZDI1NTE5AAAAI[A-P][A-Za-z0-9+/]{42}$`)

func keyLine(key string) string { return keyMay + keyType + " " + key + " " + keyNote }

// withoutKey takes the panel's line out of the text of ~/.ssh/authorized_keys. Every other byte stays: the keys in there let
// the user into this computer.
func withoutKey(text []byte) []byte {
	var rest []byte
	for line := range bytes.Lines(text) {
		// Another version of this program can have written other options
		ours := bytes.Contains(line, []byte(`~/.tokentanks/tokentanks-reporter panel" `)) && bytes.HasSuffix(bytes.TrimSpace(line), []byte(" "+keyNote))
		if !ours || line[0] == '#' {
			rest = append(rest, line...)
		}
	}
	return rest
}

func withKey(text []byte, key string) []byte {
	rest := withoutKey(text)
	if len(rest) > 0 && rest[len(rest)-1] != '\n' {
		rest = append(rest, '\n')
	}
	return append(rest, keyLine(key)+"\n"...)
}

func keysFile() (string, error) {
	home, err := os.UserHomeDir()
	return filepath.Join(home, ".ssh", "authorized_keys"), err
}

// letPanelIn allows the panel's key on this computer, in place of an older one.
func (a app) letPanelIn(key string) error {
	path, err := keysFile()
	if err != nil {
		return err
	}
	var want []byte
	_, err = a.change(path, func(text []byte) ([]byte, error) {
		if bytes.Contains(withoutKey(text), []byte(key)) { // the first line with a key counts
			return nil, errors.New("it is there already, in a line that allows more. Take that line out")
		}
		if now := withoutKey(text); bytes.Contains(text, []byte(keyLine(key)+"\n")) && len(text)-len(now) == len(keyLine(key))+1 {
			want = text // it is there already, once
		} else {
			want = withKey(text, key)
		}
		return want, nil
	})
	if err != nil {
		return fmt.Errorf("the panel's key does not get into ~/.ssh/authorized_keys: %w", err)
	}
	if now, err := os.ReadFile(path); err != nil || !bytes.Equal(now, want) {
		return errors.New("~/.ssh/authorized_keys is not as expected. A copy from before is in ~/.tokentanks/backup")
	}
	return nil
}

func (a app) keepPanelOut() (was bool, err error) {
	path, err := keysFile()
	if err != nil {
		return false, err
	}
	return a.change(path, func(text []byte) ([]byte, error) { return withoutKey(text), nil })
}
