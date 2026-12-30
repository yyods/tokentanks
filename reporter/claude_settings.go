package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

// Claude Code runs the status line in a shell. This text works in all of them, also when the user's folder has a space in
// its name: PowerShell runs no program in quotes, and Git Bash loses backslashes.
const ourLine = "~/.tokentanks/tokentanks-reporter statusline"

// Another status line keeps its place, between these two (R-9). This program copies the input for it, and if it is gone one
// day, cat does. The line breaks matter: the other command may end with a comment or a ";".
const before, after = "{ " + ourLine + " -pass || cat; } | {\n", "\n}"

// claudeSettings is the file with the user's settings for all projects.
func claudeSettings() (string, error) {
	dir := os.Getenv("CLAUDE_CONFIG_DIR")
	if dir == "" {
		home, err := os.UserHomeDir()
		if err != nil {
			return "", err
		}
		dir = filepath.Join(home, ".claude")
	}
	if !filepath.IsAbs(dir) { // Claude Code does not expand ~ in it either
		return "", errors.New("CLAUDE_CONFIG_DIR is not a full path")
	}
	return filepath.Join(dir, "settings.json"), nil
}

// addStatusLine puts this program into the text of that file. Every other byte stays as it is: with one mistake in there,
// Claude Code ignores all of it, also the user's hooks and permissions.
func addStatusLine(text []byte, shell string) ([]byte, error) {
	body := bytes.TrimPrefix(text, []byte("\ufeff")) // some editors put this mark in front
	mark := text[:len(text)-len(body)]
	if len(bytes.TrimSpace(body)) == 0 {
		body = []byte("{\n}\n")
	}
	_, start, end, err := entry(body, "statusLine")
	if err != nil {
		return nil, err
	}
	if start == end {
		line := "\n  \"statusLine\": {\"type\": \"command\", \"command\": \"" + ourLine + "\"}"
		if bytes.TrimSpace(body[start:])[0] != '}' {
			line += ","
		}
		return bytes.Join([][]byte{mark, body[:start], []byte(line), body[start:]}, nil), nil
	}
	old, isCommand := commandOf(body[start:end])
	if strings.Contains(old, "tokentanks-reporter") {
		return text, nil // it is there already
	}
	if !isCommand || !fits(shell, old) || !fits(shell, before+old+after) {
		return nil, errors.New("another status line is there, and it cannot be shared")
	}
	return replaceCommand(mark, body, start, end, before+old+after), nil
}

func hasStatusLine() bool {
	path, err := claudeSettings()
	if err != nil {
		return false
	}
	text, _ := os.ReadFile(path)
	after, err := addStatusLine(text, "")
	return err == nil && bytes.Equal(text, after)
}

// removeStatusLine takes this program out again.
func removeStatusLine(text []byte) ([]byte, error) {
	body := bytes.TrimPrefix(text, []byte("\ufeff"))
	mark := text[:len(text)-len(body)]
	if len(bytes.TrimSpace(body)) == 0 {
		return text, nil
	}
	name, start, end, err := entry(body, "statusLine")
	if err != nil {
		return nil, err
	}
	command, _ := commandOf(body[start:end])
	if !strings.Contains(command, "tokentanks-reporter") {
		return text, nil
	}
	if old, ok := strings.CutPrefix(command, before); ok && strings.HasSuffix(old, after) {
		return replaceCommand(mark, body, start, end, strings.TrimSuffix(old, after)), nil
	}
	if command != ourLine {
		return nil, errors.New("somebody has changed the status line since")
	}
	// Without the entry, one comma is too many: the one after it, or for the last entry the one before it
	front, rest := bytes.TrimRight(body[:name], " \t\r\n"), body[end:]
	if next := bytes.TrimLeft(rest, " \t\r\n"); next[0] == ',' {
		rest = next[1:]
	} else {
		front = bytes.TrimSuffix(front, []byte(","))
	}
	return bytes.Join([][]byte{mark, front, rest}, nil), nil
}

// entry finds a name and its value in the text of a JSON object. Without that name, all three places are the one after "{".
func entry(text []byte, name string) (at, start, end int, err error) {
	d := json.NewDecoder(bytes.NewReader(text))
	if first, _ := d.Token(); first != json.Delim('{') || !json.Valid(text) {
		return 0, 0, 0, errors.New("the file is not valid JSON, so Claude Code ignores all of it")
	}
	at = int(d.InputOffset())
	start, end = at, at
	for d.More() {
		found, _ := d.Token()
		after := int(d.InputOffset())
		var value json.RawMessage
		d.Decode(&value)
		if found == name { // of two with the same name, the last one counts
			at = bytes.LastIndexByte(text[:after-1], '"')
			end = int(d.InputOffset())
			start = end - len(value)
		}
	}
	return at, start, end, nil
}

func commandOf(statusLine []byte) (command string, ok bool) {
	var line map[string]any // with a struct, Go would also take "Command", which Claude Code does not
	json.Unmarshal(statusLine, &line)
	command, _ = line["command"].(string)
	return command, line["type"] == "command" && strings.TrimSpace(command) != ""
}

// replaceCommand changes only the command of the status line between start and end.
func replaceCommand(mark, body []byte, start, end int, command string) []byte {
	var text bytes.Buffer
	e := json.NewEncoder(&text)
	e.SetEscapeHTML(false) // or && in the user's command becomes hard to read
	e.Encode(command)
	_, from, to, _ := entry(body[start:end], "command")
	return bytes.Join([][]byte{mark, body[:start+from], bytes.TrimSpace(text.Bytes()), body[start+to:]}, nil)
}

// fits lets the shell read a command without running it.
func fits(shell, command string) bool {
	if shell == "" {
		return false
	}
	cmd := exec.Command(shell, "-n", "-c", command)
	hideWindow(cmd)
	return cmd.Run() == nil
}

// claudeShell is the shell in which Claude Code runs a status line. Empty: that is PowerShell, which Claude Code takes on a
// Windows computer without Git Bash. There two status lines cannot share the input.
var claudeShell = func() string {
	if runtime.GOOS != "windows" {
		return "sh"
	}
	paths := []string{`C:\Program Files\Git\bin\bash.exe`, `C:\Program Files (x86)\Git\bin\bash.exe`}
	if own := os.Getenv("CLAUDE_CODE_GIT_BASH_PATH"); filepath.Base(own) == "bash.exe" || filepath.Base(own) == "sh.exe" {
		paths = append([]string{own}, paths...)
	}
	if git, err := exec.LookPath("git"); err == nil { // Git\cmd\git.exe
		paths = append(paths, filepath.Join(filepath.Dir(git), `..\bin\bash.exe`))
	}
	for _, path := range paths {
		if info, err := os.Stat(path); err == nil && !info.IsDir() {
			return path
		}
	}
	return ""
}

// change edits a file of another program in one step. A link stays a link, the file keeps its rights, and a copy of the old
// text stays in the folder backup.
func (a app) change(path string, edit func([]byte) ([]byte, error)) (changed bool, err error) {
	if target, err := filepath.EvalSymlinks(path); err == nil {
		path = target
	}
	mode := os.FileMode(0o600)
	old, err := os.ReadFile(path)
	if isNew := errors.Is(err, os.ErrNotExist); isNew {
		err = nil
	} else if info, statErr := os.Stat(path); statErr == nil {
		mode = info.Mode().Perm()
	}
	if err != nil {
		return false, err
	}
	text, err := edit(old)
	if err != nil || bytes.Equal(text, old) {
		return false, err
	}
	if err = os.MkdirAll(filepath.Dir(path), 0o700); err == nil && len(old) > 0 {
		err = a.backup(filepath.Base(path), old)
	}
	if err != nil {
		return false, err
	}
	f, err := os.CreateTemp(filepath.Dir(path), "tokentanks-*.tmp")
	if err != nil {
		return false, err
	}
	defer os.Remove(f.Name()) // finds nothing when all went well
	_, err = f.Write(text)
	f.Chmod(mode)
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	// The other program may have saved something in the meantime, and that must not get lost
	if now, _ := os.ReadFile(path); err == nil && !bytes.Equal(now, old) {
		err = errors.New("another program has just changed the file, so try again")
	}
	// Windows does not replace a file while another program has it open, so try for a moment
	for i := 0; err == nil; i++ {
		if err = os.Rename(f.Name(), path); err == nil || i == 20 {
			break
		}
		time.Sleep(5 * time.Millisecond)
		err = nil
	}
	return err == nil, err
}

func (a app) backup(name string, text []byte) error {
	dir := filepath.Join(a.home, "backup")
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(dir, name+time.Now().Format(".2006-01-02_150405.000")), text, 0o600)
}
