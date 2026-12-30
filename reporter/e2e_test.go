package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"tokentanks/reporter/internal/standin"
)

// computer is a made-up computer: its own programs, settings folder and panel.
type computer struct {
	t       *testing.T
	bin     string
	home    string // the reporter's settings
	user    string // the user's own folder
	reports chan string
	panel   *httptest.Server
	started map[string]bool // sessions
	limits  []string        // shorter times for the reporter, such as "TEST_PATIENCE=1s"
	pastes  int             // of the command from the settings page
	size    int64           // of the program that came with the last one

	hellos atomic.Int64          // so many has the panel heard
	last   atomic.Pointer[heard] // the last one
	lasts  string                // when the next login ends, by Claude Code
	server http.HandlerFunc      // the panel's answer about its server
	broken atomic.Int64          // the panel answers everything with this status
	denies atomic.Int64          // it answers reports with this status
}

// heard is what a hello says besides the computer's name.
type heard struct {
	Logins []ending `json:"logins"`
}

func newComputer(t *testing.T) *computer {
	t.Helper()
	c := &computer{t: t, lasts: "2027-01-22T12:00:00.000Z", bin: t.TempDir(), home: t.TempDir(), user: t.TempDir(), reports: make(chan string, 10000), started: map[string]bool{}}
	t.Cleanup(func() { // a program that was just starting when its reporter was stopped can still write there for a moment
		for i := 0; i < 100 && (os.RemoveAll(c.bin) != nil || os.RemoveAll(c.home) != nil); i++ {
			time.Sleep(50 * time.Millisecond)
		}
	})
	self, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"claude", "codex", "tokentanks-reporter"} {
		copyFile(t, self, filepath.Join(c.bin, exe(name)))
	}
	rules := standin.Handler("secret-key", io.Discard)
	c.panel = httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		b, _ := io.ReadAll(r.Body)
		if status := int(c.broken.Load()); status != 0 {
			w.WriteHeader(status)
			return
		}
		if r.URL.Path == "/api/v1/server" && c.server != nil && r.Header.Get("Authorization") == "Bearer secret-key" {
			r.Body = io.NopCloser(bytes.NewReader(b))
			c.server(w, r)
			return
		}
		switch r.URL.Path {
		case "/api/v1/computer":
			var said heard
			json.Unmarshal(b, &said)
			c.last.Store(&said)
			c.hellos.Add(1)
		case "/api/v1/usage":
			c.reports <- string(b)
			if status := int(c.denies.Load()); status != 0 {
				w.WriteHeader(status)
				return
			}
		}
		r.Body = io.NopCloser(bytes.NewReader(b))
		rules.ServeHTTP(w, r)
	}))
	t.Cleanup(c.panel.Close)
	t.Cleanup(func() { // a report arrives before its sender has written the result into the folder
		for i := 0; i < 200 && (app{home: c.home}).sending(); i++ {
			time.Sleep(50 * time.Millisecond)
		}
	})
	c.setPanel(c.panel.URL)
	c.signIn("owner@example.com", "org-a", claudeReset)
	c.write("codex.json", codexAnswers(codexSignedIn, `{"accountId":"`+codexAccID+`","rateLimits":{"planType":"pro","primary":{"usedPercent":37,"windowDurationMins":10080,"resetsAt":1798876800}}}`))
	return c
}

func exe(name string) string {
	if runtime.GOOS == "windows" {
		return name + ".exe"
	}
	return name
}

func copyFile(t *testing.T, from, to string) {
	t.Helper()
	if os.Link(from, to) == nil {
		return
	}
	b, err := os.ReadFile(from)
	if err == nil {
		err = os.WriteFile(to, b, 0o700)
	}
	if err != nil {
		t.Fatal(err)
	}
}

func (c *computer) write(name, content string) { c.writeTo(filepath.Join(c.bin, name), content) }

func (c *computer) writeTo(path, content string) {
	if err := os.WriteFile(path, []byte(content), 0o600); err != nil {
		c.t.Fatal(err)
	}
}

func (c *computer) read(name string) string {
	b, _ := os.ReadFile(filepath.Join(c.bin, name))
	return string(b)
}

func (c *computer) setPanel(url string) {
	b, _ := json.Marshal(config{Panel: url, Key: "secret-key", Computer: "laptop"})
	if err := os.WriteFile(filepath.Join(c.home, "config.json"), b, 0o600); err != nil {
		c.t.Fatal(err)
	}
}

// signIn sets what Claude Code says about the usual login: the account, and the limits in /usage.
func (c *computer) signIn(email, org string, resets int64) (code string) {
	return c.answers(c.bin, email, org, resets)
}

// signInThere is the same for a login in a folder of its own, which the user has made.
func (c *computer) signInThere(name, email, org string, resets int64) (dir, code string) {
	c.t.Helper()
	dir = filepath.Join(app{home: c.home}.loginDir(), name)
	if err := os.MkdirAll(dir, 0o700); err != nil {
		c.t.Fatal(err)
	}
	return dir, c.answers(dir, email, org, resets)
}

func (c *computer) answers(folder, email, org string, resets int64) (code string) {
	c.writeTo(filepath.Join(folder, "claude.json"), fmt.Sprintf(`{"loggedIn":true,"authMethod":"claude.ai","email":%q,"orgId":%q,"subscriptionType":"max","planTier":"max_20x","loginExpiresAt":%q}`, email, org, c.lasts))
	at := time.Unix(resets, 0).UTC().Format("2006-01-02T15:04:05.000000+00:00")
	c.writeTo(filepath.Join(folder, "usage.json"), usageAnswer(fmt.Sprintf(`{"kind":"weekly_all","percent":6,"resets_at":%q,"scope":null},`+
		`{"kind":"weekly_scoped","percent":1,"resets_at":%q,"scope":{"model":{"display_name":"Fable"},"surface":null}}`, at, at), usageText, usageText))
	return accountCode("claude", org, email)
}

// usageText is what /usage says to people. Its last part names things that belong to the user, and those
// can have any name, also one that sounds like a warning about old numbers.
const usageText = "You are currently using your subscription to power your Claude Code usage\n\n" +
	"Current week (all models): 6% used · day 3 of 7 · resets Dec 31, 3am (Asia/Bangkok)\nCurrent week (Fable): 1% used\n\n" +
	"What's contributing to your usage?\nTop skills: /secret-project 40%, /rate-limited 12%\n"

// usageAnswer is what `claude -p /usage` prints: one JSON message per line.
func usageAnswer(limits, result string, parts ...string) string {
	content := []map[string]string{}
	for _, text := range parts {
		content = append(content, map[string]string{"type": "text", "text": text})
	}
	message, _ := json.Marshal(content)
	end, _ := json.Marshal(result)
	return `{"type":"system","subtype":"init"}` + "\n" +
		`{"type":"assistant","message":{"content":` + string(message) + `},"usage_report":{"rate_limits":{"limits":[` + limits + `]}}}` + "\n" +
		`{"type":"result","result":` + string(end) + `}` + "\n"
}

func (c *computer) command(args ...string) *exec.Cmd {
	cmd := exec.Command(filepath.Join(c.bin, "tokentanks-reporter"), args...)
	cmd.Env = append(append(os.Environ(), c.limits...), "CLAUDE_CONFIG_DIR=", "PATH="+c.bin+string(os.PathListSeparator)+os.Getenv("PATH"))
	return cmd
}

// searched are the settings that say where programs are looked for.
var searched = []string{"PATH", "HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA"}

// alone is like command, on a computer that has no other programs than the stand-ins. Without this, the
// real program would be used in place of one that a test takes away.
func (c *computer) alone(args ...string) *exec.Cmd {
	cmd := c.command(args...)
	for _, name := range searched {
		cmd.Env = append(cmd.Env, name+"="+c.user)
	}
	cmd.Env = append(cmd.Env, "PATH="+c.bin)
	return cmd
}

func status(session string, used float64, resets int64, apiTime int) string {
	return fmt.Sprintf(`{"session_id":%q,"transcript_path":"/home/owner/secret-project/x.jsonl","cwd":"/home/owner/secret-project",`+
		`"model":{"display_name":"Opus"},"cost":{"total_api_duration_ms":%d},"rate_limits":{"seven_day":{"used_percentage":%v,"resets_at":%d}}}`,
		session, apiTime, used, resets)
}

func noNumbers(session string) string {
	return fmt.Sprintf(`{"session_id":%q,"model":{"display_name":"Opus"}}`, session)
}

// reply shows the numbers after a reply and returns what the terminal shows. A session starts without numbers.
func (c *computer) reply(session string, used float64, resets int64, apiTime int) string {
	c.t.Helper()
	if !c.started[session] {
		c.started[session] = true
		c.statusline(noNumbers(session))
	}
	return c.statusline(status(session, used, resets, apiTime))
}

// statusline runs the status line the way Claude Code does.
func (c *computer) statusline(input string) string {
	c.t.Helper()
	cmd := c.command("statusline", "-home", c.home)
	cmd.Stdin = strings.NewReader(input)
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	out, err := cmd.Output()
	if err != nil || stderr.Len() > 0 {
		c.t.Fatalf("status line failed: %v, stderr %q", err, stderr.String())
	}
	return strings.TrimSpace(string(out))
}

func (c *computer) next() (r Report) {
	c.t.Helper()
	select {
	case body := <-c.reports:
		if err := json.Unmarshal([]byte(body), &r); err != nil {
			c.t.Fatal(err)
		}
		return r
	case <-time.After(30 * time.Second):
		c.t.Fatal("no report arrived")
	}
	return r
}

// nextFrom leaves out the reports of the other provider.
func (c *computer) nextFrom(provider string) (r Report) {
	c.t.Helper()
	for r.Provider != provider {
		r = c.next()
	}
	return r
}

func (c *computer) nothing(why string) {
	c.t.Helper()
	select {
	case body := <-c.reports:
		c.t.Errorf("%s: unexpected report %s", why, body)
	case <-time.After(1200 * time.Millisecond):
	}
}

// stillSending checks that the terminal did not wait for the sender. It compares the order of events,
// not the time, so it holds on a busy computer too.
func (c *computer) stillSending(session string) {
	c.t.Helper()
	if _, err := os.Stat(filepath.Join(c.home, "state", sessionFile(session, "sent"))); err == nil {
		c.t.Error("the status line returned only after the sender had finished")
	}
}

// result waits until the background sender has written down what became of a session's numbers.
func (c *computer) result(session string, used float64) (s sent) {
	c.t.Helper()
	for range 200 {
		if (app{home: c.home}).load(sessionFile(session, "sent"), &s) && s.Weekly.UsedPercentage == used {
			return s
		}
		time.Sleep(50 * time.Millisecond)
	}
	c.t.Fatalf("no result for session %s at %v%%", session, used)
	return s
}

// nothingPrivate checks what the reporter has printed, and everything that it keeps. That may name the address, because
// the panel gets it (R-3).
func (c *computer) nothingPrivate(printed ...string) {
	c.t.Helper()
	private := []string{"private-session-id", "secret", "org-a", codexAccID, filepath.Base(filepath.Dir(c.home))} // all folders of a test are in this one
	look := func(text string, private ...string) {
		for _, p := range private {
			if strings.Contains(text, p) {
				c.t.Errorf("%q in %s", p, text)
			}
		}
	}
	for _, text := range printed {
		look(text, append(private, "owner@")...)
	}
	files, _ := filepath.Glob(filepath.Join(c.home, "state", "*"))
	for _, f := range files {
		b, _ := os.ReadFile(f)
		look(filepath.Base(f)+": "+string(b), private...)
	}
}

func TestReportArrivesAndHoldsNothingPrivate(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("claude.delay", "3s")
	text := c.reply("private-session-id", 45, claudeReset, 100)
	c.stillSending("private-session-id")
	if !strings.HasPrefix(text, "Opus · 55% left, resets ") {
		t.Errorf("terminal shows %q", text)
	}
	select {
	case body := <-c.reports:
		want := fmt.Sprintf(`{"v":1,"provider":"claude","account":%q,"email":"owner@example.com","plan":"Ultra","computer":"laptop",`+
			`"weekly":{"used_percentage":45,"resets_at":%d}}`, accountCode("claude", "org-a", "owner@example.com"), claudeReset)
		if body != want {
			t.Errorf("got  %s\nwant %s", body, want)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("no report arrived")
	}
	if s := c.result("private-session-id", 45); s.Error != "" {
		t.Errorf("result: %+v", s)
	}
	files, _ := filepath.Glob(filepath.Join(c.home, "state", "*"))
	if len(files) != 3 {
		t.Errorf("state files: %v", files)
	}
	c.nothingPrivate()
	if text := c.reply("private-session-id", 45, claudeReset, 100); !strings.HasSuffix(text, " · ow…@example.com") {
		t.Errorf("terminal shows %q", text)
	}
}

func TestSameNumbersAreNotSentAgain(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.reply("s", 10, claudeReset, 100)
	c.next()
	c.result("s", 10)
	c.reply("s", 10, claudeReset, 100)
	c.reply("s", 10, claudeReset, 200)
	c.nothing("same numbers")
	// The account was new, so its name was asked before and after its limits. After that, nothing was asked again.
	if calls := c.read("claude.calls"); strings.Count(calls, "auth status") != 2 || strings.Count(calls, "/usage") != 1 {
		t.Errorf("claude was started for:\n%s", calls)
	}
}

func TestNoDataNoReport(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	if out := c.statusline(noNumbers("s")); out != "Opus · weekly limit not known yet" {
		t.Errorf("got %q", out)
	}
	c.nothing("no usage data")
	if c.read("claude.calls") != "" {
		t.Error("claude was started for nothing")
	}
}

func TestPanelUnplugged(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.setPanel("http://127.0.0.1:1") // nothing listens here
	c.write("claude.delay", "3s")
	c.reply("s", 10, claudeReset, 100)
	c.stillSending("s")
	if s := c.result("s", 10); s.Error != "cannot reach the panel" || s.Account == "" {
		t.Errorf("result: %+v", s)
	}
}

// The panel can be out of reach for a moment, for example while it restarts. No further reply is needed then.
func TestPanelIsBackAfterAMoment(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	place, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	address := place.Addr().String()
	place.Close()
	c.setPanel("http://" + address)
	c.reply("s", 60, claudeReset, 100)
	if s := c.result("s", 60); s.Error != "cannot reach the panel" || !s.Again {
		t.Errorf("result: %+v", s)
	}
	if place, err = net.Listen("tcp", address); err != nil {
		t.Skip("another program took the port:", err)
	}
	defer place.Close()
	go http.Serve(place, c.panel.Config.Handler)
	if r := c.next(); r.Weekly.UsedPercentage != 60 {
		t.Errorf("report: %+v", r)
	}
	c.nothing("the report has arrived")
}

// After hours of sleep, a waiting sender must not present old numbers as new ones.
func TestOldNumbersAreNotSent(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	b, _ := json.Marshal(handoff{File: sessionFile("s", "sent"), Reading: reading{Weekly: Window{10, claudeReset}}, At: time.Now().Add(-time.Hour).UnixMilli()})
	cmd := c.command("send", "-home", c.home)
	cmd.Stdin = bytes.NewReader(b)
	if err := cmd.Run(); err != nil {
		t.Fatal(err)
	}
	if s := c.result("s", 10); !strings.Contains(s.Error, "too old") {
		t.Errorf("result: %+v", s)
	}
	c.nothing("old numbers")
}

// Claude Code keeps the last numbers after /clear and shows them in the new session. They can be hours old.
func TestNumbersAfterClear(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.reply("s", 40, claudeReset, 100)
	c.next()
	c.result("s", 40)
	c.statusline(status("after-clear", 40, claudeReset, 0))
	c.statusline(status("after-clear", 40, claudeReset, 0))
	c.nothing("after /clear, before a reply")
	c.statusline(status("after-clear", 40, claudeReset, 50))
	if r := c.next(); r.Weekly.UsedPercentage != 40 {
		t.Errorf("report: %+v", r)
	}
}

func TestNotSetUpOrSignedOut(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("claude.json", `{"loggedIn":false,"authMethod":"none"}`)
	c.reply("s", 10, claudeReset, 100)
	if s := c.result("s", 10); s.Account != "" || s.Error != "Claude Code is not signed in" {
		t.Errorf("result: %+v", s)
	}
	for _, setup := range []string{`{"panel":"` + c.panel.URL + `","key":"k"}`, ``} { // no nickname, no file
		file := filepath.Join(c.home, "config.json")
		os.Remove(file)
		if setup != "" {
			os.WriteFile(file, []byte(setup), 0o600)
		}
		if text := c.reply("t"+setup, 10, claudeReset, 100); !strings.HasPrefix(text, "Opus · 90% left") {
			t.Errorf("with the setup %q the terminal shows %q", setup, text)
		}
	}
	c.nothing("signed out or not set up")
}

// Without a folder for the user's settings, the project that is open must not decide where reports go.
func TestNoUserFolder(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	project := t.TempDir()
	os.WriteFile(filepath.Join(project, "config.json"), []byte(`{"panel":"`+c.panel.URL+`","key":"secret-key","computer":"x"}`), 0o600)
	for _, input := range []string{noNumbers("p"), status("p", 10, claudeReset, 100)} {
		cmd := c.command("statusline")
		cmd.Dir = project
		for _, name := range searched[1:] {
			cmd.Env = append(cmd.Env, name+"=")
		}
		cmd.Stdin = strings.NewReader(input)
		if out, err := cmd.Output(); err != nil || !strings.HasPrefix(string(out), "Opus · ") {
			t.Errorf("%q, %v", out, err)
		}
	}
	c.nothing("no folder for the user")
}

// Acceptance test 4: after /login, the next reply updates the new account and leaves the old alone.
func TestSwitchAccountInOneSession(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.reply("s", 90, claudeReset, 100)
	if r := c.next(); r.Account != accountCode("claude", "org-a", "owner@example.com") || r.Weekly.UsedPercentage != 90 {
		t.Errorf("first report: %+v", r)
	}
	c.result("s", 90)
	b := c.signIn("other@example.com", "org-b", claudeReset-200000)
	c.reply("s", 90, claudeReset, 100) // redrawn after /login, still with the old numbers
	c.nothing("after /login, before a reply")
	c.reply("s", 5, claudeReset-200000, 200)
	if r := c.next(); r.Account != b || r.Weekly.UsedPercentage != 5 || r.Email != "other@example.com" {
		t.Errorf("after the switch: %+v", r)
	}
	c.result("s", 5)
}

// Another terminal can go on with the old login when `claude auth status` already names the new one.
// Reporting its numbers for the new account could block that account's tank for days.
func TestOtherTerminalStillUsesTheOldAccount(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	a := accountCode("claude", "org-a", "owner@example.com")
	c.reply("old", 40, claudeReset, 100)
	c.next()
	c.result("old", 40)
	c.signIn("other@example.com", "org-b", claudeReset-200000)
	c.reply("old", 41, claudeReset, 200)
	if r := c.next(); r.Account != a || r.Weekly.UsedPercentage != 41 || r.Email != "owner@example.com" {
		t.Errorf("reported as %+v", r)
	}
}

// The same, but on a computer that has never seen the old account.
func TestFirstNumbersComeFromAnOldLogin(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	b := c.signIn("other@example.com", "org-b", claudeReset-200000)
	c.reply("old", 40, claudeReset, 100)
	if s := c.result("old", 40); s.Account != "" || !strings.Contains(s.Error, "not certain whose") {
		t.Errorf("result: %+v", s)
	}
	c.nothing("numbers of an unknown account")
	c.reply("new", 5, claudeReset-200000, 100)
	if r := c.next(); r.Account != b {
		t.Errorf("reported as %+v", r)
	}
	a := c.signIn("owner@example.com", "org-a", claudeReset)
	c.reply("old", 41, claudeReset, 200)
	if r := c.next(); r.Account != a {
		t.Errorf("reported as %+v", r)
	}
}

func TestCheck(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	background, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	go receive(background, func(path, _ string, message []byte) (int, []byte) { // it would pass this on to the panel
		t.Errorf("%s came to the reporter in the background: %s", path, message)
		return 401, nil
	})
	c.limits = []string{"TEST_THROUGH_RUN=1", "TEST_HERE=" + background.Addr().String()} // as on a Mac
	b, err := c.command("check", "-live", "-home", c.home).CombinedOutput()
	out := string(b)
	if err != nil {
		t.Fatalf("%v\n%s", err, out)
	}
	a := accountCode("claude", "org-a", "owner@example.com")
	to := time.Date(2027, 1, 22, 12, 0, 0, 0, time.UTC).Local() // as newComputer says. check shows local days
	ends := "Login ends     between " + to.Add(-endsEarly).Format("Mon 2 Jan") + " and " + to.Format("Mon 2 Jan 2006") + ". Sign in again before"
	for _, want := range []string{
		"Account code   " + a, "Ultra (", ends, "Weekly limit   6% used, 94% left", "Fable limit    1% used", // Claude
		"Pro 200 (", "Weekly limit   37% used, 63% left", // OpenAI
	} {
		if !strings.Contains(out, want) {
			t.Errorf("%q is missing in:\n%s", want, out)
		}
	}
	if want := "7% used, 93% left, resets " + time.Unix(claudeReset, 0).Format("Mon 2 Jan 15:04 MST") + ", account code " + a; !strings.Contains(out, want) {
		t.Errorf("the status line was not tried: %q is missing in:\n%s", want, out)
	}
	c.nothingPrivate(out)
	if _, result, _ := strings.Cut(out, "Copy from here"); !strings.Contains(result, "TokenTanks reporter") || !strings.Contains(result, "Last one") {
		t.Errorf("the result is not in one piece:\n%s", out)
	}
	if b, _ := c.command("check", "-h").CombinedOutput(); strings.Contains(string(b), defaultHome()) {
		t.Errorf("the help shows this computer's folder:\n%s", b)
	}
	c.nothing("check sends nothing to the panel")
}

// After some logins, Claude Code went on naming the previous account for days. Its numbers must not be
// sent for that account, and check must say so.
func TestWrongNameAfterLogin(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.reply("s", 40, claudeReset, 100)
	c.next()
	c.result("s", 40)
	c.signIn("owner@example.com", "org-a", claudeReset-200000) // the same name, but the limits of another account
	c.reply("s", 5, claudeReset-200000, 200)
	if s := c.result("s", 5); s.Account != "" || !strings.Contains(s.Error, "not certain whose") {
		t.Errorf("result: %+v", s)
	}
	c.nothing("numbers under a wrong name")
	c.write("codex.json", codexAnswers(`{"account":null}`, `{}`))
	if b, _ := c.command("check", "-home", c.home).CombinedOutput(); !strings.Contains(string(b), "is known to reset at another time") {
		t.Errorf("check does not mention it:\n%s", b)
	}
}

// Asking an old version for the account could sign the user out, so nothing else may be started.
func TestOldClaudeCodeIsNotUsed(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("claude.version", "2.1.300 (Claude Code)")
	c.write("codex.json", codexAnswers(`{"account":null}`, `{}`))
	b, err := c.command("check", "-live", "-home", c.home).CombinedOutput()
	if out := string(b); err != nil || !strings.Contains(out, "too old") || !strings.Contains(out, "claude update") {
		t.Errorf("%v\n%s", err, out)
	}
	c.reply("s", 10, claudeReset, 100)
	if s := c.result("s", 10); !strings.Contains(s.Error, "too old") {
		t.Errorf("result: %+v", s)
	}
	if calls := c.read("claude.calls"); calls != "--version\n--version\n--version\n" {
		t.Errorf("claude was started for:\n%s", calls)
	}
}

// While the sender is asking whose numbers it has, the user signs in to another account.
func TestAccountChangesWhileSending(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	now := c.read("claude.json")
	c.signIn("other@example.com", "org-b", claudeReset-200000)
	c.write("claude.next.json", c.read("claude.json"))
	c.write("claude.json", now)
	c.reply("s", 10, claudeReset, 100)
	if s := c.result("s", 10); s.Account != "" || !strings.Contains(s.Error, "the account changed in the meantime") {
		t.Errorf("result: %+v", s)
	}
	if known := (app{home: c.home}).knownAccounts(); len(known) != 0 {
		t.Errorf("remembered: %+v", known)
	}
	c.nothing("nobody knows whose numbers these are")
}

const noLimits = `{"type":"result","subtype":"success","is_error":false,"result":"try again later"}` + "\n"

// Without /usage, nobody knows yet whose numbers the first ones of a new account are. The next reply asks again.
func TestNewAccountWithoutUsage(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	usage := c.read("usage.json")
	c.write("usage.json", noLimits)
	c.reply("s", 10, claudeReset, 100)
	if s := c.result("s", 10); !strings.Contains(s.Error, "cannot tell yet whose numbers") {
		t.Errorf("the error is %q", s.Error)
	}
	c.nothing("it is not certain whose numbers these are")
	c.write("usage.json", usage)
	c.reply("s", 11, claudeReset, 200)
	if r := c.next(); r.Weekly.UsedPercentage != 11 {
		t.Errorf("got %v%%", r.Weekly.UsedPercentage)
	}
}

// "check -live" asks /usage itself, and so does the sender behind the status line. When one of them gets no
// answer, the last line must not blame the account.
func TestCheckWithoutUsage(t *testing.T) {
	t.Parallel()
	for _, one := range []struct {
		sender, check bool // who gets an answer; the sender asks first
		want          string
	}{
		{false, false, "no report arrived: cannot tell yet whose numbers"},
		{false, true, "no report arrived: cannot tell yet whose numbers"},
		{true, false, "cannot be compared, because /usage gave no limits"},
	} {
		c := newComputer(t)
		usage := c.read("usage.json")
		if !one.check {
			c.write("usage.json", noLimits)
		}
		if one.sender {
			c.write("usage.first", usage)
		} else {
			c.write("usage.first", noLimits)
		}
		b, _ := c.command("check", "-live", "-home", c.home).CombinedOutput()
		if out := string(b); !strings.Contains(out, one.want) || strings.Contains(out, "this is not the week") {
			t.Errorf("%+v: %q is missing in:\n%s", one, one.want, out)
		}
	}
}

func TestAdviceForOldPrograms(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	for _, one := range []struct{ file, version, want string }{
		{"claude.version", "2.1.351 (Claude Code)", "run: claude update"},
		{"claude.version", "2.1.352 (Claude Code)", "Weekly limit   6% used"},              // what the stable channel has
		{"codex.version", "codex-cli 0.125.0", "run: npm install -g @openai/codex@latest"}, // "codex update" would be a task
		{"codex.version", "codex-cli 0.126.0", "run: codex update"},
	} {
		c.write(one.file, one.version)
		b, _ := c.command("check", "-home", c.home).CombinedOutput()
		if !strings.Contains(string(b), one.want) {
			t.Errorf("%s: %q is missing in:\n%s", one.version, one.want, b)
		}
	}
}
