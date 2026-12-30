package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/user"
	"path/filepath"
	"time"
)

// systemd starts the reporter with the user's first sign-in, also over SSH, and again whenever it has ended. It ends it soon
// after the last sign-out. When only the reporter has to end, Claude Code and Codex go on (KillMode).
const unit = `[Unit]
Description=Tells the TokenTanks panel how much is left on the AI accounts

[Service]
ExecStart=%h/.tokentanks/tokentanks-reporter run
WorkingDirectory=%h/.tokentanks
Restart=always
RestartSec=10
KillMode=process

[Install]
WantedBy=default.target
`

func installJob(string) error {
	path, err := unitFile()
	if err != nil {
		return err
	}
	if noJob() {
		return errNoJob
	}
	if err = os.MkdirAll(filepath.Dir(path), 0o755); err == nil {
		err = os.WriteFile(path, []byte(unit), 0o644)
	}
	if err != nil {
		return errors.New("cannot write to " + inHome(filepath.Dir(path)))
	}
	for _, args := range [][]string{{"daemon-reload"}, {"enable", "tokentanks"}, {"restart", "tokentanks"}} {
		if err := systemctl(args...); err != nil {
			return err
		}
	}
	return nil
}

// noJob says that there is no systemd for this user. "enable" would work even then, but nothing would start it later.
func noJob() bool { return systemctl("show-environment") != nil }

func removeJob() error {
	path, err := unitFile()
	if err != nil {
		return err
	}
	if _, err := os.Stat(path); errors.Is(err, os.ErrNotExist) {
		return nil
	}
	systemctl("disable", "--now", "tokentanks")
	err = os.Remove(path)
	systemctl("daemon-reload")
	return err
}

// stayOn lets the user's systemd run from the start of the computer on, and not only while they are signed in. Usually,
// systemd lets everybody decide that for themselves.
func stayOn() (changed bool, err error) {
	me, err := user.Current()
	if err != nil {
		return false, errors.New("this computer does not say who you are")
	}
	if _, err := os.Stat(filepath.Join("/var/lib/systemd/linger", me.Username)); err == nil {
		return false, nil
	}
	if err = loginctl("enable-linger", me.Username); err != nil {
		return false, fmt.Errorf("an administrator has to allow it, with: sudo loginctl enable-linger %s", me.Username)
	}
	return true, nil
}

func stayOff() error {
	me, err := user.Current()
	if err != nil {
		return errors.New("this computer does not say who you are")
	}
	if err = loginctl("disable-linger", me.Username); err != nil {
		return fmt.Errorf("an administrator has to end it, with: sudo loginctl disable-linger %s", me.Username)
	}
	return nil
}

func loginctl(args ...string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second) // it can ask others, who do not answer
	defer cancel()
	return exec.CommandContext(ctx, "loginctl", append([]string{"--no-ask-password"}, args...)...).Run()
}

func unitFile() (string, error) {
	home, err := os.UserHomeDir() // never XDG_CONFIG_HOME: systemd does not know what a terminal has set
	return filepath.Join(home, ".config", "systemd", "user", "tokentanks.service"), err
}

func systemctl(args ...string) error {
	if out, err := userSystemd(args...).CombinedOutput(); err != nil {
		return failure{fmt.Errorf("systemd does not do it (%s)", args[0]), firstLine(out)}
	}
	return nil
}

func userSystemd(args ...string) *exec.Cmd {
	cmd := exec.Command("systemctl", append([]string{"--user"}, args...)...)
	if os.Getenv("XDG_RUNTIME_DIR") == "" { // after "su", for example
		cmd.Env = append(os.Environ(), fmt.Sprintf("XDG_RUNTIME_DIR=/run/user/%d", os.Getuid()))
	}
	return cmd
}

// For a person: when the reporter in the background does not reach the panel, when it does not even start, and in the end
const (
	blocked     = "Perhaps a firewall on this computer blocks it"
	notStarted  = "This tells why: systemctl --user status tokentanks"
	goodToKnow  = ""
	aboutLogins = "If you do not need the logins in it, you can delete it."
	otherApp    = ""
)
