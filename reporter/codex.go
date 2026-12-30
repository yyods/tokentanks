package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"time"
)

const weekMinutes = 7 * 24 * 60

type codexWindow struct {
	Used     number `json:"usedPercent"`
	Minutes  number `json:"windowDurationMins"`
	ResetsAt number `json:"resetsAt"`
}

type codexBucket struct {
	ID        string       `json:"limitId"`
	Plan      string       `json:"planType"`
	Primary   *codexWindow `json:"primary"`
	Secondary *codexWindow `json:"secondary"`
}

type codexLimits struct {
	At           time.Time              `json:"-"` // when Codex gave this answer
	AccountID    string                 `json:"accountId"`
	RateLimits   codexBucket            `json:"rateLimits"`
	ByLimitID    map[string]codexBucket `json:"rateLimitsByLimitId"`
	ResetCredits *struct {
		Available number `json:"availableCount"`
	} `json:"rateLimitResetCredits"`
}

type codexAccount struct {
	Account *struct {
		Type  string `json:"type"`
		Email string `json:"email"`
	} `json:"account"`
}

// general is the allowance that ChatGPT and Codex share. The others count single models only.
func (l codexLimits) general() codexBucket {
	if b, ok := l.ByLimitID["codex"]; ok {
		return b
	}
	if l.RateLimits.ID == "" || l.RateLimits.ID == "codex" {
		return l.RateLimits
	}
	return codexBucket{}
}

// weekly finds the 7-day window by its length. Which slot it is in depends on the plan: with no
// 5-hour limit, it is in "primary".
func (b codexBucket) weekly() *Window {
	for _, w := range []*codexWindow{b.Primary, b.Secondary} {
		if w != nil && w.Minutes.ok && w.Minutes.value == weekMinutes {
			return newWindow(w.Used, w.ResetsAt)
		}
	}
	return nil
}

// problem says why this login has no weekly limit, or nothing.
func (a codexAccount) problem() error {
	switch {
	case a.Account == nil:
		return errors.New("Codex is not signed in")
	case a.Account.Type != "chatgpt":
		return errors.New("Codex is signed in with an API key, which has no weekly limit; sign in with ChatGPT")
	}
	return nil
}

var errNoAnswer = errors.New("codex stopped without an answer")

// indexTime is enough for the longest first start. Codex then builds an index of all old sessions, and
// when it is stopped by force in that time, it will not start again for 15 minutes.
var indexTime = 10 * time.Minute

// readCodex asks the Codex CLI for the account's current limits (R-8, PRD 7.5). It only ever reads.
// The same interface can also spend a banked reset, which this program must never do.
func readCodex(codex tool, limit time.Duration) (acc codexAccount, lim codexLimits, err error) {
	// Codex answers in half the time when it does not look for plugins first.
	acc, lim, err = askCodex(limit, codex.command("app-server", "--disable", "plugins"))
	if errors.Is(err, errNoAnswer) { // a version without that option stops at once
		acc, lim, err = askCodex(limit, codex.command("app-server"))
	}
	return acc, lim, err
}

// askCodex starts Codex for two questions. Codex may be renewing the login at the same time, and
// breaking that off can sign the user out. So Codex always ends by itself, which it does when its input
// closes, and after an error it first gets another minute. It is stopped by force only when even
// indexTime was not enough. Otherwise one more would hang around every ten minutes (R-8).
func askCodex(limit time.Duration, cmd *exec.Cmd) (acc codexAccount, lim codexLimits, err error) {
	cmd.Dir = os.TempDir() // so that no project's settings apply
	in, err := cmd.StdinPipe()
	if err != nil {
		return acc, lim, err
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		return acc, lim, err
	}
	var said words
	cmd.Stderr = &said
	if err := cmd.Start(); err != nil {
		return acc, lim, errors.New("codex could not be started")
	}
	defer in.Close()

	type answers struct {
		acc codexAccount
		lim codexLimits
		err error
	}
	done := make(chan answers, 1)
	go func() {
		acc, lim, err := converse(in, out)
		done <- answers{acc, lim, err}
	}()
	var a answers
	select {
	case a = <-done:
	case <-awake(limit):
		if limit >= indexTime {
			killTree(cmd)
		}
		return acc, lim, fmt.Errorf("codex did not answer within %d seconds", int(limit.Seconds()))
	}
	a.lim.At = time.Now().Round(0) // without the monotonic clock, which can stand still while the computer sleeps

	ended := make(chan struct{})
	go func() {
		cmd.Wait()
		close(ended)
	}()
	if a.err != nil {
		select {
		case <-ended:
			a.err = failure{a.err, firstLine(said)}
		case <-awake(patience):
		}
	}
	in.Close()
	select {
	case <-ended:
	case <-time.After(patience):
	}
	return a.acc, a.lim, a.err
}

// awake waits until the computer has been awake for this long. On Windows, timers go on while it sleeps. So this
// waits in steps of a second, and a sleep counts as one step at most.
func awake(d time.Duration) <-chan struct{} {
	over := make(chan struct{})
	go func() {
		for ; d > 0; d -= time.Second {
			time.Sleep(min(d, time.Second))
		}
		close(over)
	}()
	return over
}

// converse asks who is signed in and, if that makes sense, how much is used.
func converse(in io.Writer, out io.Reader) (acc codexAccount, lim codexLimits, err error) {
	c := codexConn{in: json.NewEncoder(in), out: json.NewDecoder(out)}
	client := map[string]any{"name": "tokentanks_reporter", "title": "TokenTanks reporter", "version": version}
	if err = c.call(0, "initialize", map[string]any{"clientInfo": client}, nil); err != nil {
		return acc, lim, err
	}
	c.in.Encode(map[string]any{"method": "initialized"})
	err = c.call(1, "account/read", map[string]any{"refreshToken": false}, &acc)
	if err == nil && acc.problem() == nil {
		err = c.call(2, "account/rateLimits/read", nil, &lim)
	}
	return acc, lim, err
}

// words keeps the beginning of what a program says.
type words []byte

func (w *words) Write(p []byte) (int, error) {
	*w = append(*w, p[:min(len(p), 4096-len(*w))]...)
	return len(p), nil
}

type codexConn struct {
	in  *json.Encoder
	out *json.Decoder
}

// call sends one request and waits for its answer. Anything else the app server says is skipped. The
// text of an error can hold private data, so only its number is used.
func (c codexConn) call(id int, method string, params, result any) error {
	msg := map[string]any{"id": id, "method": method}
	if params != nil {
		msg["params"] = params
	}
	if err := c.in.Encode(msg); err != nil {
		return errNoAnswer
	}
	for {
		var m struct {
			ID     json.RawMessage `json:"id"`
			Method string          `json:"method"`
			Result json.RawMessage `json:"result"`
			Error  *struct {
				Code int `json:"code"`
			} `json:"error"`
		}
		if err := c.out.Decode(&m); errors.Is(err, io.EOF) || errors.Is(err, os.ErrClosed) {
			return errNoAnswer
		} else if err != nil {
			return errors.New("codex gave an answer this program does not understand")
		}
		if m.Method != "" || string(m.ID) != fmt.Sprint(id) {
			continue
		}
		if m.Error != nil {
			return fmt.Errorf("codex could not answer %s right now (error %d)", method, m.Error.Code)
		}
		if result != nil && json.Unmarshal(m.Result, result) != nil {
			return errors.New("codex gave an answer this program does not understand")
		}
		return nil
	}
}

// openaiReport turns the two answers into what may be sent, without the computer's name.
func openaiReport(acc codexAccount, lim codexLimits) (Report, error) {
	if err := acc.problem(); err != nil {
		return Report{}, err
	}
	if lim.AccountID == "" {
		return Report{}, errors.New("Codex does not say which account the limit belongs to; update the Codex CLI")
	}
	bucket := lim.general()
	w := bucket.weekly()
	if w == nil {
		return Report{}, errors.New("Codex did not report a weekly limit")
	}
	r := Report{
		Provider: "openai",
		Account:  accountCode("openai", lim.AccountID),
		Email:    acc.Account.Email,
		Plan:     openaiPlan(bucket.Plan),
		Weekly:   *w,
		Live:     true,
	}
	if lim.ResetCredits != nil && lim.ResetCredits.Available.ok {
		n := int64(lim.ResetCredits.Available.value)
		r.BankedResets = &n
	}
	return r, nil
}

// openaiPlan gives a plan the name OpenAI shows to people.
func openaiPlan(p string) string {
	switch p {
	case "pro":
		return "Pro 200"
	case "prolite":
		return "Pro 100"
	case "promax":
		return "Pro 500"
	case "team":
		return "Business"
	}
	return titleCase(p)
}
