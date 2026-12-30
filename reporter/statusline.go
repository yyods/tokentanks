package main

import (
	"encoding/json"
	"fmt"
	"io"
	"strings"
	"time"
)

const (
	repeatAfter = 5 * time.Minute // same numbers, but the account is still in use
	retryAfter  = 1 * time.Minute // the last report did not arrive
)

// reading is what one status line run says about the limits.
type reading struct {
	Weekly   Window  `json:"weekly"`
	FiveHour *Window `json:"five_hour,omitempty"`
	APITime  float64 `json:"api_time,omitempty"` // grows with every reply
}

func (r reading) sameNumbers(o reading) bool {
	if (r.FiveHour == nil) != (o.FiveHour == nil) {
		return false
	}
	return r.Weekly == o.Weekly && (r.FiveHour == nil || *r.FiveHour == *o.FiveHour)
}

// statusInput is the part of Claude Code's status line data that is used (PRD 7.4).
type statusInput struct {
	SessionID string `json:"session_id"`
	Model     struct {
		Name string `json:"display_name"`
	} `json:"model"`
	Cost struct {
		APITime number `json:"total_api_duration_ms"`
	} `json:"cost"`
	RateLimits struct {
		SevenDay *statusWindow `json:"seven_day"`
		FiveHour *statusWindow `json:"five_hour"`
	} `json:"rate_limits"`
}

type statusWindow struct {
	Used     number `json:"used_percentage"`
	ResetsAt number `json:"resets_at"`
}

func (w *statusWindow) window() *Window {
	if w == nil {
		return nil
	}
	return newWindow(w.Used, w.ResetsAt)
}

// reading gives nothing when the weekly limit is missing, which is normal when a session starts (R-6).
func (in statusInput) reading() (reading, bool) {
	weekly := in.RateLimits.SevenDay.window()
	if weekly == nil {
		return reading{}, false
	}
	return reading{Weekly: *weekly, FiveHour: in.RateLimits.FiveHour.window(), APITime: in.Cost.APITime.value}, true
}

// parseStatus reads one JSON value. It does not wait for the end of the input, and not for more than a
// second, so the terminal gets its line in any case.
func parseStatus(stdin io.Reader) statusInput {
	done := make(chan statusInput, 1)
	go func() {
		var in statusInput
		json.NewDecoder(stdin).Decode(&in) // other fields may change their type without harm
		done <- in
	}()
	select {
	case in := <-done:
		return in
	case <-time.After(time.Second):
		return statusInput{}
	}
}

// due says whether these numbers need a report. Claude Code also runs the status line when nothing
// was received, for example after a mode change. Such a run repeats old numbers, and sending them
// again would make them look new on the panel.
func due(r reading, prev seen, last *sent, now time.Time) bool {
	finished := last != nil && last.At >= prev.HandedAt   // the sender has written down what became of it
	since := now.Sub(time.UnixMilli(prev.HandedAt)).Abs() // the clock may have been set back
	switch {
	case r.APITime == prev.APITime && r.Weekly == prev.Weekly && (r.FiveHour == nil || r.sameNumbers(prev.reading)):
		// No reply since the last run. A 5-hour limit that is missing now has only ended.
		return prev.HandedAt != 0 && !finished && since >= retryAfter
	case !r.sameNumbers(prev.reading):
		return true
	case finished && last.Error == "":
		return since >= repeatAfter
	}
	return since >= retryAfter
}

// statusline prints the line for the terminal and hands anything new to a background copy of this
// program. Claude Code waits for this function, so it does nothing slow (R-5).
func (a app) statusline(stdin io.Reader, stdout io.Writer, handOff func(handoff) error) {
	in := parseStatus(stdin)
	seenFile, sentFile := sessionFile(in.SessionID, "seen"), sessionFile(in.SessionID, "sent")
	var last *sent
	if s := (sent{}); a.load(sentFile, &s) {
		last = &s
	}
	r, ok := in.reading()
	now := time.Now()
	fmt.Fprintln(stdout, statusText(in.Model.Name, r, ok, last, now))
	if _, err := a.config(); err != nil {
		return // not set up: only show the line
	}
	var prev seen
	switch {
	case !a.load(seenFile, &prev):
		// The first run of a session. If it has numbers already, they come from before: Claude Code keeps
		// them after /clear, and they can be hours old. They wait for the next reply.
		a.save(seenFile, seen{reading: r})
	case !ok:
	case due(r, prev, last, now):
		// First hand over, then save. Claude Code can stop this program in between, and a report that is
		// sent twice does no harm.
		at := now.UnixMilli()
		if handOff(handoff{File: sentFile, Reading: r, At: at}) == nil {
			a.save(seenFile, seen{reading: r, HandedAt: at})
		}
	case r.APITime != prev.APITime:
		// Remember the reply, so that a later run without a reply is not taken for a new one.
		a.save(seenFile, seen{reading: r, HandedAt: prev.HandedAt})
	}
}

func statusText(model string, r reading, ok bool, last *sent, now time.Time) string {
	var parts []string
	if model != "" {
		parts = append(parts, model)
	}
	if !ok {
		return strings.Join(append(parts, "weekly limit not known yet"), " · ")
	}
	parts = append(parts, fmt.Sprintf("%d%% left, resets %s", r.Weekly.left(), when(r.Weekly.resets(), now)))
	if r.FiveHour != nil {
		parts = append(parts, fmt.Sprintf("5-hour limit: %d%% left, resets %s", r.FiveHour.left(), when(r.FiveHour.resets(), now)))
	}
	if last != nil && last.Email != "" && sameWeek(last.Weekly.ResetsAt, r.Weekly.ResetsAt) {
		parts = append(parts, shortEmail(last.Email))
	}
	return strings.Join(parts, " · ")
}

func when(t, now time.Time) string {
	if t.Year() == now.Year() && t.YearDay() == now.YearDay() {
		return "today " + t.Format("15:04")
	}
	return t.Format("Mon 15:04")
}
