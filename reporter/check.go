package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Older versions can sign the user out when they are asked at a bad moment, or leave out the numbers.
const (
	oldestClaude = "2.1.352"
	oldestCodex  = "0.154.0"
)

// check shows what this computer would report, for comparing with /usage and /status. It sends
// nothing and changes no settings. The result comes last and in one piece, so that it can be copied
// without the screen that Claude Code leaves behind.
func (a app) check(out io.Writer, live bool) {
	var reports []Report
	var liveErr error
	if live {
		if claude, ok := checkVersion(io.Discard, "", "claude", oldestClaude); ok {
			reports, liveErr = openClaude(out, claude)
		} else {
			liveErr = errors.New("not tried, because Claude Code is missing or too old")
		}
		fmt.Fprint(out, "\n---- Copy from here ----\n")
	}
	fmt.Fprintf(out, "TokenTanks reporter %s on %s/%s. Nothing is sent.\n", version, runtime.GOOS, runtime.GOARCH)
	fmt.Fprint(out, "Asking Claude Code and Codex. This takes about 10 seconds for each account.\n")

	var claude, openai strings.Builder
	var weekly *Window
	var wg sync.WaitGroup
	wg.Go(func() {
		for _, dir := range a.logins() {
			if dir == "" {
				weekly = a.checkClaude(&claude, dir)
				continue
			}
			fmt.Fprint(&claude, "\nClaude, another account\n")
			line(&claude, "Folder", "%s", inHome(dir))
			a.checkClaude(&claude, dir)
		}
	})
	wg.Go(func() { checkOpenAI(&openai) })
	wg.Wait()
	fmt.Fprint(out, "\nClaude\n", claude.String(), "\nOpenAI\n", openai.String(), "\nPanel\n")
	if c, err := a.config(); err != nil {
		line(out, "Setup", "%s", err)
	} else {
		address := c.Panel
		if c.isCalled() {
			address = "the panel calls this computer through SSH"
		}
		line(out, "Address", "%s, as %q", address, c.Computer)
		if err := a.writable(); err != nil {
			line(out, "Problem", "%s, so nothing would be sent", err)
		}
		line(out, "Background", "%s", a.background(c))
		crash := filepath.Join(a.stateDir(), crashFile)
		if info, err := os.Stat(crash); err == nil && info.Size() > 0 {
			line(out, "Last crash", "%s, see %s", when(info.ModTime(), time.Now()), inHome(crash))
		}
		if _, err := findTool("claude"); err == nil && !hasStatusLine() {
			line(out, "Status line", "not set up. %s", c.again())
		}
		if s := a.lastSent(); s != nil {
			result := "accepted"
			if s.Error != "" {
				result = "not sent: " + s.Error
			}
			line(out, "Status line", "%s, %s", when(time.UnixMilli(s.At), time.Now()), result)
		}
		if r := (round{}); a.load(roundFile, &r) {
			line(out, "Last poll", "%s", when(time.UnixMilli(r.At), time.Now()))
			for _, result := range r.Claude {
				line(out, "  Claude", "%s", result)
			}
			line(out, "  OpenAI", "%s", r.OpenAI)
		}
	}
	if live {
		fmt.Fprint(out, "\nStatus line\n")
		checkStatusLine(out, reports, liveErr, weekly)
	}
}

// again tells the user how to do the setup again.
func (c config) again() string {
	switch {
	case c.throughSSH():
		return "Set this up again from the computer in front of you, with tokentanks-reporter workstation"
	case c.isCalled():
		return "Set this up again from a computer in the panel's network, with tokentanks-reporter server"
	}
	return "Paste the command from the panel's settings page again"
}

// background says how the reporter is doing that keeps running.
func (a app) background(c config) string {
	lock, err := a.lock("run.lock")
	if err == nil {
		lock.Close()
		switch {
		case !job.none():
			return "nothing runs. " + c.again() // that tells why, if it does not help
		case c.isCalled():
			return fmt.Sprintf("nothing runs, because %v. So the panel gets nothing", errNoJob)
		}
		return fmt.Sprintf("nothing runs, because %v. The panel gets only Claude's numbers, after each reply", errNoJob)
	}
	var last contact
	switch {
	case !errors.Is(err, errRunning):
		return err.Error()
	case !a.load(contactFile, &last):
		return "running"
	case last.Error != "":
		advice := ""
		if last.Error == cannotReach.Error() && !c.throughSSH() {
			advice = ". If other computers reach it: " + blocked
		}
		return fmt.Sprintf("running, but since %s: %s%s", when(time.UnixMilli(last.At), time.Now()), last.Error, advice)
	}
	return fmt.Sprintf("running, and the panel answers since %s", when(time.UnixMilli(last.At), time.Now()))
}

func line(out io.Writer, name, format string, args ...any) {
	fmt.Fprintf(out, "  %-14s %s\n", name, fmt.Sprintf(format, args...))
}

func limitText(w Window) string {
	return fmt.Sprintf("%g%% used, %d%% left, resets %s", w.UsedPercentage, w.left(), w.resets().Format("Mon 2 Jan 15:04 MST"))
}

// problem prints an error together with what the program itself said.
func problem(out io.Writer, err error) {
	line(out, "Problem", "%s", err)
	if f := (failure{}); errors.As(err, &f) && f.words != "" {
		line(out, "It says", "%s", f.words)
	}
}

func orMissing(s string) string {
	if s == "" {
		return "missing"
	}
	return s
}

func (a app) checkClaude(out io.Writer, login string) *Window {
	claude, ok := checkVersion(out, "Claude Code", "claude", oldestClaude)
	if !ok {
		return nil
	}
	claude.login = login
	auth, err := readClaudeAuth(claude)
	var id Identity
	if err == nil {
		id, err = auth.identity()
	}
	if err != nil {
		problem(out, err)
		return nil
	}
	line(out, "Signed in as", "%s", shortEmail(id.Email))
	line(out, "Account code", "%s", id.Account)
	line(out, "Plan", "%s (subscriptionType %s, planTier %s)", orMissing(id.Plan), orMissing(auth.SubscriptionType), orMissing(auth.PlanTier))
	if from, to, known := auth.ends(); known {
		line(out, "Login ends", "between %s and %s. Sign in again before", from.Local().Format("Mon 2 Jan"), to.Local().Format("Mon 2 Jan 2006"))
	}
	usage, err := readClaudeUsage(claude)
	if err != nil {
		problem(out, err)
	}
	for _, l := range usage.Limits {
		name := l.Kind
		switch {
		case l.Kind == "weekly_all":
			name = "Weekly limit"
		case l.Kind == "session":
			name = "5-hour limit"
		case l.Model != "":
			name = l.Model + " limit"
		}
		line(out, name, "%s", limitText(l.Window))
	}
	if err == nil && usage.Weekly == nil && usage.NoTime {
		problem(out, errNoTime)
	}
	if err == nil && !usage.Fresh {
		line(out, "Note", "Claude Code could not get new numbers; these are older, and poll does not send them")
	}
	if usage.Weekly != nil && usage.Fresh && login == "" { // older numbers can be those of an earlier login
		a.checkOwner(out, id, *usage.Weekly)
	}
	return usage.Weekly
}

// checkOwner says when poll would not send these numbers under the name that Claude Code gives. Either this name is
// wrong, or an earlier one was. Only the user can tell.
func (a app) checkOwner(out io.Writer, id Identity, weekly Window) {
	accounts := a.knownAccounts()
	who, _, err := match(id, weekly, accounts, func() (Window, error) { return weekly, nil })
	switch {
	case err != nil:
		line(out, "Problem", "these numbers are not sent.")
	case who.Account != id.Account:
		line(out, "Problem", "these numbers are sent for %s (%s).", shortEmail(who.Email), who.Account)
	default:
		return
	}
	wrong := contradicting(id, weekly, accounts)
	for _, k := range wrong {
		when := "this time"
		if k.Account == id.Account {
			when = "another time: " + k.Weekly.resets().Format("Mon 15:04 MST")
		}
		line(out, "", "%s (%s) is known to reset at %s", shortEmail(k.Email), k.Account, when)
	}
	line(out, "", "Sign in again with /login. If this stays although the name above is right, delete")
	for _, k := range wrong {
		line(out, "", "%s", inHome(filepath.Join(a.stateDir(), accountFile(k.Account))))
	}
}

// inHome shortens a path, so that it does not show the user's name.
func inHome(path string) string {
	home, _ := os.UserHomeDir()
	if rest, ok := strings.CutPrefix(path, home); ok && home != "" {
		return "~" + rest
	}
	return path
}

func checkOpenAI(out io.Writer) {
	codex, ok := checkVersion(out, "Codex CLI", "codex", oldestCodex)
	if !ok {
		return
	}
	acc, lim, err := readCodex(codex, patience)
	var r Report
	if err == nil {
		r, err = openaiReport(acc, lim)
	}
	if err != nil {
		problem(out, err)
		return
	}
	line(out, "Signed in as", "%s", orMissing(shortEmail(r.Email)))
	line(out, "Account code", "%s", r.Account)
	line(out, "Plan", "%s (planType %s)", orMissing(r.Plan), orMissing(lim.general().Plan))
	line(out, "Weekly limit", "%s", limitText(r.Weekly))
	if r.BankedResets != nil {
		line(out, "Banked resets", "%d", *r.BankedResets)
	}
}

// checkVersion shows a program's version and says whether it is there and new enough.
func checkVersion(out io.Writer, title, name, oldest string) (t tool, ok bool) {
	t, version, err := installed(name, oldest)
	if errors.As(err, new(notInstalled)) {
		line(out, title, "%s", err)
		return t, false
	}
	if version != "" {
		line(out, title, "%s", version)
	}
	if err != nil {
		problem(out, err)
	}
	return t, err == nil
}

// installed finds a program and its version. The error says why the program cannot be used: it is not
// there, does not start or is too old.
func installed(name, oldest string) (t tool, version string, err error) {
	t, err = findTool(name)
	if err != nil {
		return t, "", err
	}
	out, err := t.ask("--version")
	if err != nil {
		return t, "", err
	}
	version = firstLine(out)
	t.version = version
	number, advice := versionNumbers.FindString(version), "run: "+name+" update"
	switch {
	case t.inEditor():
		version += ", the copy inside the VS Code extension"
		advice = "update the Claude Code extension in VS Code, or install Claude Code for the terminal"
	case name == "codex" && older(number, "0.126.0"): // it has no such command and would start a session with this task
		advice = "run: npm install -g @openai/codex@latest, or brew upgrade codex"
	}
	if older(number, oldest) {
		err = fmt.Errorf("version %s is too old, needs %s or newer; %s", number, oldest, advice)
	}
	return t, version, err
}

var versionNumbers = regexp.MustCompile(`(\d+)\.(\d+)\.(\d+)`)

// older compares version numbers, which may have other text around them.
func older(version, than string) bool {
	a, b := versionNumbers.FindStringSubmatch(version), versionNumbers.FindStringSubmatch(than)
	for i := 1; i < len(a) && i < len(b); i++ {
		x, _ := strconv.Atoi(a[i])
		y, _ := strconv.Atoi(b[i])
		if x != y {
			return x < y
		}
	}
	return false
}

func checkStatusLine(out io.Writer, reports []Report, err error, usage *Window) {
	switch {
	case err != nil:
		line(out, "Problem", "%s", err)
	case len(reports) == 0:
		line(out, "Problem", "no report arrived; was there a reply, and did the bottom line show a percentage?")
	default:
		r := reports[len(reports)-1]
		line(out, "Reports", "%d arrived", len(reports))
		line(out, "Last one", "%s, account code %s", limitText(r.Weekly), r.Account)
		if usage == nil {
			line(out, "Problem", "cannot be compared, because /usage gave no limits")
		} else if !sameWeek(r.Weekly.ResetsAt, usage.ResetsAt) {
			line(out, "Problem", "this is not the week that /usage shows")
		}
	}
}

// openClaude opens Claude Code once with this program as its status line, in a temporary setup that
// reports to this process instead of the panel. Everything else is as in daily use. The settings of
// this computer are not changed.
func openClaude(out io.Writer, claude tool) ([]Report, error) {
	exe, err := os.Executable()
	if err != nil {
		return nil, errors.New("this program cannot find its own file")
	}
	if strings.Contains(filepath.Base(exe), " ") {
		return nil, errors.New("rename this program first: its name must not contain a space")
	}
	// When the terminal window is closed in the middle of a check, its folder stays behind.
	left, _ := filepath.Glob(filepath.Join(os.TempDir(), "tokentanks-check-*"))
	for _, dir := range left {
		if info, err := os.Stat(dir); err == nil && time.Since(info.ModTime()) > 24*time.Hour {
			os.RemoveAll(dir)
		}
	}
	dir, err := os.MkdirTemp("", "tokentanks-check-")
	if err != nil {
		return nil, errors.New("cannot create a temporary folder")
	}
	defer os.RemoveAll(dir)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		return nil, errors.New("cannot open a local port")
	}
	defer listener.Close()

	var mu sync.Mutex
	var reports []Report
	go receive(listener, func(path, _ string, message []byte) (int, []byte) {
		if path == "/api/v1/proof" {
			return proveTo(message, "check")
		}
		var r Report
		if json.Unmarshal(message, &r) == nil {
			mu.Lock()
			reports = append(reports, r)
			mu.Unlock()
		}
		return 204, nil
	})

	// Windows runs the command in Git Bash or in PowerShell. A quoted program works in only one of the
	// two, so the program is found through the PATH.
	command := fmt.Sprintf(`%s statusline -home "%s"`, filepath.Base(exe), filepath.ToSlash(dir))
	settings := filepath.Join(dir, "settings.json")
	for name, v := range map[string]any{
		"config.json":   config{Panel: "http://" + listener.Addr().String(), Key: "check", Computer: "check"},
		"settings.json": map[string]any{"statusLine": map[string]string{"type": "command", "command": command}},
	} {
		b, _ := json.Marshal(v)
		if os.WriteFile(filepath.Join(dir, name), b, 0o600) != nil {
			return nil, errors.New("cannot write to a temporary folder")
		}
	}
	fmt.Fprint(out, "Claude Code opens now, with a temporary line at the bottom.\n"+
		"  1. Type: hi\n  2. After the reply, compare that line with /usage\n  3. Type: /exit\n\n")
	cmd := exec.Command(claude.path, "--settings", settings)
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	cmd.Env = append(os.Environ(), "PATH="+filepath.Dir(exe)+string(os.PathListSeparator)+os.Getenv("PATH"))
	cmd.Run()

	for i := 0; i < 100 && (app{home: dir}).sending(); i++ { // the last report can still be on its way
		time.Sleep(100 * time.Millisecond)
	}
	mu.Lock()
	defer mu.Unlock()
	if s := (app{home: dir}).lastSent(); len(reports) == 0 && s != nil && s.Error != "" {
		return nil, errors.New("no report arrived: " + s.Error)
	}
	return reports, nil
}
