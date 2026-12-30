package main

import (
	"bufio"
	"cmp"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"maps"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"time"
)

// job keeps the reporter running in the background: from now on, and again whenever the user signs in to the computer
// (R-11). Each system has its own way. The tests have another one.
var job = struct {
	none    func() bool                // nothing can run in the background here
	install func(program string) error // also after an update
	remove  func() error
	stay    func() (changed bool, err error) // it also runs when the user is not signed in
	leave   func() error
}{noJob, installJob, removeJob, stayOn, stayOff}

// errNoJob does not end the setup: the status line works without a job.
var errNoJob = errors.New("this computer has no systemd for you")

var firstRound = 2 * time.Minute // the longest time until the first numbers are there. The tests shorten it

const nameLength = 32 // of a computer, in bytes. The panel cuts off the rest

// setup makes this computer report by itself (R-2). It is the last part of the command on the panel's settings page: that
// has put this program into its folder, as "new". Doing it again updates everything.
func (a app) setup(ctx context.Context, words []string, stdin io.Reader, stdout, stderr io.Writer) int {
	c, err := a.newConfig(words, stdin)
	if err == nil {
		err = a.setUp(ctx, c, stdout)
	}
	switch err {
	case nil:
		return 0
	case notCalled:
		fmt.Fprintln(stderr, "The panel has not called. This computer is ready for it.")
	default:
		fmt.Fprintf(stderr, "Not set up: %s.\n", err)
	}
	return 1
}

// newConfig takes the panel's address, the device key and perhaps a name for this computer. "-" means that they come from
// the input, because on a computer that others use too, everybody can see how a program was called (see workstation).
func (a app) newConfig(words []string, stdin io.Reader) (config, error) {
	old, err := a.config()
	if len(words) == 0 && err == nil {
		return old, nil // to do everything again as it is
	}
	if len(words) == 1 && words[0] == "-" {
		line, _ := bufio.NewReader(stdin).ReadString('\n')
		words = strings.Fields(line)
	}
	if len(words) < 2 {
		return config{}, errors.New("copy the whole command from the panel's settings page")
	}
	c := config{Panel: words[0], Key: words[1], Computer: strings.Join(words[2:], " ")}
	proposed, isProposal := strings.CutPrefix(c.Computer, "?") // see workstation
	if isProposal || c.Computer == "" {
		c.Computer = cmp.Or(old.Computer, proposed)
	}
	if c.Computer == "" {
		c.Computer, _ = os.Hostname()
		c.Computer, _, _ = strings.Cut(c.Computer, ".") // a Mac adds ".local"
	}
	if c.Computer == "" {
		return config{}, errors.New(`this computer has no name. Add one at the end of the command, such as "laptop"`)
	}
	for len(c.Computer) > nameLength {
		letters := []rune(c.Computer)
		c.Computer = string(letters[:len(letters)-1])
	}
	return c, nil
}

func (a app) setUp(ctx context.Context, c config, stdout io.Writer) error {
	if err := mayInstall(); err != nil {
		return err
	}
	here := "this computer"
	if c.throughSSH() || c.isCalled() { // the user is in front of another one
		here = c.Computer
	}
	if err := a.tried(ctx, c, here); err != nil {
		return err
	}
	if c.isCalled() {
		fmt.Fprintf(stdout, "On the panel, this computer is called %q.\n", c.Computer)
	} else {
		fmt.Fprintf(stdout, "The panel answers. There, this computer is called %q.\n", c.Computer)
	}

	if !c.isCalled() { // perhaps it was a server until now. Before anything else, because the new settings no longer tell
		if err := a.noLongerCalled(here, stdout); err != nil {
			return err
		}
	}
	program, err := a.place()
	if err == nil {
		err = a.saveConfig(c)
	}
	if err == nil {
		err = a.saveTerminal(c.throughSSH() || c.isCalled())
	}
	if err != nil {
		return err
	}
	if c.throughSSH() || c.isCalled() { // this program has no terminal around it
		a.likeTerminal()
	}
	fmt.Fprintf(stdout, "The reporter is in %s.\n", inHome(a.home))
	hasLine := a.setUpStatusLine(program, stdout)

	err = a.stopRunning()
	since := time.Now()
	if err == nil {
		err = job.install(program)
	}
	switch {
	case err == errNoJob && !hasLine:
		return fmt.Errorf("nothing can run in the background either, because %w. So nothing would tell the panel anything", err)
	case err == errNoJob:
		fmt.Fprintf(stdout, "Nothing can run in the background, because %v. So the panel gets all numbers now, and later only Claude's, after each reply.\n", err)
		a.poll(ctx, stdout, stdout)
	case err != nil:
		return fmt.Errorf("the reporter cannot run in the background: %w", err)
	default:
		if c.isCalled() {
			if err = a.beCalled(c, stdout); err == nil {
				err = a.waitForCall(since, stdout)
			}
		} else {
			fmt.Fprintf(stdout, "It runs in the background, now and whenever you sign in to %s.\n%s", here, goodToKnow)
		}
		if err == nil {
			err = a.waitForRound(since, !c.isCalled(), stdout)
		}
		if err != nil {
			return err
		}
	}
	undo := "To undo all this"
	if c.throughSSH() || c.isCalled() {
		undo += ", type on " + here
	}
	fmt.Fprintf(stdout, "Done. %s: %s remove\n", undo, inHome(program))
	return nil
}

// tried makes sure that this will work. Nothing changes here before the panel has accepted a test report. A panel that
// calls can do so only afterwards.
func (a app) tried(ctx context.Context, c config, here string) error {
	if c.isCalled() {
		switch {
		case runtime.GOOS != "linux":
			return errors.New("a server has to be a Linux computer")
		case !goodKey.MatchString(c.Key):
			return errors.New("the panel's key is damaged. Try again")
		case job.none():
			return errNoJob
		}
		return nil
	}
	switch err := post(ctx, c, testReport()); {
	case err == panelIsOff:
		return err
	case err == notYet:
		return errors.New("the panel takes no reports yet, probably because it has just started. Wait a minute and try again")
	case c.throughSSH() && err == cannotReach:
		return fmt.Errorf("there is no way back to the panel. Connect and try again. If that does not help, the SSH server of %s does not allow it (AllowTcpForwarding)", here)
	case c.throughSSH() && (err == errNoWay || errors.As(err, new(notReached))):
		return fmt.Errorf("the way back to the panel does not work. Close all connections to %s and try again. If that does not help, "+
			"set up the computer from which you connect again, with its own command from the panel's settings page", here)
	case errors.As(err, new(notReached)):
		return fmt.Errorf("%w. This computer has to be in the same network as the panel%s", err, otherApp)
	case err != nil:
		return fmt.Errorf("%w. Copy the command from the panel's settings page again", err)
	}
	return nil
}

// place puts this program where the status line and the background job look for it. A running program can be renamed on
// every system. On Windows, it cannot be replaced.
func (a app) place() (program string, err error) {
	program = filepath.Join(a.home, "tokentanks-reporter")
	if runtime.GOOS == "windows" {
		program += ".exe"
	}
	own, err := os.Executable()
	if err != nil {
		return "", err
	}
	if err = os.MkdirAll(a.home, 0o700); err != nil {
		return "", errors.New("cannot make the folder " + inHome(a.home))
	}
	onlyForMe(a.home) // the device key will be in there
	old := ""
	if there, err := os.Stat(program); err == nil {
		if self, err := os.Stat(own); err == nil && os.SameFile(there, self) {
			return program, nil
		}
		if runtime.GOOS == "windows" {
			before, _ := filepath.Glob(filepath.Join(a.home, "old-*.exe")) // of earlier updates. They have ended by now
			for _, file := range before {
				os.Remove(file)
			}
			old = filepath.Join(a.home, time.Now().Format("old-20060102150405.exe"))
			if err := os.Rename(program, old); err != nil {
				return "", errors.New("cannot replace the reporter that is there")
			}
		}
	}
	if filepath.Dir(own) != a.home || os.Rename(own, program) != nil {
		err = copyProgram(own, program)
	}
	if err != nil {
		if old != "" {
			os.Rename(old, program)
		}
		return "", errors.New("cannot write to the folder " + inHome(a.home))
	}
	return program, nil
}

func copyProgram(from, to string) error {
	b, err := os.ReadFile(from)
	if err == nil {
		err = os.WriteFile(to+".part", b, 0o700)
	}
	if err == nil {
		err = os.Rename(to+".part", to)
	}
	return err
}

func (a app) saveConfig(c config) error {
	b, _ := json.MarshalIndent(c, "", "  ")
	path := filepath.Join(a.home, "config.json")
	err := os.WriteFile(path+".part", append(b, '\n'), 0o600)
	if err == nil {
		err = os.Rename(path+".part", path)
	}
	if err != nil {
		return errors.New("cannot write to the folder " + inHome(a.home))
	}
	return nil
}

// fromTerminal are settings that Claude Code and Codex may need. A Mac and Linux usually read them from files that only a
// terminal reads, so the background job would not have them.
var fromTerminal = []string{"PATH", "CLAUDE_CONFIG_DIR", "CODEX_HOME", "HTTPS_PROXY", "HTTP_PROXY", "NO_PROXY",
	"https_proxy", "http_proxy", "no_proxy", "NODE_EXTRA_CA_CERTS"}

const terminalFile = "terminal.json"

func (a app) saveTerminal(throughSSH bool) error {
	there, said := map[string]string{}, map[string]string{}
	if throughSSH {
		said = inTerminal()
	}
	if throughSSH && len(said) == 0 { // the shell gave no answer this time
		a.load(terminalFile, &there)
	}
	for _, name := range fromTerminal {
		if value := os.Getenv(name); value != "" {
			there[name] = value
		}
	}
	maps.Copy(there, said)
	return a.save(terminalFile, there)
}

var shellTime = 10 * time.Second // the user's files can do anything

// inTerminal asks the user's shell what a terminal on this computer has set. A command that comes through SSH has less, because
// the shell reads some of its files only for a person.
func inTerminal() map[string]string {
	ctx, cancel := context.WithTimeout(context.Background(), shellTime)
	defer cancel()
	cmd := exec.CommandContext(ctx, os.Getenv("SHELL"), "-ilc", `printf '\0'; env -0`) // what the files print ends up before the first zero
	detach(cmd)
	cmd.WaitDelay = time.Second
	out, _ := cmd.Output()
	there := map[string]string{}
	for line := range strings.SplitSeq(string(out), "\x00") {
		if name, value, _ := strings.Cut(line, "="); value != "" && slices.Contains(fromTerminal, name) {
			there[name] = value
		}
	}
	return there
}

// joinPaths puts one PATH after the other, with each folder only once. A program that npm has installed on Windows does not
// start any more when the whole of it has 8192 characters.
func joinPaths(paths ...string) string {
	const between = string(os.PathListSeparator)
	var all []string
	there := map[string]bool{"": true}
	for _, dir := range strings.Split(strings.Join(paths, between), between) {
		same := dir
		if runtime.GOOS == "windows" {
			same = strings.ToLower(strings.TrimSuffix(dir, `\`))
		}
		if !there[same] {
			there[same] = true
			all = append(all, dir)
		}
	}
	return strings.Join(all, between)
}

// likeTerminal gives this program the settings of the terminal in which somebody ran setup. It should also find the same copy
// of Claude Code and Codex, when there are two. On Windows, the present PATH can be the newer one.
func (a app) likeTerminal() {
	var there map[string]string
	a.load(terminalFile, &there)
	for name, value := range there {
		switch now := os.Getenv(name); {
		case now == "":
			os.Setenv(name, value)
		case name == "PATH" && runtime.GOOS == "windows":
			os.Setenv(name, joinPaths(now, value))
		case name == "PATH":
			os.Setenv(name, joinPaths(value, now))
		}
	}
}

// setUpStatusLine adds this program to Claude Code's settings (PRD 7.4), and says whether it is there. Without it, the panel
// still gets the numbers every 10 minutes, so nothing that goes wrong here ends the setup.
func (a app) setUpStatusLine(program string, stdout io.Writer) bool {
	const without = "Without its status line, the panel gets no numbers right after a reply.\n"
	if _, _, err := installed("claude", oldestClaude); err != nil {
		fmt.Fprintf(stdout, "Claude Code: %s. Do this setup again when it is ready. "+without, err)
		return false
	}
	path, err := claudeSettings()
	shell := claudeShell()
	if err == nil && shell != "" { // does "~" mean the same folder there?
		cmd := exec.Command(shell, "-c", strings.TrimSuffix(ourLine, "statusline")+"version")
		hideWindow(cmd)
		if said, _ := cmd.Output(); firstLine(said) != version {
			err = fmt.Errorf("its shell does not find %s", inHome(program))
		}
	}
	changed, shared := false, false
	if err == nil {
		changed, err = a.change(path, func(text []byte) ([]byte, error) {
			text, err := addStatusLine(text, shell)
			shared = strings.Contains(string(text), " -pass || cat; }")
			return text, err
		})
	}
	switch {
	case err != nil:
		fmt.Fprintf(stdout, "Claude Code's status line stays as it is: %s. "+without, err)
	case !changed:
		fmt.Fprintln(stdout, "Claude Code's status line has it already.")
	case shared:
		fmt.Fprintln(stdout, "Claude Code's status line stays yours. The reporter reads along.")
	default:
		fmt.Fprintf(stdout, "Claude Code shows the limits at the bottom now (%s).\n", inHome(path))
	}
	return err == nil
}

// waitForRound shows how the first round of the background job goes. That proves more than a test from here: on a Mac, for
// example, this program may reach the panel when the job may not.
func (a app) waitForRound(since time.Time, advise bool, stdout io.Writer) error {
	fmt.Fprintln(stdout, "Reading the limits. This takes about 20 seconds.")
	reached, told := false, ""
	for end := time.Now().Add(firstRound); time.Now().Before(end); time.Sleep(200 * time.Millisecond) {
		var r round
		if a.load(roundFile, &r) && r.At >= since.UnixMilli() {
			for _, result := range r.Claude {
				fmt.Fprintf(stdout, "  Claude: %s\n", result)
			}
			fmt.Fprintf(stdout, "  OpenAI: %s\n", r.OpenAI)
			return nil
		}
		var now contact
		if !a.load(contactFile, &now) || now.At < since.UnixMilli() {
			continue
		}
		reached = now.Error == ""
		if now.Error != told {
			if told = now.Error; told != "" && advise {
				fmt.Fprintf(stdout, "  In the background: %s. %s.\n", told, blocked)
			}
		}
	}
	switch {
	case reached:
		fmt.Fprintln(stdout, "  They take longer this time, for example because Codex has just been installed. The panel gets them as soon as they are there.")
		return nil
	case told != "":
		return errors.New("in the background, the reporter does not reach the panel")
	}
	return errors.New("the reporter does not start in the background. " + notStarted)
}

// remove undoes the setup.
func (a app) remove(stdout, stderr io.Writer) int {
	failed := 0
	try := func(what string, err error) {
		if err != nil {
			fmt.Fprintf(stderr, "%s: %s.\n", what, err)
			failed = 1
		}
	}
	try("The background job", job.remove()) // first, or it would start the reporter again
	try("The reporter in the background", a.stopRunning())
	path, err := claudeSettings()
	if err == nil {
		_, err = a.change(path, removeStatusLine)
	}
	try("Claude Code's status line", err)
	try("The panel's way to this computer", a.noLongerCalled("this computer", stdout))
	workstations, err := a.removeWays()
	try("The SSH settings", err)
	if failed == 0 {
		fmt.Fprintf(stdout, "The reporter does not run any more. The folder %s is still there. "+aboutLogins+"\n", inHome(a.home))
	}
	if c, err := a.config(); err == nil && c.throughSSH() {
		fmt.Fprintln(stdout, "On the computer from which you connect, the way back is still in ~/.ssh/config.")
	}
	if len(workstations) > 0 {
		fmt.Fprintf(stdout, "On %s, the reporter is still there. Type ~/.tokentanks/tokentanks-reporter remove there, too.\n", strings.Join(workstations, " and "))
	}
	return failed
}
