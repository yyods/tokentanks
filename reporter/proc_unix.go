//go:build unix

package main

import (
	"errors"
	"os"
	"os/exec"
	"syscall"
)

// hideWindow puts a child in its own process group, so killTree can stop everything it started.
func hideWindow(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
}

// detach lets a child live on after this process and the terminal are gone.
func detach(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
}

// killTree stops a child and everything it started.
func killTree(cmd *exec.Cmd) error {
	return syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL)
}

// onlyForMe lets nobody but this user open a folder.
func onlyForMe(dir string) error { return os.Chmod(dir, 0o700) }

// openAlone opens a file that no other copy of this program can open until this one closes it or ends.
func openAlone(path string) (*os.File, error) {
	f, err := os.OpenFile(path, os.O_CREATE|os.O_WRONLY, 0o600)
	if err != nil {
		return nil, err
	}
	// Some network drives know no locks. Two rounds at once are better than none.
	if errors.Is(syscall.Flock(int(f.Fd()), syscall.LOCK_EX|syscall.LOCK_NB), syscall.EWOULDBLOCK) {
		f.Close()
		return nil, errRunning
	}
	return f, nil
}
