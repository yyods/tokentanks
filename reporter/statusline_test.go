package main

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// The resets of two weeks: one of Claude, and one of OpenAI, which can start at any time
const claudeReset, openaiReset = 1798660800, 1798876800

func TestReadingNeedsBothNumbers(t *testing.T) {
	for _, tc := range []struct {
		name, json string
		want       string
	}{
		{"normal", `{"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":1798660800}}}`, "2 1798660800 no-5h"},
		{"with a 5-hour limit", `{"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":1798660800},"five_hour":{"used_percentage":30.5,"resets_at":1798300000}}}`, "2 1798660800 30.5"},
		{"5-hour limit without a reset time", `{"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":1798660800},"five_hour":{"used_percentage":30}}}`, "2 1798660800 no-5h"},
		{"before the first reply", `{"session_id":"x","model":{"display_name":"M"}}`, "none"},
		{"only the 5-hour limit", `{"rate_limits":{"five_hour":{"used_percentage":30,"resets_at":1798300000}}}`, "none"},
		{"no percentage", `{"rate_limits":{"seven_day":{"resets_at":1798660800}}}`, "none"},
		{"no reset time", `{"rate_limits":{"seven_day":{"used_percentage":0}}}`, "none"},
		{"null", `{"rate_limits":{"seven_day":null}}`, "none"},
		{"null percentage", `{"rate_limits":{"seven_day":{"used_percentage":null,"resets_at":1798660800}}}`, "none"},
		{"percentage as text", `{"rate_limits":{"seven_day":{"used_percentage":"2","resets_at":1798660800}}}`, "none"},
		{"reset time as text", `{"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":"2026-12-31T03:00:00Z"}}}`, "none"},
		{"percentage as an object", `{"rate_limits":{"seven_day":{"used_percentage":{"value":2},"resets_at":1798660800}}}`, "none"},
		{"another field changed type", `{"model":"text now","cost":[],"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":1798660800}}}`, "2 1798660800 no-5h"},
		{"empty", ``, "none"},
		{"not JSON", `hello`, "none"},
	} {
		got := "none"
		if r, ok := parseStatus(strings.NewReader(tc.json)).reading(); ok {
			five := "no-5h"
			if r.FiveHour != nil {
				five = fmt.Sprint(r.FiveHour.UsedPercentage)
			}
			got = fmt.Sprintf("%v %d %s", r.Weekly.UsedPercentage, r.Weekly.ResetsAt, five)
		}
		if got != tc.want {
			t.Errorf("%s: got %q, want %q", tc.name, got, tc.want)
		}
	}
}

// Claude Code should close the input after the data. The terminal must get its line even if not.
func TestInputThatStaysOpen(t *testing.T) {
	t.Parallel()
	in, out := io.Pipe()
	go out.Write([]byte(`{"rate_limits":{"seven_day":{"used_percentage":2,"resets_at":1798660800}}}`))
	if _, ok := parseStatus(in).reading(); !ok {
		t.Error("the numbers were not read")
	}
	nothing, _ := io.Pipe()
	start := time.Now()
	parseStatus(nothing)
	if took := time.Since(start); took > time.Second+late {
		t.Errorf("waited %v for nothing", took)
	}
}

func TestDue(t *testing.T) {
	now := time.Unix(1798270000, 0)
	ago := func(d time.Duration) int64 { return now.Add(-d).UnixMilli() }
	r := func(used, api float64) reading { return reading{Weekly: Window{used, claudeReset}, APITime: api} }
	was := func(r reading, handed time.Duration) seen { return seen{reading: r, HandedAt: ago(handed)} }
	good := func(at time.Duration) *sent { return &sent{At: ago(at)} }
	bad := func(at time.Duration) *sent { return &sent{At: ago(at), Error: "cannot reach the panel"} }

	for _, tc := range []struct {
		name string
		now  reading
		prev seen
		last *sent
		want bool
	}{
		{"first numbers of a session", r(2, 0), seen{}, nil, true},
		{"numbers from before the session, redrawn without a reply", r(2, 0), seen{reading: r(2, 0)}, nil, false},
		{"numbers from before the session, then a reply", r(2, 100), seen{reading: r(2, 0)}, nil, true},
		{"numbers from before the session, then others", r(3, 0), seen{reading: r(2, 0)}, nil, true},
		{"new reply after a failed report, and the clock was set back", r(2, 200), was(r(2, 100), -time.Hour), bad(-time.Hour), true},
		{"the percentage changed", r(3, 200), was(r(2, 100), time.Second), good(time.Second), true},
		{"redrawn without a reply, hours later", r(2, 100), was(r(2, 100), 5*time.Hour), good(5 * time.Hour), false},
		{"redrawn without a reply, last report failed", r(2, 100), was(r(2, 100), 5*time.Hour), bad(5 * time.Hour), false},
		{"new reply, same numbers, just reported", r(2, 200), was(r(2, 100), 4*time.Minute), good(4 * time.Minute), false},
		{"new reply, same numbers, reported a while ago", r(2, 200), was(r(2, 100), 6*time.Minute), good(6 * time.Minute), true},
		{"new reply after a failed report", r(2, 200), was(r(2, 100), 61*time.Second), bad(60 * time.Second), true},
		{"new reply right after a failed report", r(2, 200), was(r(2, 100), 30*time.Second), bad(30 * time.Second), false},
		{"new reply, and the sender never finished", r(2, 200), was(r(2, 100), 61*time.Second), nil, true},
		{"new reply, and the last result is for older numbers", r(2, 200), was(r(2, 100), 61*time.Second), good(time.Hour), true},
		{"redrawn while the sender is at work", r(2, 100), was(r(2, 100), 30*time.Second), nil, false},
		{"redrawn, and the sender never finished", r(2, 100), was(r(2, 100), 61*time.Second), good(time.Hour), true},
	} {
		if got := due(tc.now, tc.prev, tc.last, now); got != tc.want {
			t.Errorf("%s: got %v", tc.name, got)
		}
	}
	five := r(2, 100)
	five.FiveHour = &Window{10, 1798280000}
	if !due(five, was(r(2, 100), time.Second), good(time.Second), now) {
		t.Error("a new 5-hour limit is not reported")
	}
	if due(r(2, 100), was(five, 5*time.Hour), good(5*time.Hour), now) {
		t.Error("when the 5-hour limit ends, old numbers are sent as new ones")
	}
	if !due(r(2, 200), was(five, time.Second), good(time.Second), now) {
		t.Error("the first reply without a 5-hour limit is not reported")
	}
}

func TestHandOver(t *testing.T) {
	a := app{home: t.TempDir()}
	os.WriteFile(filepath.Join(a.home, "config.json"), []byte(`{"panel":"http://x","key":"k","computer":"c"}`), 0o600)
	tries := 0
	var result error
	run := func(input string) {
		a.statusline(strings.NewReader(input), io.Discard, func(handoff) error {
			tries++
			var s seen
			if a.load(sessionFile("s", "seen"), &s); s.HandedAt != 0 {
				t.Error("noted as handed over too early; if Claude Code stops the status line now, the report is lost")
			}
			return result
		})
	}
	run(noNumbers("s"))
	result = errors.New("blocked")
	run(status("s", 10, claudeReset, 100))
	run(status("s", 10, claudeReset, 100))
	if tries != 2 {
		t.Errorf("a sender that does not start: tried %d times, want 2", tries)
	}
	result = nil
	run(status("s", 10, claudeReset, 100))
	run(status("s", 10, claudeReset, 100))
	if tries != 3 {
		t.Errorf("handed over %d times, want 3", tries)
	}
}

func TestStatusText(t *testing.T) {
	now := time.Unix(claudeReset, 0).Add(-108 * time.Hour)
	r := reading{Weekly: Window{2.4, claudeReset}}
	who := &sent{Identity: Identity{Account: "a", Email: "work@example.com"}, reading: r}
	at := time.Unix(claudeReset, 0).Format("Mon 15:04")
	five := r
	five.FiveHour = &Window{30, now.Unix() + 60}

	for _, tc := range []struct {
		name string
		got  string
		want string
	}{
		{"normal", statusText("Opus", r, true, who, now), "Opus · 98% left, resets " + at + " · wo…@example.com"},
		{"account not known yet", statusText("Opus", r, true, nil, now), "Opus · 98% left, resets " + at},
		{"no numbers yet", statusText("Opus", reading{}, false, who, now), "Opus · weekly limit not known yet"},
		{"5-hour limit", statusText("", five, true, nil, now), "98% left, resets " + at + " · 5-hour limit: 70% left, resets today " + now.Add(time.Minute).Format("15:04")},
	} {
		if tc.got != tc.want {
			t.Errorf("%s:\n got %q\nwant %q", tc.name, tc.got, tc.want)
		}
	}
	other := *who
	other.Weekly.ResetsAt += 86400
	if strings.Contains(statusText("", r, true, &other, now), "@") {
		t.Error("shows the previous account next to another account's numbers")
	}
}
