package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

// start starts a reporter that keeps running, with short times.
func (c *computer) start(limits ...string) *exec.Cmd {
	c.t.Helper()
	c.limits = append([]string{"TEST_HELLOS=50ms", "TEST_TRIES=250ms", "TEST_ROUNDS=1h"}, limits...)
	cmd := c.alone("run", "-home", c.home)
	hideWindow(cmd) // on a Mac and on Linux, killTree needs that
	if err := cmd.Start(); err != nil {
		c.t.Fatal(err)
	}
	c.t.Cleanup(func() {
		killTree(cmd)
		cmd.Wait()
	})
	return cmd
}

// firstRound waits for the reports of the usual login and of Codex.
func (c *computer) firstRound() {
	c.t.Helper()
	c.next()
	c.next()
}

// The user has signed in to more accounts, each in a folder of its own. From then on, every round reads them all, and the usual
// login is as before.
func TestSeveralAccounts(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	usual := accountCode("claude", "org-a", "owner@example.com")
	dir, second := c.signInThere("work", "second@example.com", "org-b", claudeReset+90000)
	_, third := c.signInThere("third one", "third@example.com", "org-c", claudeReset) // resets at the same time as the usual one
	os.WriteFile(filepath.Join(filepath.Dir(dir), ".DS_Store"), nil, 0o600)           // a Mac puts such files everywhere
	c.start()
	for range 2 { // the first round, and one more
		out, sent, code := c.poll()
		for _, want := range []string{usual, second, third} {
			if strings.Count(sent["claude"], `"account":"`+want+`"`) != 1 {
				t.Errorf("account %s is not in the round once: %s", want, sent["claude"])
			}
		}
		if code != 0 {
			t.Errorf("exit code %d\n%s", code, out)
		}
	}
	shown := c.check()
	for _, want := range []string{"\nClaude, another account\n  Folder         ", "work\n", "third one\n", "  Account code   " + second + "\n", "  Account code   " + third + "\n",
		" sent\n", " sent (folder work)\n", " sent (folder third one)\n"} {
		if !strings.Contains(shown, want) {
			t.Errorf("check does not show %q:\n%s", want, shown)
		}
	}
	c.reply("s", 7, claudeReset, 100)
	if r := c.next(); r.Account != usual {
		t.Errorf("the status line reported for %s", r.Account)
	}

	// Nobody has signed in there yet, or the login has ended. The others are read all the same
	c.writeTo(filepath.Join(dir, "claude.json"), `{"loggedIn":false,"authMethod":"none"}`)
	out, sent, code := c.poll()
	if strings.Count(sent["claude"], `"account":`) != 2 || code != 1 || !strings.Contains(out, "Claude work not sent: Claude Code is not signed in\n") {
		t.Errorf("exit code %d, sent %s\n%s", code, sent["claude"], out)
	}
	c.nothingPrivate(out)
}

// The panel can know another reset time for an account, for example from a report with a wrong name (D-8). In a folder of its own,
// signing in again would not help.
func TestAnotherReset(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.signInThere("work", "second@example.com", "org-b", claudeReset+90000)
	c.denies.Store(422)
	out, _, _ := c.poll()
	for _, want := range []string{
		"Claude not sent: the panel knows another reset time for this account and ignored the numbers (422); sign in again with /login. ",
		"Claude work not sent: the panel knows another weekly reset time for this account. It takes the new numbers when that week is over\n",
	} {
		if !strings.Contains(out, want) {
			t.Errorf("not %q, but:\n%s", want, out)
		}
	}
}

// Without any use in this week, there may be no numbers yet. A later round finds them.
func TestAccountWithoutNumbers(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	dir, second := c.signInThere("work", "second@example.com", "org-b", claudeReset+90000)
	c.writeTo(filepath.Join(dir, "usage.json"), usageAnswer(`{"kind":"weekly_all","percent":0,"resets_at":null,"scope":null}`, usageText))
	if out, _, code := c.poll(); code != 1 || !strings.Contains(out, "Claude work not sent: Claude names no reset time for this account") {
		t.Errorf("exit code %d\n%s", code, out)
	}
	if out := c.check(); !strings.Contains(out, "  Problem        Claude names no reset time for this account") {
		t.Errorf("check shows:\n%s", out)
	}
	c.signInThere("work", "second@example.com", "org-b", claudeReset+90000)
	if _, sent, _ := c.poll(); !strings.Contains(sent["claude"], second) {
		t.Errorf("sent %s", sent["claude"])
	}
}

// Without the panel, nothing is read. When it is back, a round follows at once.
func TestRunAwayFromThePanel(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.broken.Store(500)
	c.start("TEST_ROUNDS=1s")
	time.Sleep(1500 * time.Millisecond)
	if calls := c.read("claude.calls"); calls != "" {
		t.Errorf("Claude Code was started: %s", calls)
	}
	c.broken.Store(0)
	began := time.Now()
	c.firstRound()
	c.firstRound()
	if took := time.Since(began); took < time.Second {
		t.Errorf("two rounds within %v", took)
	}
}

// Nobody waits for an answer, so a computer says hello only once in a while. In between, it does nothing at all.
func TestHellos(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.start("TEST_HELLOS=1h")
	c.firstRound()
	time.Sleep(time.Second)
	if n := c.hellos.Load(); n != 1 {
		t.Errorf("%d hellos", n)
	}
}

func TestOnlyOneKeepsRunning(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	first := c.start()
	c.firstRound()
	out, err := c.alone("run", "-home", c.home).CombinedOutput()
	if err == nil || string(out) != "Not started: it is running already\n" {
		t.Errorf("a second one: %v\n%s", err, out)
	}

	// When it has ended, the next one can start.
	killTree(first)
	first.Wait()
	c.start()
	c.firstRound()
}

// Nobody sees a background job crash. So its last words stay, and "check" says when that was.
func TestCrash(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.limits = []string{"TEST_CRASH=300ms"}
	if out, err := c.alone("run", "-home", c.home).CombinedOutput(); err == nil {
		t.Fatalf("it did not crash:\n%s", out)
	}
	if text, _ := os.ReadFile(filepath.Join(c.home, "state", crashFile)); !strings.Contains(string(text), "panic: made up") {
		t.Errorf("no last words: %q", text)
	}
	c.limits = nil
	if out, _ := c.alone("check", "-home", c.home).CombinedOutput(); !strings.Contains(string(out), "Last crash     today") {
		t.Errorf("check says nothing about it:\n%s", out)
	}
}

func TestOnlyForMe(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.start()
	c.firstRound()
	if runtime.GOOS != "windows" {
		if info, _ := os.Stat(c.home); info.Mode().Perm() != 0o700 {
			t.Errorf("%s: mode %v", c.home, info.Mode())
		}
		return
	}
	later := filepath.Join(app{home: c.home}.loginDir(), "work") // in the end, a login is in there
	if err := os.MkdirAll(later, 0o755); err != nil {
		t.Fatal(err)
	}
	for _, path := range []string{filepath.Join(c.home, "config.json"), later} {
		rights, err := exec.Command("icacls", path).Output()
		if n := strings.Count(string(rights), ":("); err != nil || n != 3 {
			t.Errorf("%d may open it, not 3: %v\n%s", n, err, rights)
		}
	}
}
