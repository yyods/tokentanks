package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// app is this computer's setup: a folder with config.json and a state folder. Usually this program is in there too.
//
// The state remembers which numbers were already sent, whose they are and what became of the last poll.
// It never holds a session ID or a login.
type app struct {
	home string
}

func defaultHome() string {
	dir, err := os.UserHomeDir()
	if err != nil {
		return ""
	}
	return filepath.Join(dir, ".tokentanks") // on every system, because the line in Claude Code's settings names it
}

// config reads the setup. Its errors name no folder, because a path often holds the user's name.
var errNoConfig = errors.New("not set up yet")

func (a app) config() (config, error) {
	var c config
	if a.home == "" { // or config.json of the project that Claude Code is working on would be used
		return c, errors.New("this computer names no settings folder for the user")
	}
	b, err := os.ReadFile(filepath.Join(a.home, "config.json"))
	b = bytes.TrimPrefix(b, []byte("\ufeff")) // Windows PowerShell puts this mark in front
	switch {
	case errors.Is(err, os.ErrNotExist):
		return c, errNoConfig
	case err != nil:
		return c, errors.New("config.json cannot be read")
	case json.Unmarshal(b, &c) != nil:
		return c, errors.New("config.json is not valid JSON")
	case c.Panel == "" || c.Key == "" || c.Computer == "":
		return c, errors.New(`config.json needs "panel", "key" and "computer"`)
	}
	if c.isCalled() {
		c.socket = filepath.Join(a.home, socketFile)
	} else if !strings.Contains(c.Panel, "://") {
		c.Panel = "http://" + c.Panel // the panel shows its plain IP address
	}
	return c, nil
}

// seen is what Claude Code last showed for one session. The status line writes it.
type seen struct {
	reading
	HandedAt int64 `json:"handed_at"` // Unix milliseconds: when numbers were last handed to the sender, 0: never
}

// sent is what became of a session's numbers. The background sender writes it. Without an account, the
// numbers were not sent, because it is not certain whose they are.
type sent struct {
	Identity
	reading
	At    int64  `json:"at"`              // Unix milliseconds
	Error string `json:"error,omitempty"` // empty: the panel accepted the report
	Again bool   `json:"again,omitempty"` // the sender is still there and will try again
}

// known is the last week this computer saw for one account.
type known struct {
	Identity
	reading
	At int64 `json:"at"`
}

// round is what became of the last poll: for each account "sent", or why nothing was sent.
type round struct {
	At     int64    `json:"at"` // Unix milliseconds
	Claude []string `json:"claude"`
	OpenAI string   `json:"openai"`
}

const roundFile = "poll.json"

func sessionFile(sessionID, kind string) string {
	sum := sha256.Sum256([]byte(sessionID))
	return "session-" + hex.EncodeToString(sum[:8]) + "-" + kind + ".json"
}

func accountFile(code string) string { return "account-" + code + ".json" }

func (a app) stateDir() string { return filepath.Join(a.home, "state") }

func (a app) load(name string, v any) bool {
	b, err := os.ReadFile(filepath.Join(a.stateDir(), name))
	return err == nil && json.Unmarshal(b, v) == nil
}

// save replaces a file in one step, so another copy of this program never reads half of it.
func (a app) save(name string, v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(a.stateDir(), 0o700); err != nil {
		return err
	}
	f, err := os.CreateTemp(a.stateDir(), "tmp-*")
	if err != nil {
		return err
	}
	_, err = f.Write(b)
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	// Windows does not replace a file while another program has it open, so try for a moment.
	for i := 0; err == nil && i < 20; i++ {
		if err = os.Rename(f.Name(), filepath.Join(a.stateDir(), name)); err == nil {
			return nil
		}
		time.Sleep(5 * time.Millisecond)
		err = nil
	}
	os.Remove(f.Name())
	return errors.New("cannot write to the settings folder")
}

// writable makes sure that the state can be kept. Without it, the status line would send nothing.
func (a app) writable() error {
	err := a.save("tmp-test", 0)
	os.Remove(filepath.Join(a.stateDir(), "tmp-test"))
	return err
}

// remember notes the last week this computer saw for an account.
func (a app) remember(who Identity, r reading) {
	a.save(accountFile(who.Account), known{Identity: who, reading: r, At: time.Now().UnixMilli()})
}

func (a app) knownAccounts() []known {
	var list []known
	files, _ := filepath.Glob(filepath.Join(a.stateDir(), "account-*.json"))
	for _, f := range files {
		var k known
		if a.load(filepath.Base(f), &k) {
			list = append(list, k)
		}
	}
	return list
}

// lastSent is the newest result of any session, or nil.
func (a app) lastSent() *sent {
	var newest *sent
	files, _ := filepath.Glob(filepath.Join(a.stateDir(), "session-*-sent.json"))
	for _, f := range files {
		var s sent
		if a.load(filepath.Base(f), &s) && (newest == nil || s.At > newest.At) {
			newest = &s
		}
	}
	return newest
}

// sending says whether a background sender still has work to do.
func (a app) sending() bool {
	files, _ := filepath.Glob(filepath.Join(a.stateDir(), "session-*-seen.json"))
	for _, f := range files {
		var was seen
		var done sent
		name := filepath.Base(f)
		if a.load(name, &was) && was.HandedAt != 0 && !(a.load(strings.Replace(name, "-seen", "-sent", 1), &done) && done.At >= was.HandedAt && !done.Again) {
			return true
		}
	}
	return false
}

// tidy removes the traces of sessions that ended more than a week ago.
func (a app) tidy(now time.Time) {
	files, _ := os.ReadDir(a.stateDir())
	for _, f := range files {
		name := f.Name()
		old, _ := filepath.Match("session-*", name)
		left, _ := filepath.Match("tmp-*", name)
		if info, err := f.Info(); err == nil && (old || left) && now.Sub(info.ModTime()) > week+24*time.Hour {
			os.Remove(filepath.Join(a.stateDir(), name))
		}
	}
}
