package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"net/url"
	"os"
	"os/signal"
	"path/filepath"
	"runtime/debug"
	"strings"
	"sync/atomic"
	"syscall"
	"time"
)

// The tests shorten these.
var (
	betweenHellos = time.Minute
	betweenTries  = 10 * time.Second // while the panel does not answer
	betweenLooks  = time.Minute      // for the panel's new address
	betweenRounds = 10 * time.Minute
	betweenCosts  = 6 * time.Hour // for a version of Claude Code that lets a model answer the question for the limits
)

// run keeps the panel up to date until somebody stops it (R-11), with a round of reports every 10 minutes. In between, it says
// hello (7.6). So it notices when the panel is back, or somewhere else. The panel cannot call, because a computer lets nobody in
// from outside. A server is different: there the panel calls, and a round comes as soon as it is connected (link.go).
func (a app) run(stdout, stderr io.Writer) int {
	_, err := a.config()
	if err == nil {
		var lock io.Closer
		for i := 0; ; i++ {
			if lock, err = a.lock("run.lock"); err == nil {
				defer lock.Close()
			}
			if !errors.Is(err, errRunning) || i == 10 {
				break
			}
			time.Sleep(100 * time.Millisecond) // perhaps "check" has only looked
		}
	}
	if err != nil {
		if errors.Is(err, errRunning) {
			err = errors.New("it is running already")
		}
		fmt.Fprintln(stderr, "Not started:", err)
		return 1
	}
	onlyForMe(a.home) // the device key is in there
	a.keepCrash()
	a.likeTerminal()
	stop := a.stopped()
	var from net.Listener // for those who reach the panel through this computer
	calls := &link{news: make(chan struct{}, 1)}
	var lastRound, lastLook time.Time
	var unsent atomic.Bool // of the last round
	for {
		c, err := a.config()
		look := time.Since(lastLook) >= betweenLooks
		if look {
			lastLook = time.Now()
		}
		if look && from == nil {
			switch {
			case c.isCalled():
				if from, _ = a.listenForPanel(); from != nil {
					defer from.Close()
					go calls.serve(from)
				}
			case !c.throughSSH(): // another program, or another user of this computer, may have the port
				if from, _ = net.Listen("tcp4", wayHere); from != nil {
					defer from.Close()
					go a.relay(from)
				}
			}
		}
		if err == nil {
			err = a.hello(c)
		}
		a.noteContact(err)
		if look && err != nil {
			a.search(c)
		}
		pause := betweenHellos
		switch {
		case err == errNoWay:
			pause = betweenRounds // each try would write a line into the user's terminal
		case err != nil && !c.throughSSH() && !c.isCalled():
			pause = betweenTries // the panel is off, or this computer is somewhere else
		}
		if err == nil { // otherwise nobody needs a round either
			// The clock on the wall counts, because the other one can stand still while the computer sleeps. A round that did
			// not get through does not count for long: the panel has just been away
			if since := time.Since(lastRound).Abs(); since >= betweenRounds || since >= betweenLooks && unsent.Swap(false) {
				lastRound = time.Now().Round(0)
				go func() { unsent.Store(a.round(context.Background(), stdout, stderr).unsent) }()
			}
		}
		select {
		case <-stop:
			return 0
		case <-calls.news:
		case <-time.After(pause):
		}
	}
}

const crashFile = "crash.txt"

// keepCrash keeps the text of a crash, because nobody sees what a background job prints. "check" says when that was.
func (a app) keepCrash() {
	path := filepath.Join(a.stateDir(), crashFile)
	if info, err := os.Stat(path); err == nil && info.Size() > 100_000 {
		os.Remove(path)
	}
	if f, err := os.OpenFile(path, os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o600); err == nil {
		debug.SetCrashOutput(f, debug.CrashOptions{}) // it takes a copy
		f.Close()
	}
}

const stopFile = "stop.json"

// stopped tells when this program has to end: the system says so, or setup or remove has put a file there (see stopRunning).
func (a app) stopped() <-chan os.Signal {
	os.Remove(filepath.Join(a.stateDir(), stopFile)) // it was for the one before
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, os.Interrupt, syscall.SIGTERM)
	go func() {
		for !a.load(stopFile, new(int)) {
			time.Sleep(500 * time.Millisecond)
		}
		stop <- os.Interrupt
	}()
	return stop
}

// stopRunning ends the reporter that keeps running, if there is one. It ends by itself, because a Claude Code or Codex that
// it has started may be renewing a login, and must not be broken off.
func (a app) stopRunning() error {
	if err := a.save(stopFile, 0); err != nil {
		return err
	}
	for end := time.Now().Add(30 * time.Second); time.Now().Before(end); time.Sleep(100 * time.Millisecond) {
		if lock, err := a.lock("run.lock"); err == nil {
			lock.Close()
			return nil
		}
		if !a.load(stopFile, new(int)) { // the background job has started the next one already
			return nil
		}
	}
	return errors.New("another copy of it is running and does not end")
}

var panelName = "http://tokentanks.local"

// search looks for the panel by its name when it does not answer at its address: the router may have given it another one,
// and the old one to another device. On Linux this program finds no such names, so there the command from the settings page
// has to be pasted again.
func (a app) search(c config) {
	name, err := url.Parse(panelName)
	if err != nil || c.throughSSH() || c.isCalled() {
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), sendTimeout)
	defer cancel()
	found, _ := net.DefaultResolver.LookupIP(ctx, "ip4", name.Hostname())
	for _, address := range found {
		there := c
		name.Host = strings.Replace(name.Host, name.Hostname(), address.String(), 1)
		there.Panel = name.String()
		if there == c { // it has not moved
			continue
		}
		if err := a.hello(there); err == nil {
			a.saveConfig(there)
			return
		}
	}
}

// contact is whether the panel answers this program. setup and check show it.
type contact struct {
	At    int64  `json:"at"` // Unix milliseconds: since when
	Error string `json:"error,omitempty"`
}

const contactFile = "contact.json"

func (a app) noteContact(err error) {
	now, last := contact{At: time.Now().UnixMilli()}, contact{}
	if err != nil {
		now.Error = err.Error()
	}
	if !a.load(contactFile, &last) || last.Error != now.Error || last.At < started.UnixMilli() {
		a.save(contactFile, now)
	}
}

var started = time.Now()

// hello tells the panel that this computer is there. A server also says until when its logins last. At other computers, people
// notice that by themselves.
func (a app) hello(c config) error {
	message := struct {
		V        int      `json:"v"`
		Computer string   `json:"computer"`
		Logins   []ending `json:"logins,omitempty"`
	}{V: 1, Computer: c.Computer}
	if c.isCalled() {
		message.Logins = a.endings()
	}
	status, _, err := tell(context.Background(), c, "/api/v1/computer", message)
	if err == nil && status != 204 {
		err = unexpected(status)
	}
	return err
}
