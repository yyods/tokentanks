package main

import (
	"bytes"
	"encoding/json"
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"runtime"
	"strings"
	"testing"
)

const usualSettings = `{
  "$schema": "https://json.schemastore.org/claude-code-settings.json",
  "env": {"statusLine": "not this one", "BIG": 12345678901234567890, "E": 1.0e3},
  "permissions": {
    "allow": ["Bash(a && b > c)", "Bash(<x>)"]
  },
  "zzz": "ก \u0e01 \/ é"
}
`

// parts reads a settings file as Claude Code does: the status line, and everything else.
func parts(t *testing.T, text []byte) (line, others map[string]any) {
	t.Helper()
	text = bytes.TrimPrefix(text, []byte("\ufeff"))
	if len(bytes.TrimSpace(text)) == 0 {
		return nil, map[string]any{}
	}
	d := json.NewDecoder(bytes.NewReader(text))
	d.UseNumber()
	if err := d.Decode(&others); err != nil {
		t.Fatalf("not valid: %v in %s", err, text)
	}
	line, _ = others["statusLine"].(map[string]any)
	delete(others, "statusLine")
	return line, others
}

func TestStatusLineComesAndGoes(t *testing.T) {
	for name, in := range map[string]string{
		"usual":        usualSettings,
		"mark":         "\ufeff" + usualSettings,
		"mark only":    "\ufeff",
		"CRLF":         strings.ReplaceAll(usualSettings, "\n", "\r\n"),
		"tabs":         strings.ReplaceAll(usualSettings, "  ", "\t"),
		"one line":     `{"model":"opus","env":{}}`,
		"empty object": `{}`,
		"spaces":       " \n { \n } \n",
		"empty":        "",
		"other case":   `{"statusline": {"type":"command","command":"x"}}`,
		"inside":       `{"a": {"statusLine": {"type":"command","command":"x"}}}`,
	} {
		out, err := addStatusLine([]byte(in), "") // this form needs no certain shell
		if err != nil {
			t.Errorf("%s: %v", name, err)
			continue
		}
		_, was := parts(t, []byte(in))
		line, others := parts(t, out)
		if !reflect.DeepEqual(line, map[string]any{"type": "command", "command": ourLine}) || !reflect.DeepEqual(was, others) {
			t.Errorf("%s became %s", name, out)
		}
		if again, err := addStatusLine(out, ""); err != nil || !bytes.Equal(again, out) {
			t.Errorf("%s: a second time changes it again: %v", name, err)
		}
		back, err := removeStatusLine(out)
		if strings.TrimSpace(strings.TrimPrefix(in, "\ufeff")) == "" {
			in += "{\n}\n"
		}
		if err != nil || string(back) != in {
			t.Errorf("%s came back as %q: %v", name, back, err)
		}
	}
	// Claude Code has written the file again since, in its own way
	for in, want := range map[string]string{
		`{"a":1,"statusLine":{"type":"command","command":"` + ourLine + `"}}`:               `{"a":1}`,
		`{"a":1, "statusLine" : {"command":"` + ourLine + `","type":"command"} , "b":2}`:    `{"a":1, "b":2}`,
		"{\n\t\"statusLine\": {\"type\": \"command\", \"command\": \"" + ourLine + "\"}\n}": "{\n}",
		`{"statusLine":{"type":"command","command":"other"}}`:                               `{"statusLine":{"type":"command","command":"other"}}`,
		`{"a":1}`: `{"a":1}`, "": "",
	} {
		if out, err := removeStatusLine([]byte(in)); err != nil || string(out) != want {
			t.Errorf("%s: %s, %v", in, out, err)
		}
	}
	if out, err := removeStatusLine([]byte(`{"statusLine":{"type":"command","command":"` + ourLine + ` | tee log"}}`)); err == nil {
		t.Errorf("a changed line was taken out: %s", out)
	}
}

func TestStatusLineIsShared(t *testing.T) {
	shell := claudeShell()
	if shell == "" {
		t.Skip("no Git Bash here")
	}
	const theirs = `input=$(cat); echo "$input" | tr a-z A-Z && echo ${#input} # my line`
	quoted, _ := json.Marshal(theirs)
	in := `{ "model": "opus", "statusLine": { "type": "command", "command": ` + string(quoted) + `, "padding": 2 }, "theme": "dark" }`
	out, err := addStatusLine([]byte(in), shell)
	if err != nil {
		t.Fatal(err)
	}
	line, others := parts(t, out)
	if line["command"] != before+theirs+after || line["padding"] != json.Number("2") || len(others) != 2 {
		t.Errorf("became %s", out)
	}
	if again, err := addStatusLine(out, shell); err != nil || !bytes.Equal(again, out) {
		t.Error("shared twice")
	}
	if back, err := removeStatusLine(out); err != nil {
		t.Error(err)
	} else if line, _ := parts(t, back); line["command"] != theirs {
		t.Errorf("came back as %s", back)
	}
	// Their line looks the same as before, with this program in front of it, and without it
	c := newComputer(t)
	os.Mkdir(filepath.Join(c.user, ".tokentanks"), 0o700)
	copyFile(t, filepath.Join(c.bin, exe("tokentanks-reporter")), filepath.Join(c.user, ".tokentanks", exe("tokentanks-reporter")))
	show := func(command string) string {
		cmd := exec.Command(shell, "-c", command)
		cmd.Env = append(c.alone().Env, "PATH="+os.Getenv("PATH"))
		cmd.Stdin = strings.NewReader("{\"x\": \"ก ·\"}\n")
		shown, err := cmd.CombinedOutput()
		if err != nil {
			t.Errorf("%v: %s", err, shown)
		}
		return string(shown)
	}
	alone, together := show(theirs), show(before+theirs+after)
	os.Remove(filepath.Join(c.user, ".tokentanks", exe("tokentanks-reporter")))
	if without := show(before + theirs + after); alone != together || !strings.HasSuffix(without, alone) {
		t.Errorf("alone %q, together %q, without this program %q", alone, together, without)
	}
}

func TestSettingsAreLeftAlone(t *testing.T) {
	const notJSON, unknown = "not valid JSON", "cannot be shared"
	for in, want := range map[string]string{
		`{"a": 1,}`: notJSON, "{// x\n\"a\": 1}": notJSON, `[]`: notJSON, `null`: notJSON, `"x"`: notJSON, `{"a": 1`: notJSON, `{} {}`: notJSON,
		"\xff\xfe{\x00}\x00":                                                 notJSON,
		`{"statusLine": "x"}`:                                                unknown,
		`{"statusLine": null}`:                                               unknown,
		`{"statusLine": {}}`:                                                 unknown,
		`{"statusLine": {"type": "text"}}`:                                   unknown,
		`{"statusLine": {"type": "command", "command": 5}}`:                  unknown,
		`{"statusLine": {"type": "command", "command": "echo \"x"}}`:         unknown,
		`{"statusLine": {"type": "command", "command": "show; } | { show"}}`: unknown,
		`{"statusLine": {"Type": "command", "Command": "show"}}`:             unknown,
	} {
		if out, err := addStatusLine([]byte(in), claudeShell()); err == nil || !strings.Contains(err.Error(), want) || out != nil {
			t.Errorf("%q: %v %q", in, err, out)
		}
	}
	if _, err := addStatusLine([]byte(`{"statusLine": {"type": "command", "command": "x"}}`), ""); err == nil {
		t.Error("shared in PowerShell")
	}
	// The same name twice: Claude Code takes the last one, and so does this
	twice := `{"statusLine": {"type": "command", "command": "a"}, "statusLine": {"type": "command", "command": "b"}}`
	if out, err := addStatusLine([]byte(twice), claudeShell()); claudeShell() != "" && (err != nil || !strings.Contains(string(out), `\nb\n}`) || !strings.Contains(string(out), `"command": "a"`)) {
		t.Errorf("%v %s", err, out)
	}
}

func TestChangeAFile(t *testing.T) {
	dir := t.TempDir()
	a := app{home: filepath.Join(dir, "home")}
	add := func(b []byte) ([]byte, error) { return addStatusLine(b, "") }
	has := func(path, text string) bool { b, _ := os.ReadFile(path); return strings.Contains(string(b), text) }
	path := filepath.Join(dir, "new", "settings.json")
	if changed, err := a.change(path, add); err != nil || !changed || !has(path, ourLine) {
		t.Errorf("a new file: %v %v", changed, err)
	}
	if changed, err := a.change(path, add); err != nil || changed {
		t.Errorf("the second time: %v %v", changed, err)
	}
	path = filepath.Join(dir, "settings.json")
	os.WriteFile(path, []byte(usualSettings), 0o644)
	if changed, err := a.change(path, add); err != nil || !changed {
		t.Errorf("%v %v", changed, err)
	}
	if info, _ := os.Stat(path); runtime.GOOS != "windows" && info.Mode().Perm() != 0o644 {
		t.Error("other rights:", info.Mode())
	}
	copies, _ := filepath.Glob(filepath.Join(a.home, "backup", "settings.json.*"))
	if len(copies) != 1 || !has(copies[0], usualSettings) {
		t.Error("copies:", copies)
	}
	broken := filepath.Join(dir, "broken.json")
	os.WriteFile(broken, []byte("{oops"), 0o644)
	if _, err := a.change(broken, add); err == nil || !has(broken, "{oops") {
		t.Error("a broken file:", err)
	}
	_, err := a.change(path, func([]byte) ([]byte, error) {
		os.WriteFile(path, []byte(`{"model": "opus"}`), 0o600) // just now, Claude Code saves something
		return []byte("{}"), nil
	})
	if err == nil || !has(path, "opus") {
		t.Error("lost what another program has saved:", err)
	}
	if left, _ := filepath.Glob(filepath.Join(dir, "*.tmp")); len(left) != 0 {
		t.Error("left behind:", left)
	}
	target, link := filepath.Join(dir, "dotfiles", "settings.json"), filepath.Join(dir, "link.json")
	os.Mkdir(filepath.Dir(target), 0o700)
	os.WriteFile(target, []byte(usualSettings), 0o644)
	if os.Symlink(target, link) != nil {
		return // Windows lets only some users make one
	}
	if _, err := a.change(link, add); err != nil || !has(target, ourLine) {
		t.Error("a link:", err)
	}
	if info, _ := os.Lstat(link); info.Mode()&os.ModeSymlink == 0 {
		t.Error("the link was replaced")
	}
}

func TestClaudeShell(t *testing.T) {
	if runtime.GOOS != "windows" || claudeShell() == "" {
		t.Skip()
	}
	usual := claudeShell()
	for own, want := range map[string]string{`C:\Program Files\Git\git-bash.exe`: usual, `C:\nowhere\bash.exe`: usual} { // the first one opens a window
		t.Setenv("CLAUDE_CODE_GIT_BASH_PATH", own)
		if got := claudeShell(); got != want {
			t.Errorf("%s: took %s", own, got)
		}
	}
}
