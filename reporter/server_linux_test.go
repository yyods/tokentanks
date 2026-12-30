package main

import (
	"bufio"
	"cmp"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/user"
	"path/filepath"
	"slices"
	"strings"
	"syscall"
	"testing"
)

// TestRealSSH goes the whole way with the programs of OpenSSH, from the one command on the laptop up to the reports that
// the panel gets from the server. It needs an SSH server. TEST_SSHD can name one that is not installed.
func TestRealSSH(t *testing.T) {
	sshd := cmp.Or(os.Getenv("TEST_SSHD"), "/usr/sbin/sshd")
	if _, err := os.Stat(sshd); err != nil {
		t.Skip("there is no SSH server here")
	}
	t.Parallel()
	c := newComputer(t)
	keys := t.TempDir()
	newKey := func(name string) (public string) {
		path := filepath.Join(keys, name)
		if out, err := exec.Command("ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", name, "-f", path).CombinedOutput(); err != nil {
			t.Fatalf("%v: %s", err, out)
		}
		b, _ := os.ReadFile(path + ".pub")
		return keyIn(b)
	}
	hostKey, panelKey, laptopKey := newKey("host"), newKey("panel"), newKey("laptop")

	calling := make(chan whereabouts, 10)
	c.server = func(w http.ResponseWriter, r *http.Request) {
		var there whereabouts
		if json.NewDecoder(r.Body).Decode(&there) == nil && there.Host != "" {
			calling <- there
		}
		fmt.Fprintf(w, `{"key":%q}`, panelKey)
	}
	c.withOther()
	other := filepath.Join(c.bin, "workstation")
	there := filepath.Join(other, ".tokentanks")
	t.Cleanup(func() { app{home: there}.stopRunning() })

	// The server, with everything as usual, but for this user only and in a home folder of its own
	_, port, _ := net.SplitHostPort(freePort(t))
	os.Mkdir(filepath.Join(other, ".ssh"), 0o700)
	allowed := filepath.Join(other, ".ssh", "authorized_keys")
	theirs := "ssh-ed25519 " + laptopKey + " me@laptop\n"
	os.WriteFile(allowed, []byte(theirs), 0o600)
	settings := fmt.Sprintf("Port %s\nListenAddress 127.0.0.1\nHostKey %s\nPidFile none\nAuthorizedKeysFile %s\nStrictModes no\nUsePAM no\n"+
		"PasswordAuthentication no\nKbdInteractiveAuthentication no\nLogLevel VERBOSE\nSubsystem sftp internal-sftp\n"+
		"SetEnv HOME=%s PATH=/usr/bin:/bin SHELL=/bin/bash TEST_DIR=%s TEST_HELLOS=50ms TEST_TRIES=250ms TEST_FIRST_CALL=20s TEST_FIRST_ROUND=20s\n",
		port, filepath.Join(keys, "host"), allowed, other, c.bin)
	os.WriteFile(filepath.Join(keys, "sshd_config"), []byte(settings), 0o600)
	server := exec.Command(sshd, "-D", "-e", "-f", filepath.Join(keys, "sshd_config"))
	server.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGTERM}
	log, _ := os.Create(filepath.Join(keys, "log"))
	server.Stderr = log
	if err := server.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		server.Process.Kill()
		server.Wait()
		if b, _ := os.ReadFile(log.Name()); t.Failed() {
			t.Logf("the SSH server says:\n%s", b)
		}
	})

	// The laptop knows it as ws1, and ssh there says that this is ws1.example.net on the internet
	os.WriteFile(filepath.Join(keys, "known"), fmt.Appendf(nil, "[127.0.0.1]:%s ssh-ed25519 %s\n", port, hostKey), 0o600)
	os.WriteFile(filepath.Join(keys, "config"), fmt.Appendf(nil, "Host ws1\nHostName 127.0.0.1\nPort %s\nIdentityFile %s\nIdentitiesOnly yes\nUserKnownHostsFile %s\nStrictHostKeyChecking yes\n",
		port, filepath.Join(keys, "laptop"), filepath.Join(keys, "known")), 0o600)
	os.Remove(filepath.Join(c.bin, "ssh"))
	real := "/usr/bin/ssh -F " + filepath.Join(keys, "config") + ` "$@"`
	os.WriteFile(filepath.Join(c.bin, "ssh"), []byte("#!/bin/sh\n[ $1 = -G ] || exec "+real+"\n"+real+" | /bin/sed 's/^hostname .*/hostname ws1.example.net/'\n"), 0o700)
	var where whereabouts
	panel := func(more ...string) *exec.Cmd { // it knows and has only this
		os.WriteFile(filepath.Join(keys, "panel.known"), fmt.Appendf(nil, "%s ssh-ed25519 %s\n", where.Host, where.Key), 0o600)
		return exec.Command("/usr/bin/ssh", append([]string{"-F", "none", "-T", "-i", filepath.Join(keys, "panel"), "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes",
			"-o", "HostName=127.0.0.1", "-o", "HostKeyAlias=" + where.Host, "-o", "UserKnownHostsFile=" + filepath.Join(keys, "panel.known"),
			"-o", "StrictHostKeyChecking=yes", "-o", "HostKeyAlgorithms=ssh-ed25519", "-p", fmt.Sprint(where.Port), where.User + "@" + where.Host}, more...)...)
	}
	var first *caller
	connected := make(chan struct{})
	go func() {
		where = <-calling
		first = c.speaks(panel())
		close(connected)
	}()
	program := filepath.Join(c.home, "tokentanks-reporter")
	said, err := c.does(program, "server", "ws1", "Big", "Box")
	if err != nil {
		t.Fatalf("%v:\n%s", err, said)
	}
	<-connected
	me, _ := user.Current()
	if want := (whereabouts{V: 1, Host: "ws1.example.net", Port: where.Port, User: me.Username, Key: hostKey}); where != want || fmt.Sprint(where.Port) != port {
		t.Errorf("the panel heard %+v", where)
	}
	for range 2 {
		if r := c.next(); r.Computer != "Big Box" || r.Test {
			t.Errorf("%+v", r)
		}
	}
	if b, _ := os.ReadFile(allowed); string(b) != theirs+keyLine(panelKey)+"\n" {
		t.Errorf("the keys there: %q", b)
	}

	// The panel's key opens nothing else
	begins := func(cmd *exec.Cmd) string {
		in, _ := cmd.StdinPipe()
		out, _ := cmd.StdoutPipe()
		cmd.Start()
		line, _ := bufio.NewReader(out).ReadString('\n')
		in.Close()
		cmd.Wait()
		return line
	}
	with := func(option string, more ...string) *exec.Cmd {
		cmd := panel(more...)
		cmd.Args = slices.Insert(cmd.Args, 1, option)
		return cmd
	}
	forbidden := filepath.Join(other, "forbidden")
	for what, cmd := range map[string]*exec.Cmd{"a command of its own": panel("touch " + forbidden), "a terminal": with("-tt"), "files": with("-s", "sftp")} {
		if line := begins(cmd); !strings.HasPrefix(line, "TokenTanks 1 ") {
			t.Errorf("%s: %q", what, line)
		}
	}
	if exists(other, "forbidden") {
		t.Error("the panel can start any command")
	}
	if line := begins(with("-W127.0.0.1:" + port)); line != "" {
		t.Errorf("the panel's key leads to other computers: %q", line)
	}

	// Those calls have taken the place of the first one, as a new one always does. Now the panel is somewhere else, and its
	// old connection hangs. Nobody has noticed
	first.hasEnded(t, "there were others")
	second := c.speaks(panel())
	second.Process.Signal(syscall.SIGSTOP)
	defer second.Process.Signal(syscall.SIGCONT)
	third := c.speaks(panel())
	test := func() string {
		cmd := exec.Command(filepath.Join(there, "tokentanks-reporter"), "test")
		cmd.Env = append(os.Environ(), "HOME="+other, "TEST_DIR="+c.bin)
		out, _ := cmd.CombinedOutput()
		return strings.TrimSpace(string(out))
	}
	c.until("reports arrive again", func() bool { return test() == "The panel received the test report." })
	c.until("only the new connection is left on the server", func() bool {
		out, _ := exec.Command("pgrep", "-f", "-c", filepath.Join(there, "tokentanks-reporter")+" panel").Output()
		return strings.TrimSpace(string(out)) == "1"
	})

	// The end of it
	remove := exec.Command(filepath.Join(there, "tokentanks-reporter"), "remove")
	remove.Env = append(os.Environ(), "HOME="+other, "PATH=/usr/bin:/bin", "TEST_DIR="+c.bin)
	if out, err := remove.CombinedOutput(); err != nil {
		t.Errorf("%v:\n%s", err, out)
	}
	third.hasEnded(t, "the reporter has gone")
	if b, _ := os.ReadFile(allowed); string(b) != theirs {
		t.Errorf("the keys there: %q", b)
	}
	if out, err := panel().CombinedOutput(); err == nil || !strings.Contains(string(out), "Permission denied") {
		t.Errorf("the panel still gets in: %s", out)
	}
}
