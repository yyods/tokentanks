package main

import (
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

// This only looks for programs and starts none.
func TestFindProgram(t *testing.T) {
	user := t.TempDir()
	for _, name := range searched {
		t.Setenv(name, user)
	}
	if p, err := findTool("claude"); !errors.As(err, new(notInstalled)) {
		t.Fatalf("nothing is installed, but: %q, %v", p, err)
	}
	extension := func(editor, version string) string {
		return filepath.Join(user, editor, "extensions", "anthropic.claude-code-"+version, "resources", "native-binary")
	}
	os.MkdirAll(filepath.Dir(extension(".vscode", "9.9.9-win32-x64")), 0o700) // not complete: the program is missing
	for _, step := range []struct {
		name, dir string
		found     bool
	}{
		{"only the extension has it", extension(".vscode", "2.1.99-win32-x64"), true},
		{"a newer copy, but not by the alphabet", extension(".vscode", "2.1.400-win32-x64"), true},
		{"an older copy in another editor", extension(".cursor", "2.1.358-universal"), false},
		{"a newer copy in another editor", extension(".vscode-server", "2.10.0"), true},
		{"a normal installation wins", filepath.Join(user, ".local", "bin"), true},
	} {
		before, _ := findTool("claude")
		program := filepath.Join(step.dir, exe("claude"))
		os.MkdirAll(step.dir, 0o700)
		if err := os.WriteFile(program, nil, 0o700); err != nil {
			t.Fatal(err)
		}
		want := before
		if step.found {
			want = tool{name: "claude", path: program}
		}
		if p, err := findTool("claude"); err != nil || p != want {
			t.Errorf("%s: got %q, %v, want %q", step.name, p.path, err, want.path)
		}
	}
	if p, err := findTool("codex"); err == nil {
		t.Errorf("codex: got %q", p)
	}
}

// Codex from npm is a script for node. With nvm, only a terminal has node in its PATH.
func TestCommandFindsNode(t *testing.T) {
	user := t.TempDir()
	for _, name := range searched {
		t.Setenv(name, user)
	}
	node := func(version string) string { return filepath.Join(user, ".nvm", "versions", "node", version, "bin") }
	for _, version := range []string{"v9.11.2", "v24.20.0", "v18.1.0"} {
		os.MkdirAll(node(version), 0o700)
	}
	own := filepath.Join(user, ".npm-global", "bin")
	var path string
	for _, setting := range (tool{name: "codex", path: filepath.Join(own, "codex")}).command().Environ() {
		if name, value, _ := strings.Cut(setting, "="); strings.EqualFold(name, "PATH") {
			path = value
		}
	}
	at := -1
	for _, want := range []string{own, user, node("v24.20.0"), node("v18.1.0"), node("v9.11.2")} {
		next := slices.Index(filepath.SplitList(path), want)
		if next <= at {
			t.Errorf("%s is missing or in the wrong place in %s", want, path)
		}
		at = next
	}
	t.Setenv("PATH", "")
	for _, dir := range filepath.SplitList(strings.TrimPrefix(tool{name: "codex", path: filepath.Join(own, "codex")}.command().Env[len(os.Environ())], "PATH=")) {
		if !filepath.IsAbs(dir) { // an empty one would stand for the current folder
			t.Errorf("not a complete folder: %q", dir)
		}
	}
}
