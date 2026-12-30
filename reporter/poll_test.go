package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// poll runs one round. It returns what the terminal shows, the reports by provider and the exit code.
func (c *computer) poll() (out string, sent map[string]string, code int) {
	c.t.Helper()
	cmd := c.alone("poll", "-home", c.home)
	b, err := cmd.CombinedOutput()
	if err != nil && !errors.As(err, new(*exec.ExitError)) {
		c.t.Fatal(err)
	}
	sent = map[string]string{}
	for len(c.reports) > 0 { // all are here, because poll waits for the panel's answers
		body := <-c.reports
		var r Report
		json.Unmarshal([]byte(body), &r)
		sent[r.Provider] += body
	}
	return string(b), sent, cmd.ProcessState.ExitCode()
}

func (c *computer) check() string {
	c.t.Helper()
	b, err := c.alone("check", "-home", c.home).CombinedOutput()
	if err != nil {
		c.t.Fatalf("%v\n%s", err, b)
	}
	return string(b)
}

func TestPoll(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.json", strings.Replace(c.read("usage.json"), `"limits":[`, `"limits":[{"kind":"session","percent":30,"resets_at":"2026-12-26T18:00:00+00:00","scope":null},`, 1))
	out, sent, code := c.poll()
	if want := fmt.Sprintf(`{"v":1,"provider":"claude","account":%q,"email":"owner@example.com","plan":"Ultra","computer":"laptop",`+
		`"weekly":{"used_percentage":6,"resets_at":%d},"five_hour":{"used_percentage":30,"resets_at":1798308000},"live":true,"fable":{"used_percentage":1,"resets_at":%d}}`,
		accountCode("claude", "org-a", "owner@example.com"), claudeReset, claudeReset); sent["claude"] != want {
		t.Errorf("Claude:\ngot  %s\nwant %s", sent["claude"], want)
	}
	if want := fmt.Sprintf(`{"v":1,"provider":"openai","account":%q,"email":"owner@example.com","plan":"Pro 200","computer":"laptop",`+
		`"weekly":{"used_percentage":37,"resets_at":%d},"live":true}`, accountCode("openai", codexAccID), openaiReset); sent["openai"] != want {
		t.Errorf("OpenAI:\ngot  %s\nwant %s", sent["openai"], want)
	}
	if want := "Sent: Claude ow…@example.com, " + limitText(Window{6, claudeReset}) + "\nSent: OpenAI ow…@example.com, " + limitText(Window{37, openaiReset}) + "\n"; out != want || code != 0 {
		t.Errorf("exit code %d\ngot  %s\nwant %s", code, out, want)
	}
	if calls := c.read("claude.calls"); !strings.HasPrefix(calls, "--version\nauth status\n-p /usage ") || !strings.HasSuffix(calls, "\nauth status\n") {
		t.Errorf("claude was started for:\n%s", calls)
	}
	shown := c.check()
	if _, panel, _ := strings.Cut(shown, "\nPanel\n"); !strings.Contains(panel, "  Last poll      ") || strings.Count(panel, " sent\n") != 2 {
		t.Errorf("check does not show the last round:\n%s", shown)
	}
	c.nothingPrivate(out, shown)

	// The account is known now, so the status line does not have to ask /usage for its week.
	c.reply("s", 7, claudeReset, 100)
	if r := c.next(); r.Weekly.UsedPercentage != 7 || r.Live || r.Fable != nil {
		t.Errorf("report of the status line: %+v", r)
	}
	if calls := c.read("claude.calls"); strings.Count(calls, "/usage") != 2 { // poll and check
		t.Errorf("claude was started for:\n%s", calls)
	}
}

// Nobody knows whose numbers these are when the user signs in to another account just then.
func TestAccountChangesDuringPoll(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("claude.next.json", strings.ReplaceAll(c.read("claude.json"), "org-a", "org-b"))
	if out, sent, code := c.poll(); sent["claude"] != "" || sent["openai"] == "" || code != 1 || !strings.Contains(out, "Claude not sent: the account changed") {
		t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
	}
}

// As for the status line: after some logins, Claude Code goes on naming the previous account.
func TestPollKnowsAccountsByTheirWeek(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	state := app{home: c.home}
	named := c.signIn("owner@example.com", "org-a", claudeReset-100000)
	state.remember(Identity{Account: named}, reading{Weekly: Window{40, claudeReset}})
	state.remember(Identity{Account: "0b0b0b", Email: "other@example.com", Plan: "Max 5x"}, reading{Weekly: Window{5, claudeReset - 200000}})
	if out, sent, code := c.poll(); sent["claude"] != "" || code != 1 || !strings.Contains(out, "not certain whose") {
		t.Errorf("a week that no known account has: exit code %d, sent %v\n%s", code, sent, out)
	}
	c.signIn("owner@example.com", "org-a", claudeReset-200000)
	if _, sent, code := c.poll(); !strings.Contains(sent["claude"], `"account":"0b0b0b","email":"other@example.com","plan":"Max 5x"`) || code != 0 {
		t.Errorf("the week of another account: exit code %d, sent %v", code, sent)
	}
	for _, k := range state.knownAccounts() {
		if k.Account == named && k.Weekly.ResetsAt != claudeReset || k.Account == "0b0b0b" && k.Weekly.UsedPercentage != 6 {
			t.Errorf("remembered: %+v", k)
		}
	}
}

// The same when the previous account is new on this computer: the numbers still belong to the known one.
func TestPollWithANewNameAndAKnownWeek(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.poll()
	c.signIn("other@example.com", "org-b", claudeReset)
	notSent := func(when string) {
		t.Helper()
		if out, sent, code := c.poll(); sent["claude"] != "" || sent["openai"] == "" || code != 1 || !strings.Contains(out, "another account on this computer resets at the same time") {
			t.Errorf("%s: exit code %d, sent %v\n%s", when, code, sent, out)
		}
		if known := (app{home: c.home}).knownAccounts(); len(known) != 1 {
			t.Errorf("%s, remembered: %+v", when, known)
		}
	}
	notSent("a wrong name")
	c.reply("other terminal", 50, claudeReset-200000, 100)
	if s := c.result("other terminal", 50); s.Account != "" || !strings.Contains(s.Error, "not certain whose") {
		t.Errorf("a reply in a terminal that uses the new account: %+v", s)
	}
	notSent("after that reply")
	usage := c.read("usage.json")
	c.write("usage.json", noLimits)
	c.reply("other terminal", 51, claudeReset, 200)
	if s := c.result("other terminal", 51); s.Account != "" || !strings.Contains(s.Error, "cannot tell yet whose") {
		t.Errorf("a reply while /usage gives no limits: %+v", s)
	}
	c.write("usage.json", usage)
	notSent("after /usage gave no limits")
	b := c.signIn("other@example.com", "org-b", claudeReset-200000)
	if out, sent, code := c.poll(); !strings.Contains(sent["claude"], b) || code != 0 {
		t.Errorf("with a week of its own: exit code %d, sent %v\n%s", code, sent, out)
	}
}

// repeat sends a session's last numbers once more, as the next reply does when nothing has changed for five minutes.
func (c *computer) repeat(session string) {
	c.t.Helper()
	var last seen
	(app{home: c.home}).load(sessionFile(session, "seen"), &last)
	b, _ := json.Marshal(handoff{File: sessionFile(session, "sent"), Reading: last.reading, At: time.Now().UnixMilli()})
	cmd := c.command("send", "-home", c.home)
	cmd.Stdin = bytes.NewReader(b)
	if out, err := cmd.CombinedOutput(); err != nil {
		c.t.Fatalf("%v\n%s", err, out)
	}
}

// follow deletes the files that check names.
func (c *computer) follow(advice string) (deleted int) {
	_, files, _ := strings.Cut(advice, "If this stays although the name above is right, delete\n")
	for _, l := range strings.Split(files, "\n") {
		if !strings.HasSuffix(l, ".json") {
			break
		}
		if err := os.Remove(strings.TrimSpace(l)); err != nil {
			c.t.Error(err)
		}
		deleted++
	}
	return deleted
}

// The first names on a new computer can already be wrong. Nobody can notice that there. As soon as they are right,
// check must say what helps, and it must stay helped, also when an open session repeats its numbers.
func TestWrongNamesInTheFirstRounds(t *testing.T) {
	t.Parallel()
	emails := map[string]string{"a": "owner@example.com", "b": "other@example.com"}
	resets := map[string]int64{"a": claudeReset, "b": claudeReset - 200000}
	for name, one := range map[string]struct {
		aAsB  bool   // later a was named b, too, so the two are crossed
		first string // who signs in first when the names are right
		says  string
		files int
	}{
		"b was named a, now a":     {false, "a", "not sent.\n                 ow…@example.com (CODE A) is known to reset at another time: ", 1},
		"b was named a, now b":     {false, "b", "not sent.\n                 ow…@example.com (CODE A) is known to reset at this time\n", 1},
		"both were crossed, now a": {true, "a", "sent for ot…@example.com (CODE B).\n", 2},
		"both were crossed, now b": {true, "b", "sent for ow…@example.com (CODE A).\n", 2},
	} {
		t.Run(name, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			signIn := func(name, inUse string) string { return c.signIn(emails[name], "org-"+name, resets[inUse]) }
			signIn("a", "b")
			c.reply("b's session", 6, resets["b"], 100)
			c.next()
			c.result("b's session", 6)
			if one.aAsB {
				signIn("b", "a")
				c.poll()
			}
			code := map[string]string{"a": signIn("a", "a"), "b": signIn("b", "b")}
			signIn(one.first, one.first)
			out := c.check()
			if says := strings.NewReplacer("CODE A", code["a"], "CODE B", code["b"]).Replace(one.says); !strings.Contains(out, "these numbers are "+says) {
				t.Errorf("check shows:\n%s", out)
			}
			if files := c.follow(out); files != one.files {
				t.Errorf("%d files to delete in:\n%s", files, out)
			}
			c.repeat("b's session")
			if len(c.reports) > 0 {
				if r := c.next(); r.Account != code["b"] {
					t.Errorf("the open session of b is sent for %s", r.Email)
				}
			}
			second := map[string]string{"a": "b", "b": "a"}[one.first]
			for _, name := range []string{one.first, second} {
				signIn(name, name)
				if _, sent, _ := c.poll(); !strings.Contains(sent["claude"], code[name]) {
					t.Errorf("%s, after doing what check says: sent %v", name, sent)
				}
			}
			if out := c.check(); strings.Contains(out, "Problem") {
				t.Errorf("after doing what check says, it shows:\n%s", out)
			}
			signIn(one.first, second) // both are known now, so a wrong name does no harm
			if _, sent, _ := c.poll(); !strings.Contains(sent["claude"], code[second]) {
				t.Errorf("%s was named %s: sent %v", second, one.first, sent)
			}
		})
	}
}

func TestPollWithoutAWeeklyLimit(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.json", strings.Replace(c.read("usage.json"), "weekly_all", "something_new", 1))
	if out, sent, code := c.poll(); sent["claude"] != "" || sent["openai"] == "" || code != 1 || !strings.Contains(out, "Claude not sent: /usage gave no weekly limit") {
		t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
	}
}

func TestPollSendsNoOldNumbers(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.json", strings.ReplaceAll(c.read("usage.json"), "What's", "Showing last-known usage as of 14:05 (couldn’t refresh)\\n\\nWhat's"))
	if out, sent, code := c.poll(); sent["claude"] != "" || sent["openai"] == "" || code != 1 || !strings.Contains(out, "Claude not sent: Claude Code could not get new numbers") {
		t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
	}
	if out := c.check(); !strings.Contains(out, "Weekly limit   6% used") || !strings.Contains(out, "these are older, and poll does not send them") || !strings.Contains(out, "    Claude       Claude Code could not get new numbers\n") {
		t.Errorf("check shows:\n%s", out)
	}
	// They can be those of an earlier login, so they say nothing about the name.
	old := c.read("usage.json")
	c.signIn("owner@example.com", "org-a", claudeReset)
	c.poll()
	c.signIn("other@example.com", "org-b", claudeReset-200000)
	c.write("usage.json", old)
	if out := c.check(); strings.Contains(out, "Problem") {
		t.Errorf("after a new login, check shows:\n%s", out)
	}
}

func TestPollWithOneProgramOrNone(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	for _, tc := range []struct {
		missing, line string
		claude, codex bool
		code          int
	}{
		{"codex", "OpenAI not sent: codex was not found", true, false, 0},
		{"claude", "Claude not sent: claude was not found", false, true, 0},
		{"claude codex", "Claude not sent: claude was not found", false, false, 1},
	} {
		for _, name := range strings.Fields(tc.missing) {
			os.Rename(filepath.Join(c.bin, exe(name)), filepath.Join(c.bin, name+".away"))
		}
		out, sent, code := c.poll()
		if (sent["claude"] != "") != tc.claude || (sent["openai"] != "") != tc.codex || code != tc.code || !strings.Contains(out, tc.line) || strings.Count(out, "\n") != 2 {
			t.Errorf("without %s: exit code %d, sent %v\n%s", tc.missing, code, sent, out)
		}
		for _, name := range strings.Fields(tc.missing) {
			os.Rename(filepath.Join(c.bin, name+".away"), filepath.Join(c.bin, exe(name)))
		}
	}
}

func TestPollWithOneFailure(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	claude, codex := c.read("claude.json"), c.read("codex.json")
	c.write("codex.json", codexAnswers(`{"account":null}`, `{}`))
	if out, sent, code := c.poll(); sent["claude"] == "" || sent["openai"] != "" || code != 1 || !strings.Contains(out, "OpenAI not sent: Codex is not signed in") {
		t.Errorf("Codex fails: exit code %d, sent %v\n%s", code, sent, out)
	}
	c.write("codex.json", codex)
	c.write("claude.json", `{"loggedIn":false,"authMethod":"none"}`)
	if out, sent, code := c.poll(); sent["claude"] != "" || sent["openai"] == "" || code != 1 || !strings.Contains(out, "Claude not sent: Claude Code is not signed in") {
		t.Errorf("Claude Code fails: exit code %d, sent %v\n%s", code, sent, out)
	}
	c.write("claude.json", claude)
	c.setPanel("http://127.0.0.1:1") // nothing listens here
	if out, _, code := c.poll(); code != 1 || strings.Count(out, "cannot reach the panel") != 2 {
		t.Errorf("no panel: exit code %d\n%s", code, out)
	}
	os.Remove(filepath.Join(c.home, "config.json"))
	if out, _, code := c.poll(); code != 1 || out != "Not sent: not set up yet\n" {
		t.Errorf("not set up: exit code %d\n%s", code, out)
	}
}

// until waits for something that another program does. With the race detector, each program needs seconds to start.
func (c *computer) until(what string, ok func() bool) {
	c.t.Helper()
	for end := time.Now().Add(30 * time.Second); time.Now().Before(end); {
		if ok() {
			return
		}
		time.Sleep(20 * time.Millisecond)
	}
	c.t.Fatal("this did not happen: " + what)
}

func TestOneRoundAtATime(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	lock := filepath.Join(c.home, "state", "poll.lock")
	running := func() bool {
		f, err := openAlone(lock)
		if err == nil {
			f.Close()
		}
		return err == errRunning
	}
	panel := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !running() {
			t.Error("another round could start before this one is over")
		}
		c.panel.Config.Handler.ServeHTTP(w, r)
	}))
	defer panel.Close()
	c.setPanel(panel.URL)

	// A round that was started long ago still counts: the computer may have slept.
	c.write("codex.hold", "")
	c.limits = []string{"TEST_INDEX_TIME=8s", "TEST_PATIENCE=8s"} // a second round would otherwise wait for long, too
	first := c.alone("poll", "-home", c.home)
	if err := first.Start(); err != nil {
		t.Fatal(err)
	}
	c.until("Codex is asked", func() bool { return c.read("codex.calls") != "" })
	c.until("Claude's numbers arrive while Codex still works", func() bool { return len(c.reports) == 1 })
	<-c.reports
	yesterday := time.Now().Add(-24 * time.Hour)
	os.Chtimes(lock, yesterday, yesterday)
	calls := c.read("claude.calls") + c.read("codex.calls")
	if out, sent, code := c.poll(); len(sent) != 0 || code != 0 || out != "Not sent: another round is still running\n" || c.read("claude.calls")+c.read("codex.calls") != calls {
		t.Errorf("during another round: exit code %d, sent %v\n%s", code, sent, out)
	}

	// One that was stopped by force does not count.
	first.Process.Kill()
	first.Wait()
	os.Remove(filepath.Join(c.bin, "codex.hold"))
	if out, sent, code := c.poll(); len(sent) != 2 || code != 0 {
		t.Errorf("after a round that was stopped: exit code %d, sent %v\n%s", code, sent, out)
	}
	if running() {
		t.Error("the lock stays behind after a round")
	}
}

// Claude Code may be renewing the login. Stopping it by force could sign the user out.
func TestSlowClaudeIsNotStopped(t *testing.T) {
	t.Parallel()
	for _, file := range []string{"claude.delay", "usage.delay"} {
		t.Run(file, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			c.limits = []string{"TEST_PATIENCE=1500ms"}
			c.write(file, "4s")
			if out, sent, code := c.poll(); sent["claude"] != "" || code != 1 || !strings.Contains(out, "Claude not sent: claude did not answer within 1 seconds") {
				t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
			}
			if calls := c.read("claude.calls"); strings.Contains(calls, "finished") {
				t.Errorf("nothing was slow:\n%s", calls)
			}
			c.until("Claude Code finishes its work", func() bool { return strings.HasSuffix(c.read("claude.calls"), "\nfinished\n") })
		})
	}
}

// An update can take the program away in the middle of a round. The old copy inside the VS Code extension
// must not get the remaining questions: nobody has checked its version.
func TestClaudeIsUpdatedDuringARound(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	old := c.extension("2.1.314")
	c.write("claude.update", "")
	if out, sent, code := c.poll(); sent["claude"] != "" || code != 1 || !strings.Contains(out, "Claude not sent: `claude -p` failed") {
		t.Errorf("poll: exit code %d, sent %v\n%s", code, sent, out)
	}
	os.Remove(filepath.Join(c.bin, "claude.old"))
	copyFile(t, filepath.Join(c.bin, exe("tokentanks-reporter")), filepath.Join(c.bin, exe("claude"))) // the new version is there
	b, _ := json.Marshal(handoff{File: sessionFile("s", "sent"), Reading: reading{Weekly: Window{10, claudeReset}}, At: time.Now().UnixMilli()})
	cmd := c.alone("send", "-home", c.home)
	cmd.Stdin = strings.NewReader(string(b))
	cmd.Run()
	if s := c.result("s", 10); s.Account != "" || s.Error == "" {
		t.Errorf("status line: %+v", s)
	}
	if calls := c.read("claude.calls"); calls != strings.Repeat("--version\nauth status\n", 2) {
		t.Errorf("the checked program was started for:\n%s", calls)
	}
	if calls, err := os.ReadFile(filepath.Join(old, "claude.calls")); err == nil {
		t.Errorf("the old copy was started for:\n%s", calls)
	}
}

// extension puts a copy of Claude Code into the VS Code extension and returns its folder.
func (c *computer) extension(version string) string {
	c.t.Helper()
	dir := filepath.Join(c.user, ".vscode", "extensions", "anthropic.claude-code-"+version+"-win32-x64", "resources", "native-binary")
	os.MkdirAll(dir, 0o700)
	self, _ := os.Executable()
	copyFile(c.t, self, filepath.Join(dir, exe("claude")))
	copyFile(c.t, filepath.Join(c.bin, "claude.json"), filepath.Join(dir, "claude.json"))
	copyFile(c.t, filepath.Join(c.bin, "usage.json"), filepath.Join(dir, "usage.json"))
	os.WriteFile(filepath.Join(dir, "claude.version"), []byte(version+" (Claude Code)"), 0o600)
	return dir
}

// Somebody who uses Claude only inside VS Code has no `claude` for the terminal.
func TestClaudeFromTheExtension(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	os.Remove(filepath.Join(c.bin, exe("claude")))
	c.extension("2.1.99")
	const advice = "update the Claude Code extension in VS Code, or install Claude Code for the terminal"
	if out, sent, code := c.poll(); sent["claude"] != "" || code != 1 || !strings.Contains(out, advice) {
		t.Errorf("an old copy: exit code %d, sent %v\n%s", code, sent, out)
	}
	c.extension("2.1.400")
	if out, sent, code := c.poll(); sent["claude"] == "" || code != 0 {
		t.Errorf("a new copy: exit code %d, sent %v\n%s", code, sent, out)
	}
	out := c.check()
	if want := "Claude Code    2.1.400 (Claude Code), the copy inside the VS Code extension\n"; !strings.Contains(out, want) {
		t.Errorf("%q is missing in:\n%s", want, out)
	}
	c.nothingPrivate(out)
}

// The numbers of before a sleep must not be sent after it, wherever in the round the computer fell asleep.
func TestPollAfterASleep(t *testing.T) {
	t.Parallel()
	for slow, provider := range map[string]string{"usage.delay": "Claude", "claude.next.delay": "Claude", "codex.delay": "OpenAI"} {
		t.Run(slow, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			c.limits = []string{"TEST_TOO_OLD=1s"}
			c.write(slow, "1200ms")
			if out, sent, code := c.poll(); sent[strings.ToLower(provider)] != "" || code != 1 || !strings.Contains(out, provider+" not sent: the numbers are too old to send now") {
				t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
			}
		})
	}
}

// Codex may need minutes for its first start, and it may be renewing the login. So it gets ten minutes before it
// is stopped by force.
func TestCodexGetsItsTime(t *testing.T) {
	t.Parallel()
	for _, tc := range []struct {
		name, limits string
		answers      time.Duration // 0: never
	}{
		{"a long first start", "TEST_PATIENCE=2s", 4 * time.Second},
		{"no answer", "TEST_INDEX_TIME=1200ms", 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			c.limits = strings.Fields(tc.limits)
			c.write("codex.hold", "")
			if tc.answers > 0 {
				time.AfterFunc(tc.answers, func() { os.Remove(filepath.Join(c.bin, "codex.hold")) })
				if out, sent, _ := c.poll(); sent["openai"] == "" || !strings.Contains(out, "Sent: OpenAI") {
					t.Errorf("sent %v\n%s", sent, out)
				}
				return
			}
			if out, sent, code := c.poll(); sent["openai"] != "" || code != 1 || !strings.Contains(out, "OpenAI not sent: codex did not answer within") {
				t.Errorf("exit code %d, sent %v\n%s", code, sent, out)
			}
			os.Remove(filepath.Join(c.bin, "codex.hold"))
			time.Sleep(time.Second)
			if calls := c.read("codex.calls"); calls != "initialize\n" {
				t.Errorf("Codex was not stopped, or did not even start:\n%s", calls)
			}
		})
	}
}

// On Windows, timers go on while the computer sleeps. A sleep must not count against Codex, which has slept too.
func TestSleepDoesNotCountAgainstCodex(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	os.Remove(filepath.Join(c.bin, exe("claude"))) // its report could be on the way when everything stops
	c.limits = []string{"TEST_INDEX_TIME=4s"}
	c.write("codex.hold", "")
	cmd := c.alone("poll", "-home", c.home)
	var out bytes.Buffer
	cmd.Stdout, cmd.Stderr = &out, &out
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	c.until("Codex gets a question", func() bool { return c.read("codex.calls") != "" })
	thaw := freeze(t, cmd.Process.Pid)
	time.Sleep(5 * time.Second)
	thaw()
	time.Sleep(time.Second) // about two of the four steps are over now
	os.Remove(filepath.Join(c.bin, "codex.hold"))
	if err := cmd.Wait(); err != nil || !strings.Contains(out.String(), "Sent: OpenAI") {
		t.Errorf("%v\n%s", err, out.String())
	}
}

func TestParseUsage(t *testing.T) {
	const at, reset = `"resets_at":"2026-12-30T20:00:00.000000+00:00"`, 1798660800
	const weekly = `{"kind":"weekly_all","percent":9,` + at + `,"scope":null}`
	const head = "You are currently using your subscription to power your Claude Code usage\n\nCurrent week (all models): 9% used · day 3 of 7 · resets Dec 31, 3am (Asia/Bangkok)\n"
	const tail = "\nWhat's contributing to your usage?\n"

	for _, tc := range []struct {
		name   string
		parts  []string // of the message
		result string
		want   bool
	}{
		{"a usual answer", []string{head + tail}, head + tail, true},
		{"on extra usage", []string{"We will automatically switch you back to your subscription rate limits when they reset\n" + head}, "", true},
		{"last known numbers", []string{head + "Showing last-known usage as of 14:05\n" + tail}, "", false},
		{"in the result only", []string{head + tail}, head + "Showing last-known usage" + tail, false},
		{"in another part", []string{head, "(couldn't refresh)"}, "", false},
		{"in front", []string{"Couldn’t refresh usage data\n\n" + head + tail}, "", false},
		{"in capitals", []string{head + "PARTIAL USAGE DATA"}, "", false},
		{"the page is busy", []string{head + "The usage page is rate-limited until 14:05"}, "", false},
		{"the page is busy, in other words", []string{head + "requests temporarily limited — try again in a moment"}, "", false},
		{"only a folder has such a name", []string{head + tail + `C:\work\rate-limited 40%`}, head + tail + "/last-known usage 40%", true},
		{"such a folder, and another apostrophe", []string{head + "\n  WHAT’S contributing to your limits usage?\n(couldn't refresh)"}, "", true},
		{"such a folder in a part of its own", []string{"9% used", "What's contributing to your usage?", "partial usage data"}, "", true},
	} {
		u := parseUsage([]byte(usageAnswer(weekly, tc.result, tc.parts...)))
		if u.Fresh != tc.want || u.Weekly == nil || *u.Weekly != (Window{9, reset}) {
			t.Errorf("%s: got %+v", tc.name, u)
		}
	}

	model := func(name string) string {
		return `,{"kind":"weekly_scoped","percent":5,` + at + `,"scope":{"model":{"display_name":"` + name + `"}}}`
	}
	for _, tc := range []struct {
		limits          string
		all             int
		fiveHour, fable bool
	}{
		{weekly, 1, false, false},
		{weekly + model("Fable"), 2, false, true},
		{weekly + model("Claude FABLE 5"), 2, false, true},
		{weekly + model("Opus"), 2, false, false},
		{weekly + `,{"kind":"session","percent":5,` + at + `,"scope":null}`, 2, true, false},
		{weekly + `,{"kind":"weekly_scoped","percent":null,` + at + `,"scope":{"model":{"display_name":"Fable"}}}`, 1, false, false},
	} {
		u := parseUsage([]byte(usageAnswer(tc.limits, "", head)))
		for _, w := range []struct {
			got  *Window
			want bool
		}{{u.FiveHour, tc.fiveHour}, {u.Fable, tc.fable}} {
			if (w.got != nil) != w.want || w.got != nil && *w.got != (Window{5, reset}) {
				t.Errorf("%s: got %+v", tc.limits, u)
			}
		}
		if len(u.Limits) != tc.all {
			t.Errorf("%s: %d limits", tc.limits, len(u.Limits))
		}
	}

	for _, clock := range []string{"19:59:59.4+00:00", "19:59:59.861234+00:00", "20:00:00Z", "20:00:00.37+00:00", "03:00:00.2+07:00"} {
		day := "2026-12-30T"
		if strings.HasPrefix(clock, "03") {
			day = "2026-12-31T"
		}
		u := parseUsage([]byte(usageAnswer(`{"kind":"weekly_all","percent":9,"resets_at":"`+day+clock+`"}`, "", head)))
		if u.Weekly == nil || *u.Weekly != (Window{9, 1798660800}) {
			t.Errorf("%s: got %+v", clock, u.Weekly)
		}
	}
}

// While one login hangs, the others are asked as always.
func TestOneLoginHangs(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.delay", "8s")
	_, other := c.signInThere("other", "other@example.com", "org-b", claudeReset+90000)
	c.start("TEST_PATIENCE=1500ms", "TEST_ROUNDS=200ms")
	reports := 0
	for range 6 {
		if c.next().Account == other {
			reports++
		}
	}
	if reports < 2 {
		t.Errorf("%d of 6 reports are from the login that answers", reports)
	}
}

// Should Claude Code let a model answer one day, it must not use up the limits every ten minutes, for all logins.
func TestCostlyUsage(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	free, _ := os.ReadFile(filepath.Join(c.bin, "usage.json"))
	costly := strings.Replace(string(free), `"type":"result",`, `"type":"result","num_turns":1,"total_cost_usd":0.03,`, 1)
	c.write("usage.json", costly)
	c.start("TEST_ROUNDS=200ms", "TEST_COSTS=1h")
	asked := func() int { return strings.Count(c.read("claude.calls"), "/usage") }
	c.nextFrom("claude") // the numbers count all the same
	c.until("some rounds", func() bool { return strings.Count(c.read("claude.calls"), "--version") > 4 })
	if n := asked(); n != 1 {
		t.Errorf("asked %d times", n)
	}

	c = newComputer(t)
	c.write("usage.json", costly)
	c.start("TEST_ROUNDS=200ms", "TEST_COSTS=1s")
	c.nextFrom("claude")
	c.write("usage.json", string(free))
	c.until("a later try", func() bool { return asked() > 1 })
	c.until("and then as usual", func() bool { return asked() > 4 })
}

// Claude Code hangs, for example because macOS waits for an answer. The rounds must not start one after the other.
func TestHangingClaude(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.delay", "5s")
	c.start("TEST_PATIENCE=1500ms", "TEST_ROUNDS=200ms")
	asked := func() int { return strings.Count(c.read("claude.calls"), "/usage") }
	c.until("the first question", func() bool { return asked() > 0 })
	time.Sleep(3 * time.Second)
	if n := asked(); n != 1 {
		t.Errorf("%d are hanging", n)
	}
	c.until("another one, when the first has ended", func() bool { return asked() > 1 })
	if calls := c.read("claude.calls"); strings.Index(calls, "finished") > strings.LastIndex(calls, "/usage") || !strings.Contains(calls, "finished") {
		t.Errorf("too early:\n%s", calls)
	}

	c = newComputer(t)
	c.write("usage.delay", "8s")
	c.start("TEST_PATIENCE=1500ms", "TEST_ROUNDS=200ms", "TEST_INDEX_TIME=2s")
	c.until("the first question", func() bool { return asked() > 0 })
	first := time.Now()
	c.until("another one", func() bool { return asked() > 1 })
	time.Sleep(9*time.Second - time.Since(first))
	if calls := c.read("claude.calls"); strings.Contains(calls, "finished") {
		t.Errorf("the first one was not stopped by force:\n%s", calls)
	}
}
