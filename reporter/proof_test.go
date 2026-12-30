package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"

	"tokentanks/reporter/internal/standin"
)

// proving lets a stand-in for the panel also prove that it knows the key "k".
func proving(then http.HandlerFunc) http.Handler {
	panel := standin.Handler("k", io.Discard)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/api/v1/proof" {
			panel.ServeHTTP(w, r)
		} else {
			then(w, r)
		}
	})
}

// strangers are devices that are not the panel, and what they answer to a riddle.
var strangers = map[string]func(riddle string) (status int, answer string){
	"says yes to everything":   func(string) (int, string) { return 204, "" },
	"has a web page":           func(string) (int, string) { return 200, "<!DOCTYPE html><title>Printer</title>" },
	"knows no such page":       func(string) (int, string) { return 404, "" },
	"wants a password":         func(string) (int, string) { return 401, "" },
	"is busy":                  func(string) (int, string) { return 503, "" },
	"leads to another page":    func(string) (int, string) { return 301, "" },
	"answers something else":   func(string) (int, string) { return 200, `{"status":"ok"}` },
	"gives the riddle back":    func(riddle string) (int, string) { return 200, `{"proof":"` + riddle + `"}` },
	"gives an empty proof":     func(string) (int, string) { return 200, `{"proof":""}` },
	"knows no key":             func(riddle string) (int, string) { return 200, `{"proof":"` + solve(riddle, "") + `"}` },
	"is somebody else's panel": func(riddle string) (int, string) { return 200, `{"proof":"` + solve(riddle, "other") + `"}` },
	"has the proof for another": func(string) (int, string) {
		return 200, `{"proof":"` + solve(strings.Repeat("0", 32), "secret-key") + `"}`
	},
}

// stranger starts one. What it hears is nothing but riddles, each another one.
func stranger(t *testing.T, answers func(string) (int, string)) (address string, asked func() int) {
	t.Helper()
	var mu sync.Mutex
	riddles := map[string]bool{}
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		b, _ := io.ReadAll(r.Body)
		var is struct{ Riddle string }
		json.Unmarshal(b, &is)
		mu.Lock()
		if r.URL.Path != "/api/v1/proof" || len(b) != 51 || riddles[is.Riddle] || strings.Contains(fmt.Sprint(r.Header, string(b)), "secret-key") {
			t.Errorf("a stranger got %s %v %s", r.URL, r.Header, b)
		}
		riddles[is.Riddle] = true
		mu.Unlock()
		status, answer := answers(is.Riddle)
		w.Header().Set("Location", "/")
		w.WriteHeader(status)
		io.WriteString(w, answer)
	}))
	t.Cleanup(s.Close)
	return s.URL, func() int {
		mu.Lock()
		defer mu.Unlock()
		return len(riddles)
	}
}

func TestStrangers(t *testing.T) {
	t.Parallel()
	for name, answers := range strangers {
		address, asked := stranger(t, answers)
		c := config{Panel: address, Key: "secret-key", Computer: "laptop"}
		for range 2 {
			if err := post(t.Context(), c, testReport()); err != errStranger {
				t.Errorf("%s: %v", name, err)
			}
		}
		if err := (app{}).hello(c); err != errStranger {
			t.Errorf("%s: a hello: %v", name, err)
		}
		if asked() != 3 {
			t.Errorf("%s: asked %d times", name, asked())
		}
	}
}

// A proof holds for a while, so the reporter does not ask twice for each message. Not parallel: the others have proofs of
// their own meanwhile.
func TestProofLasts(t *testing.T) {
	proofs, answer := 0, "204"
	panel := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/api/v1/proof" {
			proofs++
		}
		proving(func(w http.ResponseWriter, r *http.Request) {
			status, text, _ := strings.Cut(answer, " ")
			n, _ := strconv.Atoi(status)
			w.WriteHeader(n)
			io.WriteString(w, text)
		}).ServeHTTP(w, r)
	}))
	defer panel.Close()
	c := config{Panel: panel.URL, Key: "k", Computer: "c"}
	later := func(d time.Duration) func() { return func() { proved.at = proved.at.Add(-d) } }
	now := later(0)
	for i, step := range []struct {
		what   string
		before func()
		answer string
		proofs int
	}{
		{"the first message", now, "204", 1},
		{"the next one", now, "204", 1},
		{"one that the panel does not like", now, "409", 1},
		{"or knows better", now, "422", 1},
		{"after 20 seconds", later(20 * time.Second), "204", 1},
		{"after 20 more. Whoever says yes to everything could go on for ever", later(20 * time.Second), "204", 2},
		{"after the clock was set back", later(-proofLasts - time.Second), "204", 3},
		{"the panel is busy", now, "503", 3},
		{"after an error", now, "204", 4},
		{"the key is no longer right", now, "401", 4},
		// In another network, before the panel has been missed
		{"a device that knows no such page", now, "404", 5},
		{"it gets nothing but a riddle", now, "404", 6},
		{"one that leads to another page", now, "301", 7},
		{"one with a web page", now, "200 <!DOCTYPE html>", 8},
		{"one that is broken", now, "500", 9},
		{"the panel again", now, "200 {}", 10},
		{"and again", now, "204", 10},
		{"another key", func() { c.Key = "x" }, "204", 11},
		{"the right one again: its proof still holds", func() { c.Key = "k" }, "204", 11},
	} {
		step.before()
		answer = step.answer
		if post(context.Background(), c, Report{}); proofs != step.proofs {
			t.Errorf("%d, %s: %d proofs, want %d", i, step.what, proofs, step.proofs)
		}
	}
}

// The riddle must not use up the time for the message.
func TestSlowPanel(t *testing.T) {
	t.Parallel()
	panel := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		time.Sleep(sendTimeout * 6 / 10)
		proving(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(204) }).ServeHTTP(w, r)
	}))
	defer panel.Close()
	if err := post(t.Context(), config{Panel: panel.URL, Key: "k", Computer: "c"}, Report{}); err != nil {
		t.Error(err)
	}
}

// A device in the panel's place must not be able to start one Claude Code after the other.
func TestStrangerStartsNothing(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	address, asked := stranger(t, strangers["says yes to everything"])
	c.setPanel(address)
	c.start("TEST_TRIES=5ms", "TEST_LOOKS=100ms", "TEST_NAME="+address)
	c.until("it tries again and again", func() bool { return asked() > 5 })
	if calls := c.read("claude.calls") + c.read("codex.calls"); calls != "" {
		t.Error("it has started", calls)
	}
}

func TestPanelHasAnotherAddress(t *testing.T) {
	t.Parallel()
	for name, answers := range map[string]func(string) (int, string){
		"nobody is there any more": nil, "a printer has the old one": strangers["has a web page"], "or a camera": strangers["wants a password"],
	} {
		t.Run(name, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			old := "http://127.0.0.2:1"
			if answers != nil {
				old, _ = stranger(t, answers)
			}
			c.setPanel(old)
			c.start("TEST_LOOKS=100ms", "TEST_NAME="+strings.Replace(c.panel.URL, "127.0.0.1", "localhost", 1))
			c.firstRound()
			// The address is kept, not the name: it still works where nobody finds names
			if now, _ := (app{home: c.home}).config(); now != (config{Panel: c.panel.URL, Key: "secret-key", Computer: "laptop"}) {
				t.Errorf("%+v", now)
			}
		})
	}
	t.Run("in another network, a stranger has its name", func(t *testing.T) {
		t.Parallel()
		c := newComputer(t)
		c.setPanel("http://127.0.0.2:1")
		address, asked := stranger(t, strangers["says yes to everything"])
		c.start("TEST_LOOKS=100ms", "TEST_NAME="+address)
		c.until("it looks there again and again", func() bool { return asked() > 2 })
		if now, _ := (app{home: c.home}).config(); now.Panel != "http://127.0.0.2:1" {
			t.Errorf("%+v", now)
		}
	})
}

// What a terminal has set, also when the user's files print something and set it only for a person.
func TestInTerminal(t *testing.T) {
	if _, err := os.Stat("/bin/bash"); err != nil {
		t.Skip("no bash here")
	}
	home := t.TempDir()
	os.WriteFile(home+"/.profile", []byte("echo Welcome\n. ~/.bashrc\n"), 0o600)
	os.WriteFile(home+"/.bashrc", []byte("case $- in *i*) ;; *) return;; esac\nexport HTTPS_PROXY='http://proxy:3128'\nexport no_proxy=$'a\\nb'\nexport OTHER=1\n"+
		"PATH=$PATH:/extra\necho 'PATH=wrong'\n"), 0o600)
	t.Setenv("HOME", home)
	t.Setenv("PATH", "/usr/bin:/bin")
	t.Setenv("SHELL", "/bin/bash")
	t.Setenv("HTTPS_PROXY", "")
	got := inTerminal()
	if len(got) != 3 || got["HTTPS_PROXY"] != "http://proxy:3128" || got["no_proxy"] != "a\nb" || !strings.HasSuffix(got["PATH"], ":/extra") {
		t.Errorf("%q", got)
	}
	os.WriteFile(home+"/.bashrc", []byte("sleep 60\n"), 0o600)
	shellTime = time.Second
	start := time.Now()
	if got := inTerminal(); len(got) != 0 || time.Since(start) > 5*time.Second {
		t.Errorf("a file that never ends: %q after %v", got, time.Since(start))
	}
	t.Setenv("SHELL", "")
	if got := inTerminal(); len(got) != 0 {
		t.Errorf("no shell: %q", got)
	}
}

// Setting up a workstation again takes over what its terminals have now, and forgets the rest.
func TestTerminalOverSSH(t *testing.T) {
	if _, err := os.Stat("/bin/bash"); err != nil {
		t.Skip("no bash here")
	}
	home := t.TempDir()
	for _, name := range fromTerminal {
		t.Setenv(name, "")
	}
	t.Setenv("HOME", home)
	t.Setenv("PATH", "/usr/bin:/bin")
	a := app{home: home}
	for _, step := range []struct{ shell, profile, proxy string }{
		{"/bin/bash", "export https_proxy=http://old:3128", "http://old:3128"}, {"", "", "http://old:3128"}, {"/bin/bash", "", ""},
	} {
		t.Setenv("SHELL", step.shell)
		os.WriteFile(home+"/.profile", []byte(step.profile+"\n"), 0o600)
		a.saveTerminal(true)
		var now map[string]string
		if a.load(terminalFile, &now); now["PATH"] == "" || now["https_proxy"] != step.proxy {
			t.Errorf("%+v: %q", step, now)
		}
	}
}
