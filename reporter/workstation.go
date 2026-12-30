package main

import (
	"bytes"
	"cmp"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"strings"
	"time"
)

// A workstation in another network cannot see the panel (PRD 4.4). What its reporter sends goes back through the SSH
// connection that the user has open anyway, to the reporter on the computer in front of the user, and from there to the
// panel (see relay). It does not lead straight to the panel, because then ssh would write a line into the user's terminal
// whenever the panel is off, and everybody with an account on the workstation could open the panel's settings page.
//
// The two ports differ: VS Code opens ports of the workstation on the computer in front of the user, if it can under the
// same number, and with one number for both ends that would make a circle. The tests take other ones.
var (
	wayThere = "127.0.0.1:18787" // on the workstation, where its reporter sends to
	wayHere  = "127.0.0.1:18788" // on the computer in front of the user, where run listens
)

// relay passes on what the reporters of workstations send. They have the panel's device key themselves, and let it prove that
// it is the panel. When it is out of reach, they hear that they should try again, a second before they would give up.
func (a app) relay(listener net.Listener) {
	receive(listener, func(path, key string, message []byte) (status int, answer []byte) {
		if c, err := a.config(); err == nil {
			ctx, cancel := context.WithTimeout(context.Background(), sendTimeout-time.Second)
			defer cancel()
			headers := []string{"Content-Type: application/json"}
			if key != "" { // not with a riddle
				headers = append(headers, "Authorization: Bearer "+key)
			}
			status, answer, _ = exchange(ctx, strings.TrimRight(c.Panel, "/")+path, message, 4096, headers...)
		}
		return cmp.Or(status, 502), answer
	})
}

// throughRun is for a Mac. There, the status line may reach the panel only if the user has allowed that for the app around it,
// such as VS Code. The reporter in the background needs no permission (see job_darwin.go). So the status line hands its
// report to that one, as a workstation does. The tests try this on every system.
var throughRun = runtime.GOOS == "darwin"

// postFromTerminal sends what does not come from the reporter in the background.
func postFromTerminal(ctx context.Context, c config, r Report) error {
	if throughRun && !strings.Contains(c.Panel, "//127.0.0.1:") { // that is the way through SSH, or "check -live" plays the panel
		if runs, err := postThroughRun(ctx, c, r); runs {
			return err
		}
	}
	return post(ctx, c, r)
}

func postThroughRun(ctx context.Context, c config, r Report) (runs bool, err error) {
	c.Panel = "http://" + wayHere
	switch err = post(ctx, c, r); err {
	case cannotReach:
		return false, err
	case panelIsOff:
		return true, cannotReach
	}
	return true, err
}

func (c config) throughSSH() bool { return strings.HasSuffix(c.Panel, "//"+wayThere) }

var goodName = regexp.MustCompile(`^[A-Za-z0-9_][A-Za-z0-9._@:-]*$`) // as it is typed after ssh. No patterns and no options

// overThere sets up a computer that this one reaches over SSH: a workstation or a server.
func (a app) overThere(ctx context.Context, words []string, stdout, stderr io.Writer,
	setUp func(ctx context.Context, host, name string, stdout, stderr io.Writer) error) int {
	err := errors.New("type its name as you type it after ssh")
	if len(words) > 1 && strings.HasPrefix(words[1], "-") {
		err = errors.New("options of ssh do not work here. Make an entry for it in ~/.ssh/config, and type its name")
	} else if len(words) > 0 && goodName.MatchString(words[0]) {
		err = setUp(ctx, words[0], strings.Join(words[1:], " "), stdout, stderr)
	}
	if err != nil {
		fmt.Fprintf(stderr, "Not set up: %s.\n", err)
		return 1
	}
	return 0
}

func (a app) setUpWorkstation(ctx context.Context, host, name string, stdout, stderr io.Writer) error {
	c, err := a.config()
	if err != nil {
		return errors.New("first set up this computer, with its own command from the panel's settings page")
	}
	if c.throughSSH() {
		return errors.New("this computer reaches the panel through SSH itself")
	}
	if runs, err := postThroughRun(ctx, c, testReport()); !runs {
		return errors.New("the reporter does not run in the background here. First set up this computer again")
	} else if err != nil {
		return err
	}
	switch settings, err := sshKnows(host); {
	case err != nil:
		return err
	case strings.Contains(settings, "exitonforwardfailure yes"):
		return errors.New("ExitOnForwardFailure is on for it in your SSH settings, so only one connection at a time could have the way back. " +
			"Any other one would end at once")
	case strings.Contains(settings, "clearallforwardings yes"):
		return errors.New("ClearAllForwardings is on for it in your SSH settings, so nothing could come back")
	}
	fmt.Fprintln(stdout, "Getting the reporter for Linux from the panel.")
	program, err := a.programFor(ctx, c, "linux-amd64")
	if errors.As(err, new(notReached)) {
		return fmt.Errorf("%w%s", err, otherApp)
	} else if err != nil {
		return err
	}

	fmt.Fprintf(stdout, "Connecting to %s.\n\n", host)
	cmd := exec.Command("ssh", "-T", "-o", "RemoteCommand=none", "-R", wayThere+":"+wayHere, host,
		"sh -c '"+strings.Replace(onWorkstation, "SUM", fmt.Sprintf("%x", sha256.Sum256(program)), 1)+"'")
	cmd.Stdin = io.MultiReader(strings.NewReader("http://"+wayThere+" "+c.Key+" "+nameFor(host, name)+"\n"), bytes.NewReader(program))
	cmd.Stdout, cmd.Stderr = stdout, stderr
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("the setup on %s did not succeed", host)
	}
	fmt.Fprintln(stdout)
	return a.addWay(host, stdout)
}

// nameFor proposes what the user calls it, if it has no other name yet. An address would say less than its own name.
func nameFor(host, name string) string {
	if name == "" && !strings.ContainsAny(host, ".@:") {
		return "?" + host
	}
	return name
}

// onWorkstation runs there. The settings and then the program come through the connection: everybody on the workstation can
// see how a program was called, and the device key is secret. (read and printf are part of the shell, so nobody sees them.)
const onWorkstation = `[ "$(uname -sm)" = "Linux x86_64" ] || { echo "There is a reporter only for Linux on Intel and AMD chips." >&2; exit 1; }; ` +
	`umask 077; mkdir -p ~/.tokentanks && cd ~/.tokentanks && rm -f new && read -r settings && cat > new && ` +
	`{ echo "SUM  new" | sha256sum -c >/dev/null || { echo "The reporter arrived damaged. Try again." >&2; exit 1; }; } && ` +
	`chmod 700 new && printf "%s\n" "$settings" | ./new setup -`

var programsPort = "81" // of the panel. The tests take another one

// programFor gets the reporter for another system from the panel.
func (a app) programFor(ctx context.Context, c config, system string) ([]byte, error) {
	address, err := url.Parse(c.Panel)
	if err != nil {
		return nil, errAddress
	}
	from := "http://" + net.JoinHostPort(address.Hostname(), programsPort) + "/"
	var list, program bytes.Buffer
	if err := fetch(ctx, from, &list, 4096); err != nil {
		return nil, err
	}
	var there struct {
		Version string
		Systems []struct{ System, SHA256 string }
	}
	json.Unmarshal(list.Bytes(), &there)
	for _, s := range there.Systems {
		if s.System != system {
			continue
		}
		if there.Version != version { // an older one here may not pass on what the new one there says
			return nil, fmt.Errorf("the panel has the reporter %s, and this computer has %s. First update this computer, with its own command from the panel's settings page", there.Version, version)
		}
		if err := fetch(ctx, from+system, &program, 32<<20); err != nil {
			return nil, err
		}
		if sum := sha256.Sum256(program.Bytes()); hex.EncodeToString(sum[:]) != s.SHA256 {
			return nil, errors.New("the reporter arrived damaged. Try again")
		}
		return program.Bytes(), nil
	}
	return nil, errors.New("the panel has no reporter for " + system)
}

// ---- The way back in ~/.ssh/config

// sshKnows asks ssh what it knows about a name, without a connection. One line that ssh does not understand would stop all
// its connections, also those of Git and VS Code. So this runs before and after a change.
func sshKnows(host string) (settings string, err error) {
	cmd := exec.Command("ssh", "-G", host)
	hideWindow(cmd)
	var said bytes.Buffer
	cmd.Stderr = &said
	out, err := cmd.Output()
	if errors.Is(err, exec.ErrNotFound) {
		return "", errors.New("ssh is not on this computer")
	}
	if err != nil {
		return "", errors.New("ssh does not understand its settings: " + firstLine(said.Bytes()))
	}
	return string(out), nil
}

func hasWay(settings string) bool {
	return strings.Contains(settings, strings.ReplaceAll("remoteforward "+wayThere+" "+wayHere, "127.0.0.1", "[127.0.0.1]"))
}

const wayNote = "# TokenTanks: reports from this computer come back through SSH"

func forward() string { return "    RemoteForward " + wayThere + " " + wayHere }

// wayTo is the entry for one workstation. ssh compares the name with what is typed after it, without a user in front. The
// first line break is for a last line in the file that has none.
func wayTo(host string) string {
	return "\n" + wayNote + "\nHost " + host[strings.LastIndex(host, "@")+1:] + "\n" + forward() + "\n"
}

// withoutWays takes the entries out again. Where something was written below or into one, only its RemoteForward goes. The
// Host line that is left does no harm. Without it, the lines below would count for the block above.
func withoutWays(text []byte) []byte {
	atTheEnd := regexp.MustCompile(`(\r?\n` + wayNote + `\r?\nHost \S+\r?\n` + regexp.QuoteMeta(forward()) + `\r?\n)+$`)
	return bytes.ReplaceAll(atTheEnd.ReplaceAll(text, nil), []byte(forward()), nil)
}

func sshSettings() (string, error) {
	home, err := os.UserHomeDir()
	return filepath.Join(home, ".ssh", "config"), err
}

// addWay writes the entry at the end of the file, and takes it back if ssh does not like it.
func (a app) addWay(host string, stdout io.Writer) error {
	const then = "Close all connections to %s, also those of VS Code, and connect again. From then on, its reports come through them.\n"
	settings, err := sshKnows(host)
	if err != nil {
		return err
	}
	if hasWay(settings) {
		fmt.Fprintf(stdout, "Done. The way back is in ~/.ssh/config already.\n")
		return nil
	}
	path, err := sshSettings()
	if err != nil {
		return err
	}
	old, err := os.ReadFile(path)
	isNew := errors.Is(err, os.ErrNotExist)
	if err != nil && !isNew {
		return err
	}
	if len(old) > 0 {
		if err := a.backup("ssh-config", old); err != nil {
			return errors.New("cannot write to the settings folder")
		}
	}
	entry := wayTo(host)
	err = appendTo(path, entry)
	if err == nil {
		if settings, err = sshKnows(host); err == nil && !hasWay(settings) {
			err = errors.New("ssh does not take the new entry")
		}
		if now, _ := os.ReadFile(path); err != nil && string(now) == string(old)+entry { // as if nothing had happened
			if os.Truncate(path, int64(len(old))); isNew {
				os.Remove(path) // ssh also turns down an empty file when others may write to it
			}
		}
	}
	if err != nil {
		return fmt.Errorf("%s is set up, but the way back is not: %w. Add this to ~/.ssh/config yourself:\n%s", host, err, entry)
	}
	fmt.Fprintf(stdout, "Done. The way back is in ~/.ssh/config now. "+then, host)
	return nil
}

// appendTo changes the file in place, so it keeps its owner and its rights. ssh turns down a file that others may write to.
func appendTo(path, text string) error {
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return err
	}
	f, err := os.OpenFile(path, os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	_, err = f.WriteString(text)
	return cmp.Or(err, f.Close())
}

// removeWays takes the entries for all workstations out again, and says which ones that were.
func (a app) removeWays() (hosts []string, err error) {
	path, err := sshSettings()
	if err != nil {
		return nil, err
	}
	old, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	text := withoutWays(old)
	if err != nil || bytes.Equal(text, old) {
		return nil, err
	}
	for _, found := range regexp.MustCompile(wayNote+`\r?\nHost (\S+)`).FindAllSubmatch(old, -1) {
		hosts = append(hosts, string(found[1]))
	}
	if err := a.backup("ssh-config", old); err != nil {
		return hosts, err
	}
	f, err := os.OpenFile(path, os.O_WRONLY, 0) // in place, too
	if err != nil {
		return hosts, err
	}
	if _, err = f.Write(text); err == nil {
		err = f.Truncate(int64(len(text)))
	}
	return hosts, cmp.Or(err, f.Close())
}
