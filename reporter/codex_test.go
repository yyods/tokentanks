package main

import (
	"encoding/json"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const (
	codexSignedIn = `{"account":{"type":"chatgpt","email":"owner@example.com","planType":"pro"},"requiresOpenaiAuth":true}`
	codexAccID    = "11111111-2222-4333-8444-555555555555"
)

func codexAnswers(account, limits string) string {
	return `{"account/read":` + account + `,"account/rateLimits/read":` + limits + `}`
}

func (c *computer) codex() tool { return tool{name: "codex", path: filepath.Join(c.bin, exe("codex"))} }

func TestOpenAI(t *testing.T) {
	const weekly = `{"usedPercent":37,"windowDurationMins":10080,"resetsAt":1798876800}`
	const fiveHour = `{"usedPercent":90,"windowDurationMins":300,"resetsAt":1798300000}`
	id := `"accountId":"` + codexAccID + `"`
	code := accountCode("openai", codexAccID)

	patience = time.Second // after an error, Codex gets this time before its input closes
	t.Cleanup(func() { patience = time.Minute })
	for _, tc := range []struct {
		name, answers string
		want          string // "account percent reset banked", or part of the error
	}{
		{"no 5-hour limit, so the week is in primary",
			codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":`+weekly+`,"secondary":null},"rateLimitResetCredits":{"availableCount":2,"credits":[]}}`),
			code + " 37 1798876800 2"},
		{"week in secondary",
			codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":`+fiveHour+`,"secondary":`+weekly+`}}`),
			code + " 37 1798876800 -"},
		{"several limits: only the general one counts",
			codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":`+weekly+`},"rateLimitsByLimitId":{"other":{"primary":{"usedPercent":99,"windowDurationMins":10080,"resetsAt":1798876800}},"codex":{"primary":`+weekly+`}}}`),
			code + " 37 1798876800 -"},
		{"a week that has just started",
			codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":{"usedPercent":0,"windowDurationMins":10080,"resetsAt":1798876800}},"rateLimitResetCredits":{"availableCount":0}}`),
			code + " 0 1798876800 0"},
		{"only a limit for one model", codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"limitId":"other","primary":`+weekly+`}}`), "did not report a weekly limit"},
		{"an older version", `{"old":1,` + codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"limitId":"codex","primary":`+weekly+`}}`)[1:], code + " 37 1798876800 -"},
		{"no percentage", codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":{"windowDurationMins":10080,"resetsAt":1798876800}}}`), "did not report a weekly limit"},
		{"no reset time", codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":{"usedPercent":0,"windowDurationMins":10080,"resetsAt":null}}}`), "did not report a weekly limit"},
		{"only a 5-hour limit", codexAnswers(codexSignedIn, `{`+id+`,"rateLimits":{"primary":`+fiveHour+`}}`), "did not report a weekly limit"},
		{"no account ID", codexAnswers(codexSignedIn, `{"accountId":null,"rateLimits":{"primary":`+weekly+`}}`), "which account"},
		{"not signed in", codexAnswers(`{"account":null,"requiresOpenaiAuth":true}`, `{}`), "not signed in"},
		{"API key", codexAnswers(`{"account":{"type":"apiKey"},"requiresOpenaiAuth":true}`, `{}`), "API key"},
		{"limits not available", `{"account/read":` + codexSignedIn + `}`, "could not answer account/rateLimits/read right now"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			c := newComputer(t)
			c.write("codex.json", tc.answers)
			start := time.Now()
			acc, lim, err := readCodex(c.codex(), time.Minute)
			if took := time.Since(start); err != nil && took < patience {
				t.Errorf("Codex got only %v after an error", took)
			}
			var r Report
			if err == nil {
				r, err = openaiReport(acc, lim)
			}
			if err != nil {
				if !strings.Contains(err.Error(), tc.want) {
					t.Fatalf("got error %q, want %q", err, tc.want)
				}
				return
			}
			banked := "-"
			if r.BankedResets != nil {
				b, _ := json.Marshal(r.BankedResets)
				banked = string(b)
			}
			used, _ := json.Marshal(r.Weekly.UsedPercentage)
			resets, _ := json.Marshal(r.Weekly.ResetsAt)
			if got := strings.Join([]string{r.Account, string(used), string(resets), banked}, " "); got != tc.want {
				t.Errorf("got %q, want %q", got, tc.want)
			}
			// The app server can also spend a banked reset. Only these requests may ever be sent.
			if got := c.read("codex.calls"); got != "initialize\ninitialized\naccount/read\naccount/rateLimits/read\n" {
				t.Errorf("requests sent:\n%s", got)
			}
		})
	}
}

// Codex can need minutes for its first answer. Nobody waits that long in front of `check`, but Codex
// must not be stopped by force: it goes on and ends by itself.
func TestBusyCodexIsNotStopped(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("codex.json", `{"busy":1}`)
	start := time.Now()
	_, _, err := readCodex(c.codex(), time.Second)
	if took := time.Since(start); err == nil || !strings.Contains(err.Error(), "did not answer within 1 seconds") || took > 30*time.Second {
		t.Errorf("err = %v after %v", err, took)
	}
	for range 100 {
		if c.read("codex.calls") == "finished\n" {
			return
		}
		time.Sleep(50 * time.Millisecond)
	}
	t.Error("Codex did not get to finish")
}

func TestLoginWithoutLimitIsNotAskedForIt(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	c.write("codex.json", `{"account/read":{"account":null,"requiresOpenaiAuth":true}}`)
	start := time.Now()
	acc, _, err := readCodex(c.codex(), time.Minute)
	if took := time.Since(start); err != nil || acc.problem() == nil || took > 30*time.Second {
		t.Errorf("err = %v, problem = %v after %v", err, acc.problem(), took)
	}
}

func TestOpenAIPlanNames(t *testing.T) {
	for in, want := range map[string]string{"pro": "Pro 200", "prolite": "Pro 100", "plus": "Plus", "something_new": "Something_new", "": ""} {
		if got := openaiPlan(in); got != want {
			t.Errorf("openaiPlan(%q) = %q, want %q", in, got, want)
		}
	}
}
