package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

// poll is one round: it reads the Claude and the OpenAI limits at the same time and sends them. The
// reporter in the background does the same every 10 minutes by itself (run.go, R-8, R-10).
func (a app) poll(ctx context.Context, stdout, stderr io.Writer) int {
	if a.round(ctx, stdout, stderr).failed {
		return 1
	}
	return 0
}

type outcome struct {
	failed bool
	unsent bool // the panel could not be reached, so another try makes sense
}

func (a app) round(ctx context.Context, stdout, stderr io.Writer) outcome {
	c, err := a.config()
	if err != nil {
		fmt.Fprintln(stderr, "Not sent:", err)
		return outcome{failed: true}
	}
	lock, err := a.lock("poll.lock")
	switch {
	case errors.Is(err, errRunning):
		fmt.Fprintln(stdout, "Not sent:", err)
		return outcome{}
	case err != nil:
		fmt.Fprintln(stderr, "Not sent:", err)
		return outcome{failed: true}
	}
	defer lock.Close()

	var claude []half
	var openai half
	var wg sync.WaitGroup
	wg.Go(func() {
		for _, dir := range a.logins() { // one after the other, because Claude Code takes 225 MB each time
			name := "Claude"
			if dir != "" {
				name += " " + filepath.Base(dir)
			}
			h := sendHalf(ctx, c, name, func() (Report, error) { return a.liveClaude(dir) })
			if dir != "" && errors.Is(h.err, errOtherWeek) {
				h.err = errOtherWeekHere
			}
			claude = append(claude, h)
		}
	})
	wg.Go(func() { openai = sendHalf(ctx, c, "OpenAI", liveOpenAI) })
	wg.Wait()
	result, end, missing := round{At: time.Now().UnixMilli(), OpenAI: openai.result()}, outcome{}, true
	for _, h := range claude {
		what := h.result()
		if folder, ok := strings.CutPrefix(h.name, "Claude "); ok {
			what += " (folder " + folder + ")"
		}
		result.Claude = append(result.Claude, what)
	}
	a.save(roundFile, result)
	for _, h := range append(claude, openai) {
		h.print(stdout, stderr)
		end.failed, missing = end.failed || h.failed(), missing && h.missing()
		end.unsent = end.unsent || errors.As(h.err, new(notReached))
	}
	end.failed = end.failed || missing
	return end
}

// half is what became of one account in a round.
type half struct {
	name   string
	report Report
	err    error // nil: sent
}

func sendHalf(ctx context.Context, c config, name string, read func() (Report, error)) half {
	r, err := read()
	if err == nil {
		err = post(ctx, c, r)
	}
	return half{name, r, err}
}

// missing says that the provider's program is not on this computer. That is normal and no failure.
func (h half) missing() bool { return errors.As(h.err, new(notInstalled)) }

func (h half) failed() bool { return h.err != nil && !h.missing() }

func (h half) result() string {
	if h.err != nil {
		return h.err.Error()
	}
	return "sent"
}

func (h half) print(stdout, stderr io.Writer) {
	switch {
	case h.err == nil:
		provider, _, _ := strings.Cut(h.name, " ")
		fmt.Fprintf(stdout, "Sent: %s %s, %s\n", provider, shortEmail(h.report.Email), limitText(h.report.Weekly))
	case h.missing():
		fmt.Fprintf(stdout, "%s not sent: %s\n", h.name, h.err)
	default:
		fmt.Fprintf(stderr, "%s not sent: %s\n", h.name, h.err)
	}
}

var errRunning = errors.New("another round is still running")

// lock makes sure that only one round runs at a time, and only one program that keeps running. The file always stays
// there: what counts is that this program has it open. So the lock ends with the program, also after a crash.
func (a app) lock(name string) (io.Closer, error) {
	os.MkdirAll(a.stateDir(), 0o700)
	f, err := openAlone(filepath.Join(a.stateDir(), name))
	if err != nil && !errors.Is(err, errRunning) {
		err = errors.New("cannot write to the settings folder")
	}
	return f, err
}

// liveClaude reads the limits of one Claude login (PRD 7.4).
func (a app) liveClaude(login string) (Report, error) {
	claude, _, err := installed("claude", oldestClaude)
	if err != nil {
		return Report{}, err
	}
	claude.login = login
	return a.readClaude(claude)
}

func (a app) readClaude(claude tool) (Report, error) {
	auth, err := readClaudeAuth(claude)
	if err != nil {
		return Report{}, err
	}
	signedIn, err := auth.identity()
	if err != nil {
		if !auth.LoggedIn {
			a.noteEnding(claude.login, ending{Until: time.Now().Unix()})
		}
		return Report{}, err
	}
	ends := ending{Account: signedIn.Account}
	if from, _, known := auth.ends(); known {
		ends.Until = from.Unix()
	}
	a.noteRenewal(claude.login, ends)
	asked := time.Now().Round(0) // without the monotonic clock, which can stand still while the computer sleeps
	usage, err := usageOf(signedIn, claude)
	switch {
	case err != nil:
		return Report{}, err
	case time.Since(asked) > tooOld:
		return Report{}, errTooOld
	}
	who := signedIn
	if claude.login == "" { // in a folder that is only for one account, there never was another name
		who, _, err = match(signedIn, *usage.Weekly, a.knownAccounts(), func() (Window, error) { return *usage.Weekly, nil })
		if err != nil {
			return Report{}, err
		}
	}
	a.remember(who, reading{Weekly: *usage.Weekly, FiveHour: usage.FiveHour})
	ends.Account = who.Account
	a.noteEnding(claude.login, ends)
	return Report{
		Provider: "claude", Account: who.Account, Email: who.Email, Plan: who.Plan,
		Weekly: *usage.Weekly, FiveHour: usage.FiveHour, Live: true, Fable: usage.Fable,
	}, nil
}

// liveOpenAI reads the limits of the account that Codex is signed in to (PRD 7.5).
func liveOpenAI() (Report, error) {
	codex, err := findTool("codex")
	if err != nil {
		return Report{}, err
	}
	acc, lim, err := readCodex(codex, indexTime)
	switch {
	case err != nil:
		return Report{}, err
	case time.Since(lim.At) > tooOld: // the computer went to sleep before Codex had ended
		return Report{}, errTooOld
	}
	return openaiReport(acc, lim)
}
