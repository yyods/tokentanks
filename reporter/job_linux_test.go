package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// The service itself is tried on a real computer. Here, systemctl only writes down what it is asked for.
func TestService(t *testing.T) {
	home, bin := t.TempDir(), t.TempDir()
	t.Setenv("HOME", home)
	t.Setenv("PATH", bin)
	systemctl := filepath.Join(bin, "systemctl")
	if err := installJob(""); err != errNoJob {
		t.Error("without systemd:", err)
	}
	os.WriteFile(systemctl, []byte("#!/bin/sh\necho \"$*\" >> "+bin+"/calls\n"), 0o700)
	if err := installJob(""); err != nil {
		t.Fatal(err)
	}
	file := filepath.Join(home, ".config", "systemd", "user", "tokentanks.service")
	if b, _ := os.ReadFile(file); string(b) != unit {
		t.Errorf("the service: %q", b)
	}
	for range 2 { // there is nothing to do the second time
		if err := removeJob(); err != nil {
			t.Error(err)
		}
	}
	if _, err := os.Stat(file); err == nil {
		t.Error("the service is still there")
	}
	calls, _ := os.ReadFile(filepath.Join(bin, "calls"))
	if want := "show-environment daemon-reload enable tokentanks restart tokentanks disable --now tokentanks daemon-reload"; strings.Join(strings.Fields(strings.ReplaceAll(string(calls), "--user", "")), " ") != want {
		t.Errorf("asked for %s", calls)
	}
}
