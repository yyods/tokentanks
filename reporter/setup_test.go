package main

import (
	"cmp"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

// fakeJob starts the reporter once, in place of the system's own way.
func fakeJob(program string) error {
	switch dir := os.Getenv("TEST_DIR"); {
	case exists(dir, "no job"):
		return errNoJob
	case exists(dir, "job fails"):
		return errors.New("no luck today")
	}
	note(os.Getenv("TEST_DIR"), "job", program)
	cmd := exec.Command(program, "run")
	cmd.Env = append(os.Environ(), "PATH=") // a background job knows less than a terminal
	detach(cmd)
	return cmd.Start()
}

// fakeSSH knows the user's settings. A connection leads to this computer, but to the folder of another user.
func fakeSSH(dir string) {
	home, _ := os.UserHomeDir()
	if os.Args[1] == "-G" {
		b, _ := os.ReadFile(filepath.Join(home, ".ssh", "config"))
		here := false
		fmt.Printf("user me\nhostname %s\nport 2222\n", cmp.Or(os.Getenv("TEST_HOSTNAME"), os.Args[2]))
		for line := range strings.Lines(string(b)) {
			switch f := strings.Fields(line); {
			case strings.HasPrefix(line, "Nonsense"), len(f) == 3 && os.Getenv("TEST_STRICT") != "":
				fmt.Fprintln(os.Stderr, "Bad configuration option: nonsense")
				os.Exit(255)
			case len(f) > 1 && f[0] == "Host":
				_, host, found := strings.Cut(os.Args[2], "@")
				if !found {
					host = os.Args[2]
				}
				here = slices.Contains(f[1:], host)
			case here && len(f) == 3 && f[0] == "RemoteForward":
				fmt.Println(strings.ReplaceAll(strings.ToLower(strings.Join(f, " ")), "127.0.0.1", "[127.0.0.1]"))
			}
		}
		return
	}
	note(dir, "ssh.calls", strings.Join(os.Args[1:], " "))
	between := strings.Index(os.Args[5], ":127.0.0.1:") // after -T -o RemoteCommand=none -R
	there, err := net.Listener(nil), error(nil)
	if between > 0 {
		there, err = net.Listen("tcp4", os.Args[5][:between])
	}
	if between < 0 { // to a server, without a way back
	} else if os.Getenv("TEST_NO_FORWARD") != "" && err == nil {
		err = there.Close()
	} else if err != nil {
		fmt.Fprintln(os.Stderr, "Warning: remote port forwarding failed for listen port")
	} else {
		go func() {
			for {
				from, err := there.Accept()
				if err != nil {
					return
				}
				go func() {
					defer from.Close()
					to, err := net.Dial("tcp4", os.Args[5][between+1:])
					if err != nil {
						fmt.Fprintln(os.Stderr, "connect_to 127.0.0.1: failed.")
						return
					}
					defer to.Close()
					go io.Copy(to, from)
					io.Copy(from, to)
				}()
			}
		}()
	}
	cmd := exec.Command("/bin/sh", "-c", os.Args[len(os.Args)-1])
	other := filepath.Join(dir, "workstation")
	os.Mkdir(other, 0o700)
	cmd.Env = append(os.Environ(), "HOME="+other, "PATH="+other+"/bin:/usr/bin:/bin", "SHELL=/bin/bash", "SSH_CONNECTION=192.0.2.1 5555 10.1.2.3 2022")
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	if cmd.Run() != nil {
		os.Exit(1)
	}
}

// pasted does what the command from the settings page does: it puts the program into the user's folder as "new", and starts it.
// Each time it is another program, as after an update.
func (c *computer) pasted(args ...string) (said string, err error) {
	c.t.Helper()
	folder := filepath.Join(c.user, ".tokentanks")
	os.Mkdir(folder, 0o700)
	for i := 0; i < 100 && exists(folder, exe("new")) && os.Remove(filepath.Join(folder, exe("new"))) != nil; i++ {
		time.Sleep(20 * time.Millisecond) // Windows holds a program for a moment after its end
	}
	program, err := os.ReadFile(filepath.Join(c.bin, exe("tokentanks-reporter")))
	if runtime.GOOS != "darwin" { // it would not run there any more
		program = append(program, make([]byte, c.pastes)...) // each one is newer. Windows looks at such a file for some seconds
		c.pastes++
	}
	c.size = int64(len(program))
	if err == nil {
		err = os.WriteFile(filepath.Join(folder, exe("new")), program, 0o700)
	}
	if err != nil {
		c.t.Fatal(err)
	}
	for range 100 {
		// While another test starts a program, Linux may count this file as still being written
		if said, err = c.does(filepath.Join(folder, exe("new")), args...); err == nil || !strings.Contains(err.Error(), "text file busy") {
			break
		}
		time.Sleep(20 * time.Millisecond)
	}
	return said, err
}

// does runs the reporter with its usual folder, on a computer without other programs.
func (c *computer) does(program string, args ...string) (said string, err error) {
	c.t.Helper()
	c.home = filepath.Join(c.user, ".tokentanks")
	os.Symlink("/bin/sh", filepath.Join(c.bin, "sh")) // for the status line. Windows has none, and has its own way
	cmd := c.alone(args...)
	cmd.Path = program
	cmd.Args[0] = program
	cmd.Env = append(append(cmd.Env, "TEST_DIR="+c.bin, "TEST_HELLOS=50ms", "TEST_TRIES=250ms", "TEST_FIRST_ROUND=20s"), c.limits...)
	c.t.Cleanup(func() { app{home: c.home}.stopRunning() })
	out, err := cmd.CombinedOutput()
	return string(out), err
}

func (c *computer) runs() bool {
	lock, err := app{home: c.home}.lock("run.lock")
	if err == nil {
		lock.Close()
	}
	return err != nil
}

func TestSetup(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.user = filepath.Join(c.user, "สมชาย & O'Brien") // some people's folder has such a name
	settings := filepath.Join(c.user, ".claude", "settings.json")
	os.MkdirAll(filepath.Dir(settings), 0o700)
	os.WriteFile(settings, []byte(usualSettings), 0o600)
	says := func(said string, want ...string) {
		t.Helper()
		for _, w := range want {
			if !strings.Contains(said, w) {
				t.Errorf("no %q in:\n%s", w, said)
			}
		}
	}

	said, err := c.pasted("setup", c.panel.URL, "secret-key", "my", "laptop")
	if err != nil {
		t.Fatalf("%v:\n%s", err, said)
	}
	says(said, `called "my laptop"`, "Claude: sent", "OpenAI: sent", "Done.", "~"+string(filepath.Separator)+".tokentanks")
	if strings.Contains(said, "secret-key") || strings.Contains(said, c.user) {
		t.Errorf("shows too much:\n%s", said)
	}
	if r := c.next(); !r.Test || r.Computer != "my laptop" {
		t.Errorf("first %+v", r)
	}
	if a, b := c.next(), c.next(); a.Test || b.Test || a.Provider == b.Provider {
		t.Errorf("then %+v %+v", a, b)
	}
	program := filepath.Join(c.home, exe("tokentanks-reporter"))
	inPlace := func() {
		t.Helper()
		if info, err := os.Stat(program); err != nil || info.Size() != c.size || exists(c.home, exe("new")) || !c.runs() {
			t.Error("the new program is not in its place, or it does not run:", err)
		}
	}
	inPlace()
	if b, _ := os.ReadFile(settings); claudeShell() != "" && !strings.Contains(string(b), ourLine) {
		t.Errorf("no status line: %s\n%s", b, said)
	}

	// Once more, without a name, while everything runs
	said, err = c.pasted("setup", c.panel.URL, "secret-key")
	if err != nil {
		t.Fatalf("%v:\n%s", err, said)
	}
	says(said, `called "my laptop"`, "has it already", "Claude: sent")
	inPlace()
	if calls := strings.Split(strings.TrimSpace(c.read("job")), "\n"); len(calls) != 2 || calls[1] != program || !c.runs() {
		t.Error("jobs:", calls)
	}
	if said, _ := c.does(program, "check"); !strings.Contains(said, "running, and the panel answers since") {
		t.Errorf("check does not see it:\n%s", said)
	}
	// From the installed program, as it is
	if said, err = c.does(program, "setup"); err != nil || strings.Contains(said, "Not set up") {
		t.Errorf("%v:\n%s", err, said)
	}

	said, err = c.does(program, "remove")
	if err != nil {
		t.Errorf("%v:\n%s", err, said)
	}
	says(said, "does not run any more", "you can delete it")
	if b, _ := os.ReadFile(settings); string(b) != usualSettings {
		t.Errorf("the settings are not as before: %s", b)
	}
	if exists(c.bin, "job") || c.runs() {
		t.Error("it is still running")
	}
	if said, _ := c.does(program, "check"); !strings.Contains(said, "nothing runs") {
		t.Errorf("check still sees it:\n%s", said)
	}
	if said, err = c.does(program, "remove"); err == nil || strings.Contains(said, "does not run") { // the stand-in for the job complains
		t.Error("removed twice:", said)
	}

	// On a computer where nothing can run in the background, the status line is still worth something
	os.WriteFile(filepath.Join(c.bin, "no job"), nil, 0o600)
	said, err = c.pasted("setup", c.panel.URL, "secret-key")
	if err != nil || c.runs() {
		t.Errorf("%v:\n%s", err, said)
	}
	says(said, "Nothing can run in the background, because", "Sent: Claude", "Sent: OpenAI", "Done.")
}

func TestLikeTerminal(t *testing.T) {
	a := app{home: t.TempDir()}
	present, terminal := t.TempDir(), t.TempDir()
	t.Setenv("PATH", present)
	t.Setenv("HTTPS_PROXY", "")
	if err := a.save(terminalFile, map[string]string{"PATH": joinPaths(terminal, present), "HTTPS_PROXY": "http://proxy"}); err != nil {
		t.Fatal(err)
	}
	a.likeTerminal()
	want := joinPaths(terminal, present)
	if runtime.GOOS == "windows" {
		want = joinPaths(present, terminal)
	}
	if got := os.Getenv("PATH"); got != want || os.Getenv("HTTPS_PROXY") != "http://proxy" {
		t.Errorf("PATH=%s, want %s", got, want)
	}
}

func TestJoinPaths(t *testing.T) {
	t.Parallel()
	path := func(dirs ...string) string { return strings.Join(dirs, string(os.PathListSeparator)) }
	job, terminal := path("/bin", "/usr/bin", "", "/opt/a b"), path("/opt/c", "/usr/bin", "/opt/a b", "/opt/c", "/opt/d")
	want := path("/bin", "/usr/bin", "/opt/a b", "/opt/c", "/opt/d")
	if got := joinPaths(job, terminal, ""); got != want {
		t.Errorf("%q", got)
	}
	if runtime.GOOS == "windows" {
		if got := joinPaths(`C:\Windows\system32;C:\Users\x\npm`, `c:\windows\System32\;"C:\a;b";C:\Users\x\NPM`); got != `C:\Windows\system32;C:\Users\x\npm;"C:\a;b"` {
			t.Errorf("%q", got)
		}
	}
}

// The new program cannot be written. Then the one before is in its place again.
func TestPlaceInVain(t *testing.T) {
	t.Parallel()
	a := app{home: t.TempDir()}
	program := filepath.Join(a.home, exe("tokentanks-reporter"))
	os.WriteFile(program, []byte("the one before"), 0o700)
	os.Mkdir(program+".part", 0o700)
	_, err := a.place()
	if b, _ := os.ReadFile(program); err == nil || string(b) != "the one before" {
		t.Errorf("%v, and %d bytes are there", err, len(b))
	}
	os.Remove(program + ".part")
	_, err = a.place()
	if b, _ := os.ReadFile(program); err != nil || len(b) < 1000 {
		t.Errorf("then it does not work either: %v, and %d bytes are there", err, len(b))
	}
}

// Where nothing would ever send anything, the setup must not say that all is well.
func TestSetupInVain(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	os.WriteFile(filepath.Join(c.bin, "no job"), nil, 0o600)
	c.write("claude.version", "2.1.100 (Claude Code)")
	said, err := c.pasted("setup", c.panel.URL, "secret-key")
	for _, want := range []string{"is too old", "Do this setup again when it is ready", "Not set up: nothing can run in the background either, because"} {
		if err == nil || !strings.Contains(said, want) || strings.Contains(said, "Done.") {
			t.Errorf("%v, no %q in:\n%s", err, want, said)
		}
	}
	if said, _ := c.does(filepath.Join(c.home, exe("tokentanks-reporter")), "check"); !strings.Contains(said, "Status line    not set up. Paste the command") {
		t.Errorf("check says nothing about it:\n%s", said)
	}
}

// Codex reads all old sessions when it starts for the first time, and that can take minutes.
func TestSetupWithSlowPrograms(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("usage.delay", "8s")
	c.limits = []string{"TEST_FIRST_ROUND=2s"}
	if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err != nil || !strings.Contains(said, "They take longer this time") || !strings.Contains(said, "Done.") {
		t.Errorf("%v:\n%s", err, said)
	}
}

func TestSetupChangesNothingWhenThePanelSaysNo(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.denies.Store(503)
	for _, try := range []struct {
		args []string
		want string
	}{
		{[]string{}, "copy the whole command"},
		{[]string{c.panel.URL}, "copy the whole command"},
		{[]string{c.panel.URL, "old-key"}, "or the panel has a new device key. Copy the command from the panel's settings page again"},
		{[]string{c.panel.URL, "secret-key"}, "the panel takes no reports yet, probably because it has just started. Wait a minute"},
		{[]string{"http://127.0.0.1:1", "secret-key"}, "cannot reach the panel. This computer has to be in the same network"},
	} {
		said, err := c.does(filepath.Join(c.bin, exe("tokentanks-reporter")), append([]string{"setup"}, try.args...)...)
		if err == nil || !strings.Contains(said, try.want) {
			t.Errorf("%v: %v, %s", try.args, err, said)
		}
		if exists(c.home, "config.json") || exists(c.user, ".claude") || exists(c.bin, "job") {
			t.Fatalf("%v: something has changed", try.args)
		}
	}
}

func TestNewConfig(t *testing.T) {
	a := app{home: t.TempDir()}
	host, _ := os.Hostname()
	host, _, _ = strings.Cut(host, ".")
	for _, try := range []struct {
		words []string
		stdin string
		want  string
	}{
		{[]string{"http://panel", "k"}, "", host},
		{[]string{"http://panel", "k", "mini", "PC"}, "", "mini PC"},
		{[]string{"-"}, "http://panel k ws 1\nmore", "ws 1"},
		{[]string{"-"}, "http://panel k ?ws1\n", "ws1"},
		{[]string{"http://panel", "k", strings.Repeat("ก", 11)}, "", strings.Repeat("ก", 10)}, // three bytes each
	} {
		c, err := a.newConfig(try.words, strings.NewReader(try.stdin))
		if err != nil || c != (config{Panel: "http://panel", Key: "k", Computer: try.want}) {
			t.Errorf("%v: %+v, %v", try.words, c, err)
		}
	}
	if _, err := a.newConfig(nil, nil); err == nil {
		t.Error("nothing to go by")
	}
	a.saveConfig(config{Panel: "http://old", Key: "o", Computer: "Big Box"})
	for words, want := range map[string]string{"http://panel k": "Big Box", "http://panel k ?ws1": "Big Box", "http://panel k ws1": "ws1"} {
		if c, err := a.newConfig(strings.Fields(words), nil); err != nil || c != (config{Panel: "http://panel", Key: "k", Computer: want}) {
			t.Errorf("%s, and it has a name: %+v, %v", words, c, err)
		}
	}
}

func freePort(t *testing.T) string {
	t.Helper()
	l, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	return l.Addr().String()
}

func TestRelay(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	here := freePort(t)
	taken, err := net.Listen("tcp4", here) // by another program at first
	if err != nil {
		t.Fatal(err)
	}
	c.start("TEST_HERE="+here, "TEST_LOOKS=100ms")
	c.firstRound()
	taken.Close()
	there := config{Panel: "http://" + here, Key: "secret-key", Computer: "ws"}
	c.until("it listens", func() bool { return post(t.Context(), there, testReport()) == nil })
	c.next()
	if err := post(t.Context(), there, testReport()); err != nil {
		t.Error(err)
	} else if r := c.next(); r.Computer != "ws" || !r.Test {
		t.Errorf("%+v", r)
	}
	if err := (app{}).hello(there); err != nil {
		t.Error("a hello:", err)
	}
	wrong := there
	wrong.Key = "x"
	if err := post(t.Context(), wrong, testReport()); err != errStranger {
		t.Error("a wrong key:", err)
	}
	if status, _, err := tell(t.Context(), there, "/api/v1/settings", 0); err == nil { // the page is not for everybody on the workstation
		t.Error("another address:", status)
	}
	c.setPanel("http://127.0.0.1:1")
	if err := post(t.Context(), there, testReport()); err != panelIsOff {
		t.Error("without the panel:", err)
	}
	silent, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer silent.Close()
	c.setPanel("http://" + silent.Addr().String())
	if err := post(t.Context(), there, testReport()); err != panelIsOff { // told in time, before the workstation gives up itself
		t.Error("the panel does not answer:", err)
	}
}

// On a Mac, the status line hands its report to the reporter in the background, if there is one.
func TestThroughRun(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	here := freePort(t)
	c.limits = []string{"TEST_THROUGH_RUN=1", "TEST_HERE=" + here}
	c.setPanel(strings.Replace(c.panel.URL, "127.0.0.1", "localhost", 1)) // that number would mean "through SSH"
	test := func() string {
		out, _ := c.alone("test", "-home", c.home).CombinedOutput()
		return strings.TrimSpace(string(out))
	}
	if said := test(); said != "The panel received the test report." || !c.next().Test {
		t.Error("nothing runs in the background:", said)
	}
	listener, err := net.Listen("tcp4", here)
	if err != nil {
		t.Fatal(err)
	}
	var status atomic.Int32
	status.Store(204)
	go receive(listener, func(path, key string, message []byte) (int, []byte) {
		if path == "/api/v1/proof" && status.Load() != 502 {
			return proveTo(message, "secret-key")
		}
		if path == "/api/v1/proof" {
			return 502, nil
		}
		if path != "/api/v1/usage" || key != "secret-key" || !strings.Contains(string(message), `"test":true`) {
			t.Errorf("%s with %s: %s", path, key, message)
		}
		return int(status.Load()), nil
	})
	if said := test(); said != "The panel received the test report." {
		t.Error("through the one in the background:", said)
	}
	for answer, want := range map[int32]string{502: "The test failed: cannot reach the panel", 503: "The test failed: the panel takes no reports at the moment (503)"} {
		status.Store(answer)
		if said := test(); said != want {
			t.Errorf("%d: %s", answer, said)
		}
	}
	if n := len(c.reports); n != 0 {
		t.Error(n, "reports came straight to the panel")
	}
}

func TestWayBack(t *testing.T) {
	c := newComputer(t)
	copyFile(t, filepath.Join(c.bin, exe("tokentanks-reporter")), filepath.Join(c.bin, exe("ssh")))
	for _, name := range searched {
		t.Setenv(name, c.user)
	}
	t.Setenv("PATH", c.bin)
	t.Setenv("TEST_DIR", c.bin)
	a := app{home: c.home}
	path := filepath.Join(c.user, ".ssh", "config")
	for _, old := range []string{"", "Host a\n  User x\n", "Host a\r\n  User x", "# ü\nMatch host b\n"} {
		os.RemoveAll(filepath.Dir(path))
		if old != "" {
			os.Mkdir(filepath.Dir(path), 0o700)
			os.WriteFile(path, []byte(old), 0o600)
		}
		for range 2 {
			var said strings.Builder
			if err := a.addWay("me@ws1", &said); err != nil || !strings.HasPrefix(said.String(), "Done.") {
				t.Errorf("%q: %v, %s", old, err, said.String())
			}
			b, _ := os.ReadFile(path)
			if string(b) != old+wayTo("ws1") {
				t.Errorf("%q became %q", old, b)
			}
			// Somebody has written more there since. All of that must still count for the same names
			for _, more := range []string{"Host b\n  User y\n", "    User me\nHost b\n"} {
				left := string(withoutWays(append(b, more...)))
				if strings.Contains(left, "RemoteForward") || !strings.HasPrefix(left, old+"\n") || !strings.HasSuffix(left, "Host ws1\n\n"+more) {
					t.Errorf("%q and %q left %q", old, more, left)
				}
			}
		}
		if err := a.addWay("ws2", new(strings.Builder)); err != nil {
			t.Error(err)
		}
		if hosts, err := a.removeWays(); err != nil || !slices.Equal(hosts, []string{"ws1", "ws2"}) {
			t.Error(hosts, err)
		}
		if b, _ := os.ReadFile(path); string(b) != old {
			t.Errorf("%q came back as %q", old, b)
		}
	}
	// ssh reads the settings before the entry is there, but not with it
	t.Setenv("TEST_STRICT", "1")
	for _, old := range []string{"", "Host a\n"} {
		os.RemoveAll(path)
		if old != "" {
			os.WriteFile(path, []byte(old), 0o600)
		}
		if err := a.addWay("ws1", new(strings.Builder)); err == nil || !strings.Contains(err.Error(), "Add this to ~/.ssh/config yourself") {
			t.Error(err)
		}
		if b, err := os.ReadFile(path); string(b) != old || exists(filepath.Dir(path), "config") != (old != "") {
			t.Errorf("%q is now %q, %v", old, b, err)
		}
	}
	os.WriteFile(path, []byte("Nonsense yes\n"), 0o600)
	if err := a.addWay("ws1", new(strings.Builder)); err == nil || !strings.Contains(err.Error(), "nonsense") {
		t.Error(err)
	}
	if b, _ := os.ReadFile(path); string(b) != "Nonsense yes\n" {
		t.Errorf("changed a file that ssh does not understand: %q", b)
	}
	for _, bad := range []string{"", "-oProxyCommand=x", "a b", "*", "a'b", "a;b"} {
		if goodName.MatchString(bad) {
			t.Errorf("%q counts as a name", bad)
		}
	}
}

// ssh accepts a connection on the workstation even when nobody listens at the other end. Then it writes a line into the
// user's terminal, so there must be no second try.
func TestNobodyAtTheOtherEnd(t *testing.T) {
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	usual := wayThere
	wayThere = listener.Addr().String()
	t.Cleanup(func() { wayThere = usual })
	go func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			conn.Close()
		}
	}()
	c := config{Panel: "http://" + wayThere, Key: "k", Computer: "ws"}
	if err := post(t.Context(), c, testReport()); err != errNoWay {
		t.Errorf("connected, but nobody is there: %v", err)
	}
	listener.Close()
	if err := post(t.Context(), c, testReport()); err != cannotReach {
		t.Errorf("no connection through SSH at all: %v", err)
	}
}

// withOther sets up this computer, from which ssh leads to another one. The panel has the program for that one.
func (c *computer) withOther() (panels *atomic.Value) {
	t := c.t
	t.Helper()
	if runtime.GOOS != "linux" || runtime.GOARCH != "amd64" {
		t.Skip("the other end is Linux")
	}
	copyFile(t, filepath.Join(c.bin, "tokentanks-reporter"), filepath.Join(c.bin, "ssh"))
	program, _ := os.ReadFile(filepath.Join(c.bin, "tokentanks-reporter"))
	panels = new(atomic.Value) // the version that the panel has
	panels.Store(version)
	programs := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/linux-amd64" {
			w.Write(program)
			return
		}
		json.NewEncoder(w).Encode(map[string]any{"version": panels.Load(), "systems": []any{map[string]any{"system": "linux-amd64", "at": 4096, "sha256": fmt.Sprintf("%x", sha256.Sum256(program))}}})
	}))
	t.Cleanup(programs.Close)
	_, port, _ := net.SplitHostPort(programs.Listener.Addr().String())
	c.limits = []string{"TEST_HERE=" + freePort(t), "TEST_THERE=" + freePort(t), "TEST_PROGRAMS=" + port}
	if said, err := c.pasted("setup", c.panel.URL, "secret-key", "laptop"); err != nil {
		t.Fatalf("%v:\n%s", err, said)
	}
	c.next()
	c.firstRound()
	// Only a terminal on the workstation knows where Claude Code is, and which settings it reads
	os.MkdirAll(filepath.Join(c.bin, "workstation", "work"), 0o700)
	c.write("workstation/.profile", "export PATH=$PATH:"+c.bin+" CLAUDE_CONFIG_DIR=$HOME/work\n")
	c.answers(filepath.Join(c.bin, "workstation", "work"), "owner@example.com", "org-a", claudeReset)
	return panels
}

func TestWorkstation(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	panels := c.withOther()
	for _, name := range []string{"Big Box", ""} { // it keeps the name that it was given
		said, err := c.does(filepath.Join(c.home, "tokentanks-reporter"), append([]string{"workstation", "ws1"}, strings.Fields(name)...)...)
		if err != nil || !strings.Contains(said, `called "Big Box"`) || !strings.Contains(said, "Done. To undo all this, type on Big Box: ~/.tokentanks/tokentanks-reporter remove") ||
			!strings.Contains(said, "Done. The way back is in ~/.ssh/config") {
			t.Fatalf("%v:\n%s", err, said)
		}
		if r := c.next(); r.Computer != "laptop" || !r.Test { // is the way open?
			t.Errorf("%+v", r)
		}
		for i := range 3 {
			if r := c.next(); r.Computer != "Big Box" || r.Test != (i == 0) {
				t.Errorf("%+v", r)
			}
		}
	}
	there := filepath.Join(c.bin, "workstation", ".tokentanks")
	t.Cleanup(func() { app{home: there}.stopRunning() })
	if now, err := (app{home: there}).config(); err != nil || !strings.HasPrefix(now.Panel, "http://127.0.0.1:") {
		t.Errorf("%+v, %v", now, err)
	}
	if exists(c.bin, "workstation/.claude/settings.json") || !exists(c.bin, "workstation/work/settings.json") {
		t.Error("the status line is not where that Claude Code looks for it")
	}
	if calls := c.read("ssh.calls"); strings.Contains(calls, "secret-key") {
		t.Error("everybody on the workstation could see the key:", calls)
	}
	time.Sleep(300 * time.Millisecond)
	if !c.runs() {
		t.Error("the one here has ended")
	}
	if said, err := c.does(filepath.Join(c.home, "tokentanks-reporter"), "workstation", "me@ws1", "-p", "2222"); err == nil || !strings.Contains(said, "options of ssh do not work here") {
		t.Errorf("%v:\n%s", err, said)
	}
	panels.Store("2")
	if said, err := c.does(filepath.Join(c.home, "tokentanks-reporter"), "workstation", "ws1"); err == nil || !strings.Contains(said, "First update this computer") {
		t.Errorf("%v:\n%s", err, said)
	}
	panels.Store(version)
	c.limits = append(c.limits, "TEST_NO_FORWARD=1")
	if said, err := c.does(filepath.Join(c.home, "tokentanks-reporter"), "workstation", "ws1"); err == nil || !strings.Contains(said, "the SSH server of Big Box does not allow it") {
		t.Errorf("%v:\n%s", err, said)
	}
	if said, err := c.does(filepath.Join(c.home, "tokentanks-reporter"), "remove"); err != nil || !strings.Contains(said, "On ws1, the reporter is still there.") {
		t.Errorf("%v:\n%s", err, said)
	}
}

// A server is set up as another kind of computer. Whatever fails meanwhile, in the end the panel's key opens nothing there.
func TestServerNoMore(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	folder, keys := filepath.Join(c.user, ".tokentanks"), filepath.Join(c.user, ".ssh", "authorized_keys")
	program := filepath.Join(folder, exe("tokentanks-reporter"))
	const theirs = "ssh-ed25519 AAAAC3 me@laptop\n"
	const hint = `If the panel's settings page still has this computer as its server, press "Do not use it any more" there.`
	const stays = "Your programs still run here when you are not signed in: ask an administrator."
	os.MkdirAll(folder, 0o700)
	os.MkdirAll(filepath.Dir(keys), 0o700)
	os.WriteFile(keys, withKey([]byte(theirs), someKey), 0o600)
	a := app{home: folder}
	a.saveConfig(config{Panel: overSSH, Key: someKey, Computer: "Big Box"})
	a.save(stayFile, true)
	os.WriteFile(filepath.Join(c.bin, "stays on"), nil, 0o600)
	os.WriteFile(filepath.Join(c.bin, "job fails"), nil, 0o600)
	if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err == nil || !strings.Contains(said, "Not set up: ") || !strings.Contains(said, hint) {
		t.Errorf("%v:\n%s", err, said)
	}
	os.Remove(filepath.Join(c.bin, "job fails"))

	// Its programs go on without a sign-in, and only an administrator can end that. The computer can report all the same
	a.save(stayFile, true)
	os.WriteFile(filepath.Join(c.bin, "stays on"), nil, 0o600)
	os.WriteFile(filepath.Join(c.bin, "must stay on"), nil, 0o600)
	for range 2 {
		if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err != nil || !strings.Contains(said, stays) || !exists(a.stateDir(), stayFile) {
			t.Errorf("%v:\n%s", err, said)
		}
	}
	if said, err := c.does(program, "remove"); err != nil || !strings.Contains(said, stays) {
		t.Errorf("%v:\n%s", err, said)
	}
	os.Remove(filepath.Join(c.bin, "must stay on"))
	for range 2 {
		if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err != nil || strings.Contains(said, hint) {
			t.Errorf("%v:\n%s", err, said)
		}
		if b, _ := os.ReadFile(keys); string(b) != theirs || exists(c.bin, "stays on") || exists(a.stateDir(), stayFile) {
			t.Errorf("something is left: %q", b)
		}
	}

	// A file that cannot be read is no matter on a computer that never was a server
	os.Remove(keys)
	os.MkdirAll(filepath.Join(keys, "x"), 0o700)
	if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err != nil {
		t.Errorf("%v:\n%s", err, said)
	}
	if said, err := c.does(program, "remove"); err != nil || !strings.Contains(said, "The reporter does not run any more.") {
		t.Errorf("%v:\n%s", err, said)
	}
	os.Remove(filepath.Join(folder, "config.json"))
	if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err != nil {
		t.Errorf("%v:\n%s", err, said)
	}
	a.saveConfig(config{Panel: overSSH, Key: someKey, Computer: "Big Box"})
	if said, err := c.pasted("setup", c.panel.URL, "secret-key"); err == nil || !strings.Contains(said, "Not set up: ") {
		t.Errorf("%v:\n%s", err, said)
	}
	for _, settings := range []string{"{", `{"panel":"ssh","key":"k","computer":"Big Box"}`} {
		os.WriteFile(filepath.Join(folder, "config.json"), []byte(settings), 0o600)
		if said, err := c.does(program, "remove"); err == nil || !strings.Contains(said, "The panel's way to this computer: ") {
			t.Errorf("%s: %v:\n%s", settings, err, said)
		}
	}
}

func TestServer(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	var heard atomic.Pointer[whereabouts] // what the panel knows about its server
	var problem, status atomic.Value
	var asks, waits, inside atomic.Bool
	problem.Store("")
	asks.Store(true)  // the first time
	status.Store(404) // an old panel
	calling := make(chan struct{}, 10)
	c.server = func(w http.ResponseWriter, r *http.Request) {
		var there whereabouts
		if json.NewDecoder(r.Body).Decode(&there) != nil || there.V != 1 {
			status.Store(400)
		}
		w.WriteHeader(status.Load().(int))
		if there.Host != "" {
			heard.Store(&there)
			calling <- struct{}{}
		}
		if status.Load() == 200 {
			fmt.Fprintf(w, `{"key":%q,"asks":%t,"inside":%t,"problem":%q}`, someKey, asks.Load() && there.Host != "" || waits.Load(), inside.Load(), problem.Load())
		}
	}
	c.withOther()
	other := filepath.Join(c.bin, "workstation")
	there := filepath.Join(other, ".tokentanks")
	t.Cleanup(func() { app{home: there}.stopRunning() })
	usual := c.limits
	c.limits = append(usual, "TEST_HOSTNAME=ws1.example.net", "TEST_FIRST_CALL=20s")
	program := filepath.Join(c.home, "tokentanks-reporter")
	if said, err := c.does(program, "server", "ws1"); err == nil || !strings.Contains(said, "First update it, on its settings page") {
		t.Errorf("%v:\n%s", err, said)
	}
	status.Store(409)
	if said, err := c.does(program, "server", "ws1"); err == nil || !strings.Contains(said, "is trying a new version. Give this command again in a few minutes.") {
		t.Errorf("%v:\n%s", err, said)
	}
	if exists(other, ".tokentanks") {
		t.Fatal("something has changed on the server")
	}
	status.Store(200)

	hostKey := strings.Replace(someKey, "Ab+/9Ab", "HostKey", 1)
	os.Mkdir(filepath.Join(other, "bin"), 0o700)
	os.WriteFile(filepath.Join(other, "bin", "ssh-keyscan"), []byte("#!/bin/sh\n[ \"$*\" = '-T 5 -t ed25519 -p 2022 10.1.2.3' ] && echo '[10.1.2.3]:2022 ssh-ed25519 "+hostKey+"'\n"), 0o700)
	os.Mkdir(filepath.Join(other, ".ssh"), 0o700)
	keys := filepath.Join(other, ".ssh", "authorized_keys")
	const theirs = "ssh-ed25519 AAAAC3 me@laptop" // without a line break
	os.WriteFile(keys, []byte(theirs), 0o600)
	call := func() { // as the SSH server there would do it
		<-calling
		b, _ := os.ReadFile(keys)
		line, _ := strings.CutPrefix(string(b), theirs+"\n")
		command, _ := strings.CutPrefix(line, `restrict,command="`)
		command, rest, _ := strings.Cut(command, `" `)
		if rest != "ssh-ed25519 "+someKey+" TokenTanks panel\n" {
			t.Errorf("the keys there: %q", b)
		}
		cmd := exec.Command("/bin/sh", "-c", command)
		cmd.Env = append(os.Environ(), "HOME="+other, "TEST_THERE=x")
		c.speaks(cmd)
	}
	for i, name := range []string{"Big Box", ""} { // it keeps the name that it was given
		go call()
		said, err := c.does(program, append([]string{"server", "ws1"}, strings.Fields(name)...)...)
		if err != nil {
			t.Fatalf("%v:\n%s", err, said)
		}
		for _, want := range []string{`On the panel, this computer is called "Big Box".`, "The panel's key is in ~/.ssh/authorized_keys. It can start only the reporter.",
			"The panel is connected.", "Claude: sent", "OpenAI: sent", "Done. To undo all this, type on Big Box: ~/.tokentanks/tokentanks-reporter remove"} {
			if !strings.Contains(said, want) {
				t.Errorf("no %q in:\n%s", want, said)
			}
		}
		if finger := strings.Contains(said, "Now touch \"Yes, use it\" on the panel. It asks whether it may call ws1.example.net."); finger != (i == 0) {
			t.Errorf("it says:\n%s", said)
		}
		if hint := strings.Contains(said, "The panel reached ws1 inside this network."); hint != (i == 1) {
			t.Errorf("it says:\n%s", said)
		}
		asks.Store(false)
		inside.Store(true)
		if stays := strings.Contains(said, "The reporter also runs when you are not signed in."); stays != (i == 0) || strings.Contains(said, factsMark) || strings.Contains(said, someKey) {
			t.Errorf("it says:\n%s", said)
		}
		want := whereabouts{V: 1, Host: "ws1.example.net", Port: 2222, User: "me", Key: hostKey, Local: "10.1.2.3", LocalPort: 2022}
		if is := heard.Load(); is == nil || *is != want {
			t.Errorf("the panel heard %+v", is)
		}
		for range 2 {
			if r := c.next(); r.Computer != "Big Box" || r.Test {
				t.Errorf("%+v", r)
			}
		}
	}
	if b, _ := os.ReadFile(filepath.Join(there, "config.json")); strings.Contains(string(b), "secret-key") || !strings.Contains(string(b), `"panel": "ssh"`) {
		t.Errorf("the settings there: %s", b)
	}
	if calls := c.read("ssh.calls"); strings.Contains(calls, "secret-key") || strings.Contains(calls, "-R") {
		t.Error("ssh was called with:", calls)
	}

	// The panel does not come, and knows why
	c.limits = append(usual, "TEST_HOSTNAME=ws1.example.net", "TEST_FIRST_CALL=1s")
	problem.Store("The server turns the panel's key down.")
	if said, err := c.does(program, "server", "ws1"); err == nil || !strings.Contains(said, "The panel has not called. This computer is ready for it.") ||
		!strings.Contains(said, "Not set up: the setup on ws1 did not succeed. The panel says: The server turns the panel's key down.\n") {
		t.Errorf("%v:\n%s", err, said)
	}
	waits.Store(true)
	if said, err := c.does(program, "server", "ws1"); err == nil || strings.Count(said, "Not set up") != 1 ||
		!strings.Contains(said, "Not set up: nobody has touched \"Yes, use it\" on the panel. ws1 is ready, so give this command again when you are in front of the panel.\n") {
		t.Errorf("%v:\n%s", err, said)
	}
	c.limits = append(usual, "TEST_HOSTNAME=192.168.1.9")
	if said, err := c.does(program, "server", "ws1"); err == nil || !strings.Contains(said, "works only in this network") {
		t.Errorf("%v:\n%s", err, said)
	}

	isUndone := func() {
		if b, _ := os.ReadFile(keys); string(b) != theirs+"\n" {
			t.Errorf("the keys there: %q", b)
		}
		if exists(c.bin, "stays on") {
			t.Error("the user's programs still run without a sign-in")
		}
	}
	// It becomes a workstation, so the panel has nothing to look for there any more
	c.limits = usual
	const stillCalls = `If the panel's settings page still has %s as its server, press "Do not use it any more" there.`
	if said, err := c.does(program, "workstation", "ws1"); err != nil || !strings.Contains(said, fmt.Sprintf(stillCalls, "Big Box")) {
		t.Fatalf("%v:\n%s", err, said)
	}
	for range 4 {
		c.next()
	}
	isUndone()

	// remove undoes everything, even with damaged settings
	os.WriteFile(keys, withKey([]byte(theirs), someKey), 0o600)
	os.WriteFile(filepath.Join(c.bin, "stays on"), nil, 0o600)
	(app{home: there}).save(stayFile, true)
	os.WriteFile(filepath.Join(there, "config.json"), []byte("{"), 0o600)
	cmd := exec.Command(filepath.Join(there, "tokentanks-reporter"), "remove")
	cmd.Env = append(os.Environ(), "HOME="+other, "PATH=/usr/bin:/bin", "TEST_DIR="+c.bin)
	if out, err := cmd.CombinedOutput(); err != nil || !strings.Contains(string(out), fmt.Sprintf(stillCalls, "this computer")) {
		t.Errorf("%v:\n%s", err, out)
	}
	isUndone()
}
