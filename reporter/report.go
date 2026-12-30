package main

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"net"
	"os"
	"strings"
	"sync"
	"time"
)

const (
	week          = 7 * 24 * time.Hour
	sameWeekSlack = 5 * time.Minute // D-4
	sendTimeout   = 5 * time.Second // R-5. Over SSH, an answer sometimes takes 2 seconds
)

// Window is one usage limit: how much is used and when it resets.
type Window struct {
	UsedPercentage float64 `json:"used_percentage"`
	ResetsAt       int64   `json:"resets_at"` // Unix seconds
}

// Report is the message to the panel (PRD 7.3). R-3 lists everything that may leave this computer, so
// a new field here needs a change to the PRD first.
type Report struct {
	V            int     `json:"v"`
	Provider     string  `json:"provider"`
	Account      string  `json:"account"`
	Email        string  `json:"email,omitempty"` // the label of its tank (PRD 6.1)
	Plan         string  `json:"plan,omitempty"`
	Computer     string  `json:"computer"`
	Weekly       Window  `json:"weekly"`
	FiveHour     *Window `json:"five_hour,omitempty"`
	BankedResets *int64  `json:"banked_resets,omitempty"`
	Live         bool    `json:"live,omitempty"`  // read from the account at this moment
	Fable        *Window `json:"fable,omitempty"` // Fable's own weekly limit
	Test         bool    `json:"test,omitempty"`  // checked and answered by the panel, but not stored
}

// Identity says which account is signed in, in the form that may be sent.
type Identity struct {
	Account string `json:"account"`
	Email   string `json:"email,omitempty"`
	Plan    string `json:"plan,omitempty"`
}

// number is a JSON number that may be missing. Null, or a value of another type, counts as missing.
// With a plain float64 it would silently become 0, and 0% used looks like a real, unused week.
type number struct {
	value float64
	ok    bool
}

func (n *number) UnmarshalJSON(b []byte) error {
	n.ok = string(b) != "null" && json.Unmarshal(b, &n.value) == nil
	return nil
}

// newWindow gives no window at all when one of the two numbers is missing or impossible (R-6).
func newWindow(used, resetsAt number) *Window {
	if !used.ok || !resetsAt.ok || used.value < 0 || resetsAt.value < 1e9 || resetsAt.value > 1e11 {
		return nil
	}
	// Claude Code can say 28.999999999999996 for 29.
	return &Window{UsedPercentage: math.Min(math.Round(used.value*100)/100, 100), ResetsAt: int64(resetsAt.value)}
}

// left is the whole percentage shown to people. It rounds the used part, as Claude Code's /usage does.
func (w Window) left() int { return 100 - int(math.Round(w.UsedPercentage)) }

func (w Window) resets() time.Time { return time.Unix(w.ResetsAt, 0) }

func sameWeek(a, b int64) bool {
	d := time.Duration(a-b) * time.Second
	return d.Abs() <= sameWeekSlack
}

// sameTimeOfWeek says whether two weeks, perhaps far apart, end at the same time of the week.
func sameTimeOfWeek(a, b int64) bool {
	const w = int64(week / time.Second)
	d := ((a-b)%w + w) % w
	return sameWeek(d, 0) || sameWeek(d, w)
}

// accountCode makes the short code for an account from what its provider says about it. The same
// account gives the same code on every computer, and nothing can be read back from it.
func accountCode(provider string, ids ...string) string {
	text := "tokentanks:" + provider
	for _, id := range ids {
		text += ":" + strings.ToLower(strings.TrimSpace(id))
	}
	sum := sha256.Sum256([]byte(text))
	return hex.EncodeToString(sum[:3])
}

// shortEmail keeps just enough of an address to tell accounts apart: wo…@example.com. A longer name also
// keeps its last letter, because one person's accounts often differ only there: ow…2@example.com. The panel
// gets the whole address, but what this program prints ends up in messages and screenshots.
func shortEmail(email string) string {
	at := strings.LastIndex(email, "@")
	if at < 1 {
		return ""
	}
	name := []rune(email[:at])
	short := string(name[:min(2, len(name)/2)]) + "…"
	if len(name) > 5 {
		short += string(name[len(name)-1:])
	}
	return short + email[at:]
}

type config struct {
	Panel    string `json:"panel"`    // http://tokentanks.local, an IP address, http://127.0.0.1:18787 over SSH, or "ssh": the panel calls
	Key      string `json:"key"`      // device key of the panel. If the panel calls: its public key for SSH
	Computer string `json:"computer"` // nickname of this computer
	socket   string // where messages for the panel go if it calls (see link.go)
}

// notReached is an error that may be gone a moment later.
type notReached string

func (e notReached) Error() string { return string(e) }

const (
	cannotReach = notReached("cannot reach the panel")
	notYet      = notReached("the panel takes no reports at the moment (503)") // it has just started, or its tests are running
	// On a workstation, from the reporter in between (see relay)
	panelIsOff = notReached("the computer from which you connect with SSH does not reach the panel")
	// On a server
	panelIsAway = notReached("the panel is not connected to this computer at the moment")
	nothingRuns = notReached("the reporter does not run in the background here")
)

var (
	errStranger  = errors.New("another device answers there, or the panel has a new device key")
	errFull      = errors.New("the panel already shows four accounts (409)")
	errOtherWeek = errors.New("the panel knows another reset time for this account and ignored the numbers (422); sign in again with /login. " +
		"If this stays although check shows the right name, press \"Clear this week\" for this account on the panel's settings page") // D-8
	// The same for a login in a folder of its own. There the name is certain, so signing in again would not help.
	errOtherWeekHere = errors.New("the panel knows another weekly reset time for this account. It takes the new numbers when that week is over")
	// On a workstation. Another try would only write one more line into the user's terminal: "connect_to 127.0.0.1 port 18788: failed"
	errNoWay = errors.New("the reporter does not run on the computer from which you connect with SSH, or it is older than this one")
)

// post sends one report.
func post(ctx context.Context, c config, r Report) error {
	r.V = 1
	r.Computer = c.Computer
	status, _, err := tell(ctx, c, "/api/v1/usage", r)
	switch status {
	case 204:
		return nil
	case 409:
		return errFull
	case 422:
		return errOtherWeek
	}
	if err == nil {
		err = unexpected(status)
	}
	return err
}

// tell sends one message to the panel, after that has proved to be the panel. An error is worded for a person and never
// contains the device key.
func tell(ctx context.Context, c config, path string, message any) (status int, answer []byte, err error) {
	if !c.isCalled() && !proved.holds(c) { // otherwise SSH has proved it
		if err = prove(ctx, c); err != nil {
			return 0, nil, err
		}
		proved.set(c, true) // at once, because the message can fail when the answers take long
	}
	if status, answer, err = say(ctx, c, path, message, "Authorization: Bearer "+c.Key); err != nil {
		proved.set(c, false)
	}
	return status, answer, err
}

// In another network, another device can have the panel's address or answer to its name. On a workstation, another user can
// take the port of the way back. So whoever answers has to prove that it knows the device key before it gets the key, a report
// or a say in what happens here (PRD 7.3). A proof ends after 30 seconds, however many good answers there were, because a
// stranger can say yes to everything. It ends at once when an answer is missing or not one of the panel's.
var proved proof

type proof struct {
	sync.Mutex
	by config
	at time.Time
}

const proofLasts = 30 * time.Second

func (p *proof) holds(c config) bool {
	p.Lock()
	defer p.Unlock()
	return p.by == c && time.Since(p.at).Abs() < proofLasts
}

func (p *proof) set(c config, good bool) {
	p.Lock()
	defer p.Unlock()
	if good {
		p.by, p.at = c, time.Now().Round(0) // the clock on the wall goes on while the computer sleeps
	} else if p.by == c {
		p.by = config{}
	}
}

func prove(ctx context.Context, c config) error {
	b := make([]byte, 16)
	rand.Read(b)
	riddle := hex.EncodeToString(b)
	status, answer, err := say(ctx, c, "/api/v1/proof", struct {
		V      int    `json:"v"`
		Riddle string `json:"riddle"`
	}{1, riddle})
	if status == 0 || err == panelIsOff {
		return err
	}
	var is struct{ Proof string }
	if status != 200 || json.Unmarshal(answer, &is) != nil || !hmac.Equal([]byte(is.Proof), []byte(solve(riddle, strings.TrimSpace(c.Key)))) {
		return errStranger
	}
	return nil
}

func solve(riddle, key string) (proof string) {
	h := hmac.New(sha256.New, []byte(key))
	h.Write([]byte(riddle))
	return hex.EncodeToString(h.Sum(nil))
}

// proveTo answers a riddle, for whoever stands in for the panel.
func proveTo(message []byte, key string) (status int, answer []byte) {
	var is struct{ Riddle string }
	json.Unmarshal(message, &is)
	return 200, fmt.Appendf(nil, `{"proof":%q}`, solve(is.Riddle, key))
}

// say sends one message to whoever is there. Everything that a panel would not answer is an error.
func say(ctx context.Context, c config, path string, message any, headers ...string) (status int, answer []byte, err error) {
	limit := sendTimeout
	if c.isCalled() {
		limit = 4 * farTimeout // up to three others may come first
	}
	ctx, cancel := context.WithTimeout(ctx, limit)
	defer cancel()
	body, err := json.Marshal(message)
	if err != nil {
		return 0, nil, err
	}
	if c.isCalled() {
		status, answer, err = hand(ctx, c.socket, path, body)
	} else {
		status, answer, err = exchange(ctx, strings.TrimRight(c.Panel, "/")+path, body, 4096, append(headers, "Content-Type: application/json")...)
	}
	switch {
	case c.isCalled() && err != nil:
	case c.isCalled() && status == 502:
		err = panelIsAway
	case status == 400:
		err = errors.New("the panel could not read the report (400)")
	case status == 401: // a moment ago, it still knew the key
		err = errStranger
	case status == 502:
		err = panelIsOff
	case status == 503:
		err = notYet
	case err == nil && (status == 200 && json.Valid(answer) || status == 204 || status == 409 || status == 422):
	case status != 0:
		err = unexpected(status)
	default:
		dial := new(net.OpError)
		connected := !errors.As(err, &dial) || dial.Op != "dial"
		if err = inWords(err); err == cannotReach && connected && c.throughSSH() {
			err = errNoWay
		}
	}
	return status, answer, err
}

func unexpected(status int) error { return fmt.Errorf("unexpected answer from the panel (%d)", status) }

// inWords says for a person why there is no answer.
func inWords(err error) error {
	var lookup *net.DNSError
	switch {
	case err == errAddress, err == errTooLong:
		return err
	case errors.Is(err, context.DeadlineExceeded), errors.Is(err, os.ErrDeadlineExceeded):
		return notReached(fmt.Sprintf("the panel did not answer within %.0f seconds", sendTimeout.Seconds()))
	case errors.As(err, &lookup): // Linux finds no .local names without extra software
		return notReached("this computer cannot find the panel by its name; use the IP address that the panel shows")
	}
	return cannotReach
}
