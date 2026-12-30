package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// This sets up a server from a computer in the panel's network (PRD 7.8): the reporter on the server, one line for the
// panel's key there, and on the panel where the server is. What a server is stands in link.go.

// whereabouts is what the panel hears about a server. Without a host, it is only a question.
type whereabouts struct {
	V    int    `json:"v"`
	Host string `json:"host,omitempty"` // its name on the internet, or its address
	Port int    `json:"port,omitempty"`
	User string `json:"user,omitempty"`
	Key  string `json:"key,omitempty"` // its own public one, so that the panel knows it again
	// In its own network, its name can lead nowhere: many routers do not lead back in what comes from inside
	Local     string `json:"local,omitempty"`
	LocalPort int    `json:"local_port,omitempty"`
}

func (a app) setUpServer(ctx context.Context, host, name string, stdout, stderr io.Writer) error {
	c, err := a.config()
	if err != nil {
		return errors.New("first set up this computer, with its own command from the panel's settings page")
	}
	if c.throughSSH() || c.isCalled() {
		return errors.New("do this on a computer that is in the same network as the panel")
	}
	settings, err := sshKnows(host)
	if err != nil {
		return err
	}
	there, err := onTheInternet(settings)
	if err != nil {
		return err
	}
	panel, err := tellAboutServer(ctx, c, whereabouts{})
	if err != nil {
		return err
	}
	fmt.Fprintln(stdout, "Getting the reporter for Linux from the panel.")
	program, err := a.programFor(ctx, c, "linux-amd64")
	if errors.As(err, new(notReached)) {
		return fmt.Errorf("%w%s", err, otherApp)
	} else if err != nil {
		return err
	}

	fmt.Fprintf(stdout, "Connecting to %s.\n\n", host)
	cmd := exec.Command("ssh", "-T", "-o", "RemoteCommand=none", "-o", "ClearAllForwardings=yes", host,
		"sh -c '"+strings.Replace(onWorkstation, "SUM", fmt.Sprintf("%x", sha256.Sum256(program)), 1)+"'")
	cmd.Stdin = io.MultiReader(strings.NewReader(overSSH+" "+panel.Key+" "+nameFor(host, name)+"\n"), bytes.NewReader(program))
	cmd.Stderr = stderr
	says, err := cmd.StdoutPipe()
	if err == nil {
		err = cmd.Start()
	}
	if err != nil {
		return errors.New("ssh does not start")
	}
	asked := false
	for lines := bufio.NewScanner(says); lines.Scan(); {
		var facts whereabouts
		if !strings.HasPrefix(lines.Text(), factsMark) || json.Unmarshal(lines.Bytes()[len(factsMark):], &facts) != nil {
			fmt.Fprintln(stdout, lines.Text())
			continue
		}
		facts.Host, facts.Port, facts.User = there.Host, there.Port, there.User
		if panel, err := tellAboutServer(ctx, c, facts); err != nil {
			fmt.Fprintf(stderr, "The panel does not hear about %s: %s.\n", host, err)
		} else if panel.Asks {
			asked = true
			fmt.Fprintf(stdout, "\nNow touch \"Yes, use it\" on the panel. It asks whether it may call %s.\n\n", there.Host)
		}
	}
	if cmd.Wait() == nil {
		if panel, err := tellAboutServer(ctx, c, whereabouts{}); err == nil && panel.Inside {
			fmt.Fprintf(stdout, "\nThe panel reached %s inside this network. That does not show whether it also gets there from elsewhere. "+
				"Try that once with your phone's hotspot.\n", host)
		}
		return nil
	}
	why := ""
	if panel, err := tellAboutServer(ctx, c, whereabouts{}); err != nil {
	} else if panel.Asks && asked {
		return fmt.Errorf("nobody has touched \"Yes, use it\" on the panel. %s is ready, so give this command again when you are in front of the panel", host)
	} else if panel.Problem != "" {
		why = ". The panel says: " + strings.TrimSuffix(panel.Problem, ".")
	}
	return fmt.Errorf("the setup on %s did not succeed%s", host, why)
}

// Names that only one network knows, and the addresses that a VPN such as Tailscale gives
var (
	homeName   = regexp.MustCompile(`(?i)^[^.]+$|\.(local|lan|home|internal|intranet|localdomain|home\.arpa|fritz\.box)\.?$`)
	vpnAddress = &net.IPNet{IP: net.IPv4(100, 64, 0, 0).To4(), Mask: net.CIDRMask(10, 32)}
)

// onTheInternet reads where ssh finds the server. The panel goes there itself, so it needs a name that every network knows.
func onTheInternet(settings string) (there whereabouts, err error) {
	is := map[string]string{}
	for line := range strings.Lines(settings) {
		name, value, _ := strings.Cut(strings.TrimSpace(line), " ")
		is[name] = strings.TrimSpace(value)
	}
	for _, detour := range []string{"proxyjump", "proxycommand"} {
		if way := is[detour]; way != "" && way != "none" {
			return there, errors.New("you reach it only through another computer, and the panel cannot do that")
		}
	}
	there.Host, there.User = is["hostname"], is["user"]
	there.Port, _ = strconv.Atoi(is["port"])
	address := net.ParseIP(there.Host)
	switch {
	case there.Host == "" || there.User == "" || there.Port == 0:
		return there, errors.New("ssh does not say where it is")
	case address != nil && address.To4() == nil:
		return there, errors.New("the panel cannot use an IPv6 address")
	case address == nil && homeName.MatchString(there.Host),
		address != nil && (address.IsPrivate() || address.IsLoopback() || address.IsLinkLocalUnicast() || vpnAddress.Contains(address)):
		return there, fmt.Errorf("%q works only in this network, or in a VPN. The panel needs a name or an address that works everywhere", there.Host)
	}
	return there, nil
}

// aboutServer is what the panel says about its server.
type aboutServer struct {
	Key     string // the panel's own public one
	Asks    bool   // it waits for a finger that allows it to call the server
	Inside  bool   // it reached the server at its address in its own network, not at the one for everybody
	Problem string // why it did not reach the server the last time
}

// tellAboutServer tells the panel where the server is, or only asks.
func tellAboutServer(ctx context.Context, c config, there whereabouts) (is aboutServer, err error) {
	there.V = 1
	status, answer, err := tell(ctx, c, "/api/v1/server", there)
	switch {
	case status == 404:
		err = errors.New("the panel does not know yet what a server is. First update it, on its settings page")
	case status == 409:
		err = errors.New("the panel is trying a new version. Give this command again in a few minutes")
	case err == nil && (status != 200 || json.Unmarshal(answer, &is) != nil || !goodKey.MatchString(is.Key)):
		err = unexpected(status)
	}
	return is, err
}

// ---- On the server

const factsMark = "TokenTanks server: " // in front of what the computer that sets this one up passes on to the panel

// The tests change these.
var (
	hostKeyFile = "/etc/ssh/ssh_host_ed25519_key.pub"
	firstCall   = 5 * time.Minute // the longest time until the panel has called. First, a finger has to allow it there
)

// beCalled lets the panel in, and tells where it finds this computer.
func (a app) beCalled(c config, stdout io.Writer) error {
	facts := whereabouts{}
	var err error
	if facts.Local, facts.LocalPort, facts.Key, err = ownSSH(); err != nil {
		return err
	}
	if err = a.letPanelIn(c.Key); err != nil {
		return err
	}
	fmt.Fprintln(stdout, "The panel's key is in ~/.ssh/authorized_keys. It can start only the reporter.")
	switch changed, err := job.stay(); {
	case err != nil:
		fmt.Fprintf(stdout, "The panel gets numbers only while you are signed in here: %v.\n", err)
	case changed:
		a.save(stayFile, true)
		fmt.Fprintln(stdout, "The reporter also runs when you are not signed in.")
	}
	b, _ := json.Marshal(facts)
	fmt.Fprintf(stdout, "%s%s\n", factsMark, b)
	return nil
}

const stayFile = "stay.json" // this program has let the user's programs run without a sign-in, so it also ends that

// ownSSH says at which address and port the SSH server of this computer has just answered, and what its public key is.
func ownSSH() (address string, port int, key string, err error) {
	if f := strings.Fields(os.Getenv("SSH_CONNECTION")); len(f) == 4 {
		port, _ = strconv.Atoi(f[3])
		scan, _ := exec.Command("ssh-keyscan", "-T", "5", "-t", "ed25519", "-p", f[3], f[2]).Output()
		key = keyIn(scan)
		if ip := net.ParseIP(f[2]); ip != nil && ip.To4() != nil && ip.IsPrivate() {
			address = f[2]
		}
	}
	if key == "" {
		b, _ := os.ReadFile(hostKeyFile)
		key = keyIn(b)
	}
	if key == "" {
		return "", 0, "", errors.New("the SSH server here has no key of the kind ssh-ed25519, and the panel knows no other")
	}
	if address == "" {
		port = 0
	}
	return address, port, key, nil
}

// keyIn finds a public key in the text of a file, or in what ssh-keyscan prints.
func keyIn(text []byte) string {
	f := strings.Fields(string(text))
	for i := range f {
		if f[i] == keyType && i+1 < len(f) && goodKey.MatchString(f[i+1]) {
			return f[i+1]
		}
	}
	return ""
}

var notCalled = errors.New("the panel has not called")

// waitForCall waits until the panel is there. If it does not come, everything here stays: it goes on trying.
func (a app) waitForCall(since time.Time, stdout io.Writer) error {
	fmt.Fprintln(stdout, "Waiting for the panel to call.")
	for end := time.Now().Add(firstCall); time.Now().Before(end); time.Sleep(200 * time.Millisecond) {
		var now contact
		if a.load(contactFile, &now) && now.At >= since.UnixMilli() && now.Error == "" {
			fmt.Fprintln(stdout, "The panel is connected.")
			return nil
		}
	}
	return notCalled
}

// noLongerCalled undoes beCalled. On any other computer, it changes nothing. here is this computer for the user. The panel
// hears nothing of all this, so only the owner can tell it. After an error, the panel's key may still open something here.
func (a app) noLongerCalled(here string, stdout io.Writer) error {
	c, damaged := a.config()
	was, err := a.keepPanelOut()
	if !c.isCalled() && (damaged == nil || damaged == errNoConfig) {
		err = nil // it never was a server, so whatever is wrong with that file is no matter
	}
	if was {
		fmt.Fprintf(stdout, "If the panel's settings page still has %s as its server, press \"Do not use it any more\" there.\n", here)
	}
	if a.load(stayFile, new(bool)) {
		if err := job.leave(); err != nil {
			fmt.Fprintf(stdout, "Your programs still run here when you are not signed in: %v.\n", err)
		} else {
			os.Remove(a.stateDir() + string(os.PathSeparator) + stayFile)
		}
	}
	return err
}
