package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"strings"
	"sync"
	"time"
)

// claudeAuth is the part of `claude auth status` that is used. The rest is ignored.
type claudeAuth struct {
	LoggedIn         bool   `json:"loggedIn"`
	Email            string `json:"email"`
	OrgID            string `json:"orgId"`
	SubscriptionType string `json:"subscriptionType"`
	PlanTier         string `json:"planTier"`
	LoginExpiresAt   string `json:"loginExpiresAt"` // since Claude Code 2.1.318
}

// readClaudeAuth asks Claude Code which account is signed in (R-4).
func readClaudeAuth(claude tool) (claudeAuth, error) {
	var a claudeAuth
	out, err := claude.ask("auth", "status")
	start := max(0, bytes.IndexByte(out, '{'))
	if json.NewDecoder(bytes.NewReader(out[start:])).Decode(&a) != nil {
		if err == nil {
			err = errors.New("`claude auth status` gave an answer this program does not understand; update Claude Code")
		}
		return a, err
	}
	return a, nil
}

// identity turns the answer into what may be sent. The organization alone is not enough, because the
// seats of a team share it, and neither is the address, because one address can have two plans. When
// one is missing there is deliberately no second choice: it would give this computer a different code
// for the same account, and the panel would show the account twice.
func (a claudeAuth) identity() (Identity, error) {
	switch {
	case !a.LoggedIn:
		return Identity{}, errors.New("Claude Code is not signed in")
	case a.OrgID == "" || shortEmail(a.Email) == "":
		return Identity{}, errors.New("Claude Code does not say which claude.ai account is signed in")
	}
	return Identity{Account: accountCode("claude", a.OrgID, a.Email), Email: a.Email, Plan: a.plan()}, nil
}

// endsEarly is how long before the time that Claude Code names a login can already have ended. Its documentation says so, and
// `claude auth status --text` names both: "Sign-in ends: between 2027-01-24 and 2027-01-27".
const endsEarly = 3 * 24 * time.Hour

// muchLonger is by how much another end has to be later, to be that of a new sign-in.
const muchLonger = 24 * time.Hour

// ends says between when and when the login ends, if Claude Code knows that.
func (a claudeAuth) ends() (from, to time.Time, known bool) {
	to, err := time.Parse(time.RFC3339, a.LoginExpiresAt)
	return to.Add(-endsEarly), to, err == nil
}

// signedInClaude says which account Claude Code names now.
func signedInClaude(claude tool) (Identity, error) {
	auth, err := readClaudeAuth(claude)
	if err != nil {
		return Identity{}, err
	}
	return auth.identity()
}

func (a claudeAuth) plan() string {
	switch tier := strings.ToLower(a.PlanTier); tier {
	case "max_20x", "ultra":
		return "Ultra" // Max 20x was renamed Ultra; Claude Code still uses the old name
	case "max_5x":
		return "Max 5x"
	}
	return titleCase(a.SubscriptionType)
}

func titleCase(s string) string {
	if s == "" {
		return ""
	}
	return strings.ToUpper(s[:1]) + s[1:]
}

// claudeLimit is one line of Claude Code's own /usage command.
type claudeLimit struct {
	Kind   string // "weekly_all" is the limit across all models
	Model  string // for a limit that counts one model only
	Window Window
}

// claudeUsage is the answer to /usage.
type claudeUsage struct {
	Limits   []claudeLimit // all that it lists
	Weekly   *Window       // the limit across all models
	FiveHour *Window       // called "session" there; most accounts have none
	Fable    *Window       // the limit that counts Fable only
	Fresh    bool          // false: these are the last numbers that Claude Code knew
	NoTime   bool          // the week is listed, but without its reset time
	Costs    bool          // a model has answered, which uses up some of the limits
}

// costly has when an answer to /usage has cost something, for each login and version of Claude Code.
var costly sync.Map

// readClaudeUsage lets Claude Code ask for the current limits of the login in use. It uses no tokens.
// A version that does not know the command would pass the text on to a model. The model named here
// does not exist, so that request can only fail. Should a later version use another one all the same, it
// is asked only four times a day.
func readClaudeUsage(claude tool) (claudeUsage, error) {
	if at, ok := costly.Load(claude); ok && time.Since(at.(time.Time)) < betweenCosts {
		return claudeUsage{}, errors.New("this version of Claude Code uses up tokens for /usage. So it is asked only every 6 hours")
	}
	out, err := claude.ask("-p", "/usage", "--model", "none", "--output-format", "stream-json", "--verbose",
		"--no-session-persistence", "--safe-mode")
	u := parseUsage(out)
	if u.Costs {
		costly.Store(claude, time.Now())
	}
	if u.Limits != nil || u.NoTime {
		return u, nil
	}
	if err == nil {
		err = errors.New("/usage gave no limits, perhaps because the server is busy")
	}
	return u, err
}

// When its server gives no answer, Claude Code shows the last numbers it knows and says so in the text.
// The part about what contributes to the usage does not count: it names the user's own folders and
// skills, which can contain any words. The dots stand for either form of an apostrophe or a hyphen.
var (
	oldNumbers   = regexp.MustCompile(`(?i)last.known usage|could(n.t| not) refresh|partial usage data|usage page is|rate.limited|temporarily limit`)
	contributing = regexp.MustCompile(`(?im)^\W*what.s contributing`)
)

func freshText(text string) bool {
	if at := contributing.FindStringIndex(text); at != nil {
		text = text[:at[0]]
	}
	return !oldNumbers.MatchString(text)
}

// parseUsage reads the answer, which has one JSON message per line.
func parseUsage(out []byte) claudeUsage {
	u := claudeUsage{Fresh: true}
	for line := range bytes.Lines(out) {
		var m struct {
			Message struct {
				Content []struct {
					Text string `json:"text"`
				} `json:"content"`
			} `json:"message"`
			Result string  `json:"result"`
			Cost   float64 `json:"total_cost_usd"`
			Report struct {
				RateLimits struct {
					Limits []struct {
						Kind     string `json:"kind"`
						Used     number `json:"percent"`
						ResetsAt string `json:"resets_at"`
						Scope    struct {
							Model struct {
								Name string `json:"display_name"`
							} `json:"model"`
						} `json:"scope"`
					} `json:"limits"`
				} `json:"rate_limits"`
			} `json:"usage_report"`
		}
		json.Unmarshal(line, &m) // other fields may change their type without harm
		text := m.Result
		for _, part := range m.Message.Content {
			text += "\n" + part.Text
		}
		u.Fresh = u.Fresh && freshText(text)
		u.Costs = u.Costs || m.Cost > 0
		for _, l := range m.Report.RateLimits.Limits {
			t, timeErr := time.Parse(time.RFC3339, l.ResetsAt)
			t = t.Round(time.Minute) // it can be half a second early, and the panel would show 21:59 for 22:00
			w := newWindow(l.Used, number{float64(t.Unix()), timeErr == nil})
			if w == nil {
				u.NoTime = u.NoTime || l.Kind == "weekly_all" && l.Used.ok && l.ResetsAt == ""
				continue
			}
			model := l.Scope.Model.Name
			u.Limits = append(u.Limits, claudeLimit{l.Kind, model, *w})
			switch {
			case l.Kind == "weekly_all":
				u.Weekly = w
			case l.Kind == "session":
				u.FiveHour = w
			case strings.Contains(strings.ToLower(model), "fable"):
				u.Fable = w
			}
		}
	}
	return u
}

// notInstalled is the name of a program that is not there. On some computers that is normal.
type notInstalled string

func (n notInstalled) Error() string {
	return string(n) + " was not found in the PATH or the usual folders"
}

// systemDirs are the usual install folders outside the user's own. The tests empty this list, so that
// they never start a real program.
var systemDirs = []string{"/opt/homebrew/bin", "/usr/local/bin"}

// tool is a command line program on this computer. All questions of a round go to the same path: while an
// update replaces the program whose version was checked, a new search could find an older copy.
type tool struct {
	name, path string
	version    string // if it has been asked for it
	login      string // of claude: the folder of the login to use, or nothing for the usual one
}

// toolDirs are the usual install folders. A scheduled job, or a command sent over SSH, starts with a much shorter
// PATH than a terminal.
func toolDirs() []string {
	home, _ := os.UserHomeDir()
	dirs := []string{
		filepath.Join(home, ".local", "bin"),
		filepath.Join(home, ".claude", "local"),
		filepath.Join(home, ".npm-global", "bin"),
		filepath.Join(home, ".bun", "bin"),
		filepath.Join(home, ".volta", "bin"),
	}
	dirs = append(dirs, systemDirs...)
	if runtime.GOOS == "windows" {
		local := os.Getenv("LOCALAPPDATA")
		dirs = append(dirs, filepath.Join(os.Getenv("APPDATA"), "npm"),
			filepath.Join(local, "Microsoft", "WinGet", "Links"), filepath.Join(local, "Programs", "OpenAI", "Codex", "bin"))
	}
	for _, nvm := range []string{".nvm", filepath.Join(".config", "nvm")} {
		node, _ := filepath.Glob(filepath.Join(home, nvm, "versions", "node", "*", "bin"))
		slices.SortFunc(node, func(a, b string) int { // the newest first
			switch {
			case older(b, a):
				return -1
			case older(a, b):
				return 1
			}
			return 0
		})
		dirs = append(dirs, node...)
	}
	return slices.DeleteFunc(dirs, func(dir string) bool { return !filepath.IsAbs(dir) }) // a setting is missing
}

// findTool looks in the PATH and then in the usual install folders.
func findTool(name string) (tool, error) {
	if p, err := exec.LookPath(name); err == nil {
		return tool{name: name, path: p}, nil
	}
	for _, dir := range toolDirs() {
		if p, err := exec.LookPath(filepath.Join(dir, name)); err == nil {
			return tool{name: name, path: p}, nil
		}
	}
	if name == "claude" { // who uses it only inside VS Code has no other copy
		if p := claudeInEditor(); p != "" {
			return tool{name: name, path: p}, nil
		}
	}
	return tool{}, notInstalled(name)
}

// claudeInEditor finds the newest copy of Claude Code inside its extension for VS Code and similar
// editors. After an update, the older copies stay there for a while.
func claudeInEditor() (path string) {
	home, _ := os.UserHomeDir()
	newest := ""
	for _, editor := range []string{
		".vscode", ".vscode-insiders", ".vscode-server", ".vscode-server-insiders",
		".cursor", ".cursor-server", ".windsurf", ".windsurf-server",
	} {
		found, _ := filepath.Glob(filepath.Join(home, editor, "extensions", "anthropic.claude-code-*"))
		for _, dir := range found {
			version := filepath.Base(dir)
			p, err := exec.LookPath(filepath.Join(dir, "resources", "native-binary", "claude"))
			if err == nil && filepath.IsAbs(p) && (path == "" || older(newest, version)) {
				path, newest = p, version
			}
		}
	}
	return path
}

// inEditor recognizes such a copy.
func (t tool) inEditor() bool { return filepath.Base(filepath.Dir(t.path)) == "native-binary" }

// command prepares a hidden child process.
func (t tool) command(args ...string) *exec.Cmd {
	cmd := exec.Command(t.path, args...)
	hideWindow(cmd)
	cmd.WaitDelay = time.Second
	// Programs installed with npm need `node`. It can be in the same folder, or in one that only a terminal knows.
	path := append([]string{filepath.Dir(t.path), os.Getenv("PATH")}, toolDirs()...)
	cmd.Env = append(os.Environ(), "PATH="+joinPaths(path...))
	if t.login != "" {
		cmd.Env = append(cmd.Env, "CLAUDE_CONFIG_DIR="+t.login)
	}
	return cmd
}

var patience = time.Minute // how long to wait for Claude Code or Codex

// failure is an error with the program's own words. They can hold private data such as paths, so only
// check shows them.
type failure struct {
	error
	words string
}

func (f failure) Unwrap() error { return f.error }

func firstLine(b []byte) string {
	first, _, _ := bytes.Cut(bytes.TrimSpace(b), []byte("\n"))
	return string(bytes.TrimSpace(first))
}

// stuck has the questions that a program has not answered yet. On a Mac, for example, Claude Code can wait for hours until
// somebody answers a question of macOS.
var stuck sync.Map

// ask returns what a program prints. It stops waiting after a minute but does not stop the
// program: Claude Code may be renewing the login, and breaking that off can sign the user out. As long as that one is there,
// it asks no other the same. Otherwise one more would hang around every ten minutes, with 225 MB each. Only one that says
// nothing for as long as Codex may take (indexTime) is stopped by force, or the panel would get no more numbers.
func (t tool) ask(args ...string) ([]byte, error) {
	type question struct {
		tool
		about string
	}
	this := question{t, args[0]}
	if _, waits := stuck.Load(this); waits {
		return nil, fmt.Errorf("%s still does not answer", t.name)
	}
	cmd := t.command(args...)
	type result struct {
		out []byte
		err error
	}
	done := make(chan result, 1)
	go func() {
		out, err := cmd.Output()
		done <- result{out, err}
	}()
	select {
	case r := <-done:
		if r.err != nil {
			words := r.err.Error()
			if exit := (*exec.ExitError)(nil); errors.As(r.err, &exit) {
				words = firstLine(exit.Stderr)
			}
			return r.out, failure{fmt.Errorf("`%s %s` failed", t.name, args[0]), words}
		}
		return r.out, nil
	case <-time.After(patience):
		stuck.Store(this, true)
		go func() {
			select {
			case <-done:
			case <-awake(indexTime):
				killTree(cmd)
			}
			stuck.Delete(this)
		}()
		return nil, fmt.Errorf("%s did not answer within %d seconds", t.name, int(patience.Seconds()))
	}
}
