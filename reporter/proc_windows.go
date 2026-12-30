package main

import (
	"context"
	"os"
	"os/exec"
	"os/user"
	"path/filepath"
	"strconv"
	"syscall"
	"time"
)

const createNoWindow = 0x08000000

// hideWindow gives a child an invisible console. Without it, a console program started from the
// background would open a window on the user's screen. The child's own children inherit it.
// This program itself needs none either when Windows starts it. That is what the manifest in manifest_windows_*.syso says
// (cmd/manifest): consoleAllocationPolicy "detached", known since Windows 11 24H2.
func hideWindow(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: createNoWindow}
}

// detach lets a child live on after this process and the terminal are gone.
func detach(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: createNoWindow | syscall.CREATE_NEW_PROCESS_GROUP}
}

// killTree stops a child and everything it started. Windows uses process numbers again, but taskkill also looks at the
// times: when a child had the number of a program that ended long ago, taskkill spared that one's children (tried 4 times).
func killTree(cmd *exec.Cmd) error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second) // it can hang on a busy computer
	defer cancel()
	kill := exec.CommandContext(ctx, system("taskkill.exe"), "/T", "/F", "/PID", strconv.Itoa(cmd.Process.Pid))
	hideWindow(kill)
	kill.Run()
	return cmd.Process.Kill()
}

// system finds a program of Windows itself, which need not be in the PATH.
func system(name string) string { return filepath.Join(os.Getenv("SystemRoot"), "System32", name) }

// onlyForMe lets nobody but this user open a folder and what will be in it. Elsewhere, 0o700 does that. Here a folder
// takes over the rights of the one above, and outside the user's own folder those let everybody in. The numbers stand
// for the system and the administrators, in any language.
func onlyForMe(dir string) error {
	me, err := user.Current()
	if err != nil {
		return err
	}
	const all = ":(OI)(CI)F"
	cmd := exec.Command(system("icacls.exe"), dir, "/inheritance:r", "/grant:r", "*"+me.Uid+all, "*S-1-5-18"+all, "*S-1-5-32-544"+all)
	hideWindow(cmd)
	return cmd.Run()
}

// openAlone opens a file that no other program can open until this one closes it or ends.
func openAlone(path string) (*os.File, error) {
	name, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return nil, err
	}
	const inUse = syscall.Errno(32) // ERROR_SHARING_VIOLATION
	h, err := syscall.CreateFile(name, syscall.GENERIC_WRITE, 0, nil, syscall.OPEN_ALWAYS, syscall.FILE_ATTRIBUTE_NORMAL, 0)
	switch err {
	case nil:
		return os.NewFile(uintptr(h), path), nil
	case inUse:
		return nil, errRunning
	}
	return nil, err
}
