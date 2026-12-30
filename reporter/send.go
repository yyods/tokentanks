package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"slices"
	"strings"
	"time"
)

// handoff is what the status line passes to the background sender.
type handoff struct {
	File    string  `json:"file"` // where the result for this session is kept
	Reading reading `json:"reading"`
	At      int64   `json:"at"` // Unix milliseconds
}

// again holds the waiting times before another try when the panel is out of reach, for example while it
// restarts. The next reply, which would repeat the report, may be hours away.
var again = []time.Duration{10 * time.Second, time.Minute}

var tooOld = 3 * time.Minute // the panel would show the numbers as current

var errTooOld = errors.New("the numbers are too old to send now")

// startSender starts a background copy of this program and does not wait for it. Claude Code stops a
// status line that is still running when the next update arrives, so the sender must not depend on
// this process (PRD 7.4).
func (a app) startSender(h handoff) error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	b, err := json.Marshal(h)
	if err != nil {
		return err
	}
	cmd := exec.Command(exe, "send", "-home", a.home)
	cmd.Dir = a.home
	detach(cmd)
	in, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	if err := cmd.Start(); err != nil {
		return err
	}
	in.Write(b) // small enough to fit in the pipe, so this does not wait for the sender
	in.Close()
	return cmd.Process.Release()
}

// send finds out whose numbers these are, sends them and remembers the result.
func (a app) send(ctx context.Context, h handoff) {
	c, err := a.config()
	if err != nil || a.writable() != nil { // without the state, every status line would start all over again
		return
	}
	s := sent{reading: h.Reading}
	defer a.tidy(time.Now())
	note := func(err error, more bool) {
		s.At, s.Error, s.Again = time.Now().UnixMilli(), "", more
		if err != nil {
			s.Error = err.Error()
		}
		a.save(h.File, s)
	}

	if s.Identity, err = a.owner(h.Reading); err != nil {
		note(err, false)
		return
	}
	a.remember(s.Identity, h.Reading)
	for i := 0; ; i++ {
		// The computer may have been asleep in the meantime.
		if time.Since(time.UnixMilli(h.At)).Abs() > tooOld {
			note(errTooOld, false)
			return
		}
		err := postFromTerminal(ctx, c, Report{
			Provider: "claude", Account: s.Account, Email: s.Email, Plan: s.Plan,
			Weekly: h.Reading.Weekly, FiveHour: h.Reading.FiveHour,
		})
		more := errors.As(err, new(notReached)) && i < len(again)
		note(err, more)
		if !more {
			return
		}
		time.Sleep(again[i])
		var now seen
		if a.load(strings.Replace(h.File, "-sent", "-seen", 1), &now) && now.HandedAt > h.At {
			return // another sender has newer numbers
		}
	}
}

// owner says whose numbers these are.
func (a app) owner(r reading) (Identity, error) {
	claude, _, err := installed("claude", oldestClaude)
	if err != nil {
		return Identity{}, err
	}
	signedIn, err := signedInClaude(claude)
	if err != nil {
		return Identity{}, err
	}
	who, learned, err := match(signedIn, r.Weekly, a.knownAccounts(), func() (Window, error) {
		usage, err := usageOf(signedIn, claude)
		if err != nil {
			return Window{}, err
		}
		return *usage.Weekly, nil
	})
	if learned != nil {
		a.remember(signedIn, reading{Weekly: *learned})
	}
	return who, err
}

var errNoTime = errors.New("Claude names no reset time for this account, probably because it has not been used this week")

// usageOf reads the limits of the login in use, with a weekly one at least. They come without a name, so Claude
// Code is asked once more who is signed in. When that has changed, nobody knows whose limits they are.
func usageOf(signedIn Identity, claude tool) (claudeUsage, error) {
	usage, err := readClaudeUsage(claude)
	if err != nil {
		return claudeUsage{}, err
	}
	after, err := signedInClaude(claude)
	switch {
	case err != nil:
		return claudeUsage{}, err
	case after.Account != signedIn.Account:
		return claudeUsage{}, errors.New("the account changed in the meantime")
	case usage.Weekly == nil && usage.NoTime:
		return claudeUsage{}, errNoTime
	case usage.Weekly == nil:
		return claudeUsage{}, errors.New("/usage gave no weekly limit")
	case !usage.Fresh: // the last known numbers can also be those of an earlier login
		return claudeUsage{}, errors.New("Claude Code could not get new numbers")
	}
	return usage, nil
}

// match guards against reporting one account's numbers as another's. Claude Code names the account
// that is signed in now, but a session in another terminal can go on with an older login for hours.
// On the panel a later week replaces an earlier one, so a single mix-up could hide the right numbers
// for days. The reset time tells the accounts apart: Anthropic gives each its own time of the week.
//
// ask returns the current week of the login in use. It takes a few seconds, so it is only used for an account
// that is new on this computer. The week is returned as learned when it may be remembered for this account.
//
// After some logins, Claude Code went on naming the previous account for days. So the name is not believed
// when a known account suddenly has another time, or when a new account has the time of a known one.
func match(signedIn Identity, w Window, accounts []known, ask func() (Window, error)) (who Identity, learned *Window, err error) {
	isNew := true
	var others []Identity // known to have the time of these numbers
	for _, k := range accounts {
		same := sameTimeOfWeek(k.Weekly.ResetsAt, w.ResetsAt)
		if k.Account == signedIn.Account {
			if same {
				return signedIn, nil, nil
			}
			isNew = false
		} else if same {
			others = append(others, k.Identity)
		}
	}
	if isNew {
		usage, err := ask()
		if err != nil {
			return Identity{}, nil, fmt.Errorf("cannot tell yet whose numbers these are: %w", err)
		}
		inUse := sameTimeOfWeek(usage.ResetsAt, w.ResetsAt) // these are the numbers of the login in use
		taken := slices.ContainsFunc(accounts, func(k known) bool { return sameTimeOfWeek(k.Weekly.ResetsAt, usage.ResetsAt) })
		switch {
		case inUse && taken:
			return Identity{}, nil, errors.New("not certain whose numbers these are, because another account on this computer resets at the same time; run check")
		case inUse:
			return signedIn, &usage, nil
		case !taken:
			learned = &usage
		}
	}
	if len(others) == 1 { // from a terminal that still uses this login
		return others[0], learned, nil
	}
	return Identity{}, learned, errors.New("not certain whose numbers these are; sign in again with /login, then run check")
}

// contradicting are the accounts that are remembered wrongly if the name is right: this account with another time of
// the week, and others with this one. That happens when Claude Code gave a wrong name for an account that was new here.
func contradicting(signedIn Identity, w Window, accounts []known) (wrong []known) {
	for _, k := range accounts {
		if own := k.Account == signedIn.Account; own != sameTimeOfWeek(k.Weekly.ResetsAt, w.ResetsAt) {
			wrong = append(wrong, k)
		}
	}
	return wrong
}
