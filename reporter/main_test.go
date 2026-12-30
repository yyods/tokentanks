package main

import (
	"bufio"
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

// late is how late a busy computer may be. It is less than the 5 seconds that the panel gets for an answer (sendTimeout), so a test still
// sees when they begin again.
const late = 4 * time.Second

// TestMain lets copies of this test program stand in for the real ones: named "claude" or "codex" it
// plays the command line tool, and named "tokentanks-reporter" it is the reporter itself. No test
// talks to a real account.
func TestMain(m *testing.M) {
	systemDirs = nil                   // no test may find a real program, or change what runs in the background on this computer
	panelName = os.Getenv("TEST_NAME") // or ask the real panel
	dir := cmp.Or(os.Getenv("TEST_DIR"), filepath.Dir(os.Args[0]))
	job.none = func() bool { return false }
	job.install, job.remove = fakeJob, func() error { return os.Remove(filepath.Join(dir, "job")) }
	job.stay = func() (bool, error) {
		return !exists(dir, "stays on"), os.WriteFile(filepath.Join(dir, "stays on"), nil, 0o600)
	}
	job.leave = func() error {
		if exists(dir, "must stay on") {
			return errors.New("ask an administrator")
		}
		return os.Remove(filepath.Join(dir, "stays on"))
	}
	hostKeyFile = filepath.Join(dir, "host_key")
	switch strings.TrimSuffix(filepath.Base(os.Args[0]), ".exe") {
	case "claude":
		fakeClaude(dir)
	case "codex":
		fakeCodex(dir)
	case "ssh":
		fakeSSH(dir)
	case "tokentanks-reporter", "new":
		time.AfterFunc(5*time.Minute, func() { os.Exit(1) }) // when a test was broken off, nobody else ends it
		again = []time.Duration{time.Second, time.Second}
		for name, limit := range map[string]*time.Duration{"PATIENCE": &patience, "TOO_OLD": &tooOld, "INDEX_TIME": &indexTime,
			"HELLOS": &betweenHellos, "TRIES": &betweenTries, "LOOKS": &betweenLooks, "ROUNDS": &betweenRounds, "COSTS": &betweenCosts,
			"FIRST_ROUND": &firstRound, "FAR": &farTimeout, "FINDS": &findsRun, "FIRST_CALL": &firstCall} {
			if d, err := time.ParseDuration(os.Getenv("TEST_" + name)); err == nil {
				*limit = d
			}
		}
		if d, err := time.ParseDuration(os.Getenv("TEST_CRASH")); err == nil {
			time.AfterFunc(d, func() { panic("made up") })
		}
		wayThere, wayHere = os.Getenv("TEST_THERE"), cmp.Or(os.Getenv("TEST_HERE"), "127.0.0.1:0") // the usual ports are for the real one
		programsPort, throughRun = os.Getenv("TEST_PROGRAMS"), os.Getenv("TEST_THROUGH_RUN") != ""
		os.Exit(run(os.Args[1:], os.Stdin, os.Stdout, os.Stderr))
	default:
		os.Exit(m.Run())
	}
}

// note adds a line to a file.
func note(dir, name, text string) {
	f, _ := os.OpenFile(filepath.Join(dir, name), os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o600)
	fmt.Fprintln(f, text)
	f.Close()
}

func exists(dir, name string) bool {
	_, err := os.Stat(filepath.Join(dir, name))
	return err == nil
}

// slow waits as long as a file says, and then notes that nobody has stopped this program.
func slow(dir, name, calls string) {
	if b, err := os.ReadFile(filepath.Join(dir, name)); err == nil {
		wait, _ := time.ParseDuration(string(b))
		time.Sleep(wait)
		note(dir, calls, "finished")
	}
}

func fakeClaude(dir string) {
	note(dir, "claude.calls", strings.Join(os.Args[1:], " "))
	if own := os.Getenv("CLAUDE_CONFIG_DIR"); own != "" { // each login has its own answers
		dir = own
	}
	switch os.Args[1] {
	case "--version":
		if v, err := os.ReadFile(filepath.Join(dir, "claude.version")); err == nil {
			fmt.Println(string(v))
			return
		}
		fmt.Println("9.9.9 (Claude Code)")
		return
	case "--settings":
		fakeSession(os.Args[2])
		return
	case "-p":
		if once, err := os.ReadFile(filepath.Join(dir, "usage.first")); err == nil {
			os.Remove(filepath.Join(dir, "usage.first"))
			os.Stdout.Write(once)
			return
		}
		slow(dir, "usage.delay", "claude.calls")
		usage, err := os.ReadFile(filepath.Join(dir, "usage.json"))
		if err != nil {
			os.Exit(1)
		}
		os.Rename(filepath.Join(dir, "claude.next.json"), filepath.Join(dir, "claude.json")) // just now, the user signs in to another account
		os.Rename(filepath.Join(dir, "claude.next.delay"), filepath.Join(dir, "claude.delay"))
		os.Stdout.Write(usage)
		return
	}
	if exists(dir, "claude.update") { // just now, an update takes this program away
		self, _ := os.Executable()
		os.Rename(self, filepath.Join(dir, "claude.old"))
	}
	slow(dir, "claude.delay", "claude.calls")
	answer, err := os.ReadFile(filepath.Join(dir, "claude.json"))
	if err != nil {
		answer = []byte(`{"loggedIn":false,"authMethod":"none"}`)
	}
	os.Stdout.Write(answer)
	if strings.Contains(string(answer), `"loggedIn":false`) {
		os.Exit(1)
	}
}

// fakeSession runs the status line from a settings file, first without and then with numbers, in the shell
// Claude Code would use. On Windows that is PowerShell when Git Bash is not installed.
func fakeSession(settings string) {
	var s struct{ StatusLine struct{ Command string } }
	b, _ := os.ReadFile(settings)
	json.Unmarshal(b, &s)
	for _, input := range []string{noNumbers("s"), status("s", 7, claudeReset, 100)} {
		cmd := exec.Command("sh", "-c", s.StatusLine.Command)
		if runtime.GOOS == "windows" {
			cmd = exec.Command("powershell", "-NoProfile", "-Command", s.StatusLine.Command)
		}
		cmd.Stdin = strings.NewReader(input)
		cmd.Stdout, cmd.Stderr = os.Stdout, os.Stderr
		cmd.Run()
	}
}

// fakeCodex answers like `codex app-server`: only after "initialize", with other messages in between.
func fakeCodex(dir string) {
	if len(os.Args) == 2 && os.Args[1] == "--version" {
		if v, err := os.ReadFile(filepath.Join(dir, "codex.version")); err == nil {
			fmt.Println(string(v))
			return
		}
		fmt.Println("codex-cli 9.9.9")
		return
	}
	answers := map[string]json.RawMessage{}
	b, _ := os.ReadFile(filepath.Join(dir, "codex.json"))
	json.Unmarshal(b, &answers)
	if _, old := answers["old"]; old && len(os.Args) > 2 {
		os.Exit(1) // does not know the option
	}
	if _, busy := answers["busy"]; busy { // finishes its work, then sees that nobody is waiting
		io.Copy(io.Discard, os.Stdin)
		time.Sleep(time.Second)
		note(dir, "codex.calls", "finished")
		return
	}
	defer slow(dir, "codex.delay", "codex.calls") // before it ends
	ready := false
	for in := bufio.NewScanner(os.Stdin); in.Scan(); {
		var m struct {
			ID     *int   `json:"id"`
			Method string `json:"method"`
		}
		json.Unmarshal(in.Bytes(), &m)
		note(dir, "codex.calls", m.Method)
		if held := exists(dir, "codex.hold"); held { // no answer as long as this file is there
			for exists(dir, "codex.hold") {
				time.Sleep(20 * time.Millisecond)
			}
			note(dir, "codex.calls", "finished")
		}
		if m.ID == nil {
			ready = ready || m.Method == "initialized"
			continue
		}
		fmt.Println(`{"method":"skills/changed","params":{"id":2}}`)
		fmt.Printf("{\"id\":%d,\"method\":\"server/asksSomething\"}\n", *m.ID)
		answer, ok := answers[m.Method]
		switch {
		case m.Method == "initialize":
			fmt.Printf("{\"id\":%d,\"result\":{\"userAgent\":\"x\"}}\n", *m.ID)
		case !ready || !ok:
			fmt.Printf("{\"id\":%d,\"error\":{\"code\":-32600,\"message\":\"no\"}}\n", *m.ID)
		default:
			fmt.Printf("{\"id\":%d,\"result\":%s}\n", *m.ID, answer)
		}
	}
}
