package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"math/rand/v2"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

var someKey = "AAAAC3NzaC1lZDI1NTE5AAAAIB" + strings.Repeat("Ab+/9", 8) + "xy"

// called makes this computer a server: the panel calls it.
func (c *computer) called(limits ...string) {
	c.t.Helper()
	b, _ := json.Marshal(config{Panel: overSSH, Key: someKey, Computer: "server"})
	if err := os.WriteFile(filepath.Join(c.home, "config.json"), b, 0o600); err != nil {
		c.t.Fatal(err)
	}
	c.start(append([]string{"TEST_FAR=2s"}, limits...)...)
}

// caller is the panel, after its key has started its one command here.
type caller struct {
	*exec.Cmd
	in     io.WriteCloser
	ended  chan struct{}
	silent atomic.Bool // it still reads, but gives no more answers
}

func (p *caller) says(text string) { io.WriteString(p.in, text) }

// calls lets the panel call. It answers like the one that other computers reach by themselves.
func (c *computer) calls() *caller {
	c.t.Helper()
	return c.speaks(c.alone("panel", "-home", c.home))
}

func (c *computer) speaks(cmd *exec.Cmd) *caller {
	c.t.Helper()
	p := &caller{Cmd: cmd, ended: make(chan struct{})}
	hideWindow(p.Cmd)
	p.in, _ = p.StdinPipe()
	out, _ := p.StdoutPipe()
	if err := p.Start(); err != nil {
		c.t.Error(err)
		return p
	}
	c.t.Cleanup(func() { killTree(p.Cmd); <-p.ended })
	lines := bufio.NewScanner(out)
	if !lines.Scan() || !regexp.MustCompile(`^TokenTanks 1 1\d{9}$`).MatchString(lines.Text()) {
		c.t.Errorf("the first line: %q", lines.Text())
	}
	go func() {
		defer close(p.ended)
		for lines.Scan() {
			kind, message, _ := strings.Cut(lines.Text(), " ")
			if p.silent.Load() {
				continue
			}
			if kind != "usage" && kind != "computer" {
				c.t.Errorf("the panel does not know %q", lines.Text())
			}
			request, _ := http.NewRequest("POST", c.panel.URL+"/api/v1/"+kind, strings.NewReader(message))
			request.Header.Set("Authorization", "Bearer secret-key")
			answer, err := http.DefaultClient.Do(request)
			if err != nil { // the test is over
				return
			}
			body, _ := io.ReadAll(answer.Body)
			answer.Body.Close()
			p.says(strings.TrimSpace(fmt.Sprintf("%d %s", answer.StatusCode, body)) + "\n")
		}
		p.Wait()
	}()
	return p
}

func (p *caller) hasEnded(t *testing.T, why string) {
	t.Helper()
	select {
	case <-p.ended:
	case <-time.After(20 * time.Second):
		t.Error("the connection goes on, although", why)
	}
}

func (c *computer) test() string {
	out, _ := c.alone("test", "-home", c.home).CombinedOutput()
	return strings.TrimSpace(string(out))
}

func TestPanelCalls(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.called("TEST_LOOKS=100ms")
	c.until("the socket is there", func() bool { return exists(c.home, socketFile) })
	c.until("nobody is connected", func() bool {
		return c.test() == "The test failed: the panel is not connected to this computer at the moment"
	})
	if calls := c.read("claude.calls"); calls != "" {
		t.Error("Claude Code was asked for nobody:", calls)
	}

	// It calls, and hears everything at once
	first := c.calls()
	c.firstRound()
	if said := c.test(); said != "The panel received the test report." {
		t.Error(said)
	}
	if r := c.next(); !r.Test || r.Computer != "server" {
		t.Errorf("%+v", r)
	}
	c.reply("s", 7, claudeReset, 100)
	if r := c.next(); r.Weekly.UsedPercentage != 7 || r.Live {
		t.Errorf("the status line reported %+v", r)
	}
	if said := c.check(); !strings.Contains(said, "running, and the panel answers since") || !strings.Contains(said, `the panel calls this computer through SSH, as "server"`) {
		t.Errorf("check says:\n%s", said)
	}

	// It is somewhere else now. The old connection is dead, and nobody has noticed. The last round is young enough
	first.silent.Store(true)
	second := c.calls()
	first.hasEnded(t, "the panel has a new one")
	c.nothing("another round so soon")
	c.reply("s", 8, claudeReset, 200)
	if r := c.next(); r.Weekly.UsedPercentage != 8 {
		t.Errorf("%+v", r)
	}

	// Its answers stay away
	second.silent.Store(true)
	if said := c.test(); said != "The test failed: the panel is not connected to this computer at the moment" {
		t.Error(said)
	}
	second.hasEnded(t, "nobody answers")
	c.calls()
	c.until("it is back", func() bool { return c.test() == "The panel received the test report." })
}

// A round that did not get through comes again as soon as the panel is back, and not only ten minutes later.
func TestRoundComesAgain(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.delay", "1s")
	c.called("TEST_LOOKS=100ms")
	first := c.calls()
	c.next() // OpenAI's number. Claude's takes longer
	first.in.Close()
	first.hasEnded(t, "the panel has hung up")
	os.Remove(filepath.Join(c.bin, "usage.delay"))
	c.until("Claude's number got lost", func() bool {
		var r round
		return app{home: c.home}.load(roundFile, &r) && len(r.Claude) == 1 && r.Claude[0] == panelIsAway.Error()
	})
	c.calls()
	c.firstRound()
	c.nothing("one is enough")
}

func TestLinesThatNobodyKnows(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.called("TEST_LOOKS=100ms")
	p := c.calls()
	c.firstRound()
	noise := rand.New(rand.NewPCG(1, 2))
	for range 200 {
		line := make([]byte, noise.IntN(300))
		for i := range line {
			line[i] = byte(noise.IntN(256))
		}
		p.says(string(bytes.ReplaceAll(line, []byte("\n"), nil)) + "\n")
	}
	p.says("999 x\n204x\n 204\n204\r\nASK\n\n")
	if said := c.test(); said != "The panel received the test report." {
		t.Error("after some noise:", said)
	}
	p.says(strings.Repeat("x", 100_000))
	p.hasEnded(t, "its line has no end")
	c.calls()
	c.until("the next one works", func() bool { return c.test() == "The panel received the test report." })

	// Another program of this user comes to the socket and says nothing, or nonsense
	for _, text := range []string{"", "x", "\n", "GET / HTTP/1.1\r\n\r\n"} {
		cmd := c.alone("panel", "-home", c.home)
		cmd.Stdin = strings.NewReader(text)
		cmd.Run()
	}
	c.calls()
	c.until("it still works", func() bool { return c.test() == "The panel received the test report." })
}

func TestNothingRunsOnTheServer(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	b, _ := json.Marshal(config{Panel: overSSH, Key: someKey, Computer: "server"})
	os.WriteFile(filepath.Join(c.home, "config.json"), b, 0o600)
	c.limits = []string{"TEST_FINDS=300ms"}
	if out, err := c.alone("panel", "-home", c.home).CombinedOutput(); err == nil || string(out) != "problem The reporter does not run there\n" {
		t.Errorf("%v: %q", err, out)
	}
	if said := c.test(); said != "The test failed: the reporter does not run in the background here" {
		t.Error(said)
	}
	if said := c.check(); !strings.Contains(said, "nothing runs. Set this up again from a computer in the panel's network, with tokentanks-reporter server") {
		t.Errorf("check says:\n%s", said)
	}
	// It starts while the panel waits, for example after an update
	c.limits = nil
	time.AfterFunc(time.Second, func() { c.called() })
	c.calls()
	c.firstRound()
}

// The keys of the user must stay as they are, whatever the file looks like.
func TestKeysOfTheUser(t *testing.T) {
	if !goodKey.MatchString(someKey) {
		t.Fatal("the key for the tests is none")
	}
	other := someKey[:40] + "xyz" + someKey[43:]
	theirs := []string{"", "ssh-ed25519 AAAAC3 me@laptop\n", "ssh-ed25519 AAAAC3 me@laptop", "# TokenTanks panel\n\nssh-rsa AAAA a b TokenTanks panel\r\n",
		`restrict,command="x" ssh-ed25519 AAAA TokenTanks panel` + "\n", "#" + keyLine("AAAA") + "\n"}
	for _, old := range theirs {
		once := withKey([]byte(old), someKey)
		ended := old
		if old != "" && !strings.HasSuffix(old, "\n") {
			ended += "\n"
		}
		if string(once) != ended+keyLine(someKey)+"\n" {
			t.Errorf("%q became %q", old, once)
		}
		if twice := withKey(once, other); string(twice) != ended+keyLine(other)+"\n" {
			t.Errorf("%q became %q with another key", old, twice)
		}
		if back := withoutKey(once); string(back) != ended {
			t.Errorf("%q came back as %q", old, back)
		}
		if in := string(once) + "ssh-rsa AAAA later\n"; string(withoutKey([]byte(in))) != ended+"ssh-rsa AAAA later\n" {
			t.Errorf("a key after ours is not as before")
		}
	}

	c := newComputer(t)
	for _, name := range searched {
		t.Setenv(name, c.user)
	}
	a := app{home: c.home}
	path := filepath.Join(c.user, ".ssh", "authorized_keys")
	for _, old := range theirs {
		os.RemoveAll(filepath.Dir(path))
		if old != "" {
			os.Mkdir(filepath.Dir(path), 0o700)
			os.WriteFile(path, []byte(old), 0o600)
		}
		for range 2 {
			if err := a.letPanelIn(someKey); err != nil {
				t.Error(err)
			}
			if b, _ := os.ReadFile(path); string(b) != string(withKey([]byte(old), someKey)) {
				t.Errorf("%q became %q", old, b)
			}
		}
		if info, err := os.Stat(path); err != nil || os.PathSeparator == '/' && info.Mode().Perm() != 0o600 {
			t.Error(info, err)
		}
		// The user adds a key below ours, and their editor ends no last line. The panel's key is still there, so nothing has to change
		later := string(withKey([]byte(old), someKey)) + "ssh-rsa AAAA later"
		os.WriteFile(path, []byte(later), 0o600)
		if err := a.letPanelIn(someKey); err != nil {
			t.Error(err)
		}
		if b, _ := os.ReadFile(path); string(b) != later {
			t.Errorf("%q became %q", later, b)
		}
		os.WriteFile(path, withKey([]byte(old), someKey), 0o600)
		if _, err := a.keepPanelOut(); err != nil {
			t.Error(err)
		}
		if b, _ := os.ReadFile(path); !strings.HasPrefix(string(b), old) || len(b) > len(old)+1 {
			t.Errorf("%q came back as %q", old, b)
		}
	}
	// An older version of this program had other options. But a line that lets the key do anything must not stay unnoticed
	older := "ssh-rsa AAAA me\n" + `restrict,pty,command="~/.tokentanks/tokentanks-reporter panel" ` + keyType + " " + other + " " + keyNote + "\n"
	os.WriteFile(path, []byte(older), 0o600)
	if err := a.letPanelIn(someKey); err != nil {
		t.Error(err)
	}
	if b, _ := os.ReadFile(path); string(b) != "ssh-rsa AAAA me\n"+keyLine(someKey)+"\n" {
		t.Errorf("an older line became %q", b)
	}
	open := keyType + " " + someKey + " by hand\n"
	os.WriteFile(path, []byte(open), 0o600)
	if err := a.letPanelIn(someKey); err == nil || !strings.Contains(err.Error(), "allows more") {
		t.Error(err)
	}
	if b, _ := os.ReadFile(path); string(b) != open {
		t.Errorf("the file changed: %q", b)
	}
	for _, bad := range []string{"", "AAAA", someKey + " x", someKey[1:], strings.Replace(someKey, "IB", "IQ", 1), strings.Replace(someKey, "Ab", "\"b", 1), someKey + "\nssh-rsa AAAA"} {
		if goodKey.MatchString(bad) {
			t.Errorf("%q counts as a key", bad)
		}
	}
}

func TestOnTheInternet(t *testing.T) {
	settings := func(lines ...string) string {
		return "user me\nhostname ws1.example.net\nport 2222\n" + strings.Join(lines, "\n") + "\n"
	}
	good := whereabouts{Host: "ws1.example.net", Port: 2222, User: "me"}
	for text, want := range map[string]string{
		settings(): "", settings("proxycommand none"): "", settings("identityfile ~/.ssh/x"): "",
		settings("proxyjump other"): "only through another computer", settings("proxycommand nc %h"): "only through another computer",
		"port 22\n": "does not say", "hostname a.b\nuser x\n": "does not say",
		"hostname ws1\nuser x\nport 22\n": "only in this network", "hostname ws1.local\nuser x\nport 22\n": "only in this network",
		"hostname 192.168.1.4\nuser x\nport 22\n": "only in this network", "hostname 127.0.0.1\nuser x\nport 22\n": "only in this network",
		"hostname 2001:db8::1\nuser x\nport 22\n": "IPv6",
	} {
		there, err := onTheInternet(text)
		if want == "" && (err != nil || there != good) || want != "" && (err == nil || !strings.Contains(err.Error(), want)) {
			t.Errorf("%q: %+v, %v", text, there, err)
		}
	}
	for _, name := range []string{"ws1", "WS1.Local", "nas.lan", "server.home.arpa", "nas.fritz.box", "a.b.internal", "ws1.localdomain.", "100.64.0.1", "100.127.255.254", "10.1.2.3", "172.31.0.1"} {
		if _, err := onTheInternet("hostname " + name + "\nuser x\nport 22\n"); err == nil || !strings.Contains(err.Error(), "works only in this network, or in a VPN") {
			t.Errorf("%s: %v", name, err)
		}
	}
	for _, name := range []string{"homelan.example.net", "local.example.net", "ws1.lan.example.net", "home.example.net", "100.63.255.255", "100.128.0.1", "172.32.0.1"} {
		if there, err := onTheInternet("hostname " + name + "\nuser x\nport 22\n"); err != nil || there.Host != name {
			t.Errorf("%s: %v", name, err)
		}
	}
	if there, err := onTheInternet("hostname 203.0.113.9\r\nuser x\r\nport 22\r\n"); err != nil || there != (whereabouts{Host: "203.0.113.9", Port: 22, User: "x"}) {
		t.Errorf("%+v, %v", there, err)
	}
}

func TestKeyIn(t *testing.T) {
	for text, want := range map[string]string{
		"":                       "",
		"ssh-ed25519 " + someKey: someKey,
		"[192.168.1.4]:2222 ssh-ed25519 " + someKey + "\n": someKey,
		"ssh-ed25519 " + someKey + " root@ws1\n":           someKey,
		"ssh-ed25519":                                      "", "ssh-ed25519 AAAA": "", "ssh-rsa " + someKey: "",
	} {
		if got := keyIn([]byte(text)); got != want {
			t.Errorf("%q: %q", text, got)
		}
	}
}
