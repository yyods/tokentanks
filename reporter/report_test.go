package main

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"time"

	"tokentanks/reporter/internal/standin"
)

func num(v float64) number { return number{v, true} }

var missing number

func TestNewWindow(t *testing.T) {
	const reset = 1798660800
	for _, tc := range []struct {
		name        string
		used, reset number
		want        *Window
	}{
		{"normal", num(2), num(reset), &Window{2, reset}},
		{"a real zero is a number", num(0), num(reset), &Window{0, reset}},
		{"fraction", num(45.5), num(reset), &Window{45.5, reset}},
		{"fraction from a calculation", num(28.999999999999996), num(reset), &Window{29, reset}},
		{"over the limit counts as all used", num(103), num(reset), &Window{100, reset}},
		{"missing percentage", missing, num(reset), nil},
		{"missing reset time", num(2), missing, nil},
		{"negative", num(-1), num(reset), nil},
		{"reset time in milliseconds", num(2), num(reset * 1000), nil},
		{"reset time zero", num(2), num(0), nil},
	} {
		got := newWindow(tc.used, tc.reset)
		if (got == nil) != (tc.want == nil) || got != nil && *got != *tc.want {
			t.Errorf("%s: got %v, want %v", tc.name, got, tc.want)
		}
	}
}

func TestSameWeek(t *testing.T) {
	const r = 1798660800
	for d, want := range map[int64]bool{0: true, 1: true, 300: true, -300: true, 301: false, -301: false, 604800: false} {
		if sameWeek(r+d, r) != want {
			t.Errorf("reset times %d s apart: got %v", d, !want)
		}
	}
}

func TestSameTimeOfWeek(t *testing.T) {
	const r, sevenDays = 1798660800, 604800
	for d, want := range map[int64]bool{
		0: true, 300: true, -300: true, 301: false, -301: false, sevenDays: true, -5 * sevenDays: true,
		sevenDays + 299: true, sevenDays - 299: true, 3*sevenDays - 301: false, 86400: false, sevenDays / 2: false,
	} {
		if sameTimeOfWeek(r+d, r) != want || sameTimeOfWeek(r, r+d) != want {
			t.Errorf("reset times %d s apart: got %v", d, !want)
		}
	}
}

func TestShortEmail(t *testing.T) {
	for in, want := range map[string]string{
		"work@example.com":  "wo…@example.com",
		"abc@example.com":   "a…@example.com",
		"a@example.com":     "…@example.com",
		"สมชาย@example.com": "สม…@example.com",
		"a@b@example.com":   "a…@example.com",
		"owner@example.com": "ow…@example.com",

		"owner2@example.com":        "ow…2@example.com",
		"owner+claude3@example.com": "ow…3@example.com",
		"@example.com":              "",
		"nothing":                   "",
		"":                          "",
	} {
		if got := shortEmail(in); got != want {
			t.Errorf("shortEmail(%q) = %q, want %q", in, got, want)
		}
	}
}

// The code must never change: a different code would add a second tank for the same account.
func TestAccountCode(t *testing.T) {
	const id = "0b7e1c52-0000-4000-8000-123456789abc"
	if got := accountCode("claude", id); got != "190543" {
		t.Errorf("code = %s", got)
	}
	if accountCode("claude", strings.ToUpper(id)+" ") != accountCode("claude", id) {
		t.Error("the code depends on how the ID is written")
	}
	if got := accountCode("claude", id, "Owner@example.com "); got != accountCode("claude", id, "owner@example.com") || got == accountCode("claude", id) {
		t.Errorf("code with an address = %s", got)
	}
	if accountCode("openai", id) == accountCode("claude", id) {
		t.Error("two providers share a code")
	}
}

func TestPlanNames(t *testing.T) {
	for _, tc := range [][3]string{
		{"max", "max_20x", "Ultra"}, {"max", "max_5x", "Max 5x"}, {"max", "", "Max"}, {"pro", "", "Pro"}, {"", "", ""},
	} {
		if got := (claudeAuth{SubscriptionType: tc[0], PlanTier: tc[1]}).plan(); got != tc[2] {
			t.Errorf("plan(%q, %q) = %q, want %q", tc[0], tc[1], got, tc[2])
		}
	}
}

func TestIdentityNeedsBothParts(t *testing.T) {
	for _, a := range []claudeAuth{
		{LoggedIn: true, Email: "owner@example.com"}, {LoggedIn: true, OrgID: "org-a"}, {Email: "owner@example.com", OrgID: "org-a"}, {},
	} {
		if id, err := a.identity(); err == nil {
			t.Errorf("%+v gave %+v", a, id)
		}
	}
}

func TestOlder(t *testing.T) {
	for _, tc := range []struct {
		version, than string
		want          bool
	}{
		{"2.1.358 (Claude Code)", "2.1.358", false}, {"2.1.99 (Claude Code)", "2.1.358", true}, {"2.2.0", "2.1.358", false},
		{"3.0.1", "2.1.358", false}, {"codex-cli 0.153.4", "0.154.0", true}, {"codex-cli 0.179.0", "0.154.0", false}, {"unknown", "2.1.358", false},
	} {
		if got := older(tc.version, tc.than); got != tc.want {
			t.Errorf("older(%q, %q) = %v", tc.version, tc.than, got)
		}
	}
}

func TestReportJSON(t *testing.T) {
	banked := int64(0)
	b, _ := json.Marshal(Report{
		V: 1, Provider: "openai", Account: "a3f91c", Email: "work@example.com", Plan: "Pro", Computer: "macbook",
		Weekly: Window{0, 1798729200}, BankedResets: &banked,
	})
	want := `{"v":1,"provider":"openai","account":"a3f91c","email":"work@example.com","plan":"Pro","computer":"macbook",` +
		`"weekly":{"used_percentage":0,"resets_at":1798729200},"banked_resets":0}`
	if string(b) != want {
		t.Errorf("got  %s\nwant %s", b, want)
	}
}

func TestPostAnswers(t *testing.T) {
	t.Parallel()
	for status, want := range map[int]string{
		204: "", 400: "could not read", 401: "new device key", 409: "already shows four", 422: "another reset time", 500: "unexpected", 200: "unexpected",
		502: "does not reach the panel", 503: "at the moment",
	} {
		srv := httptest.NewServer(proving(func(w http.ResponseWriter, r *http.Request) {
			if r.Header.Get("Authorization") != "Bearer k" || r.URL.Path != "/api/v1/usage" || r.Method != "POST" {
				t.Errorf("wrong request: %s %s", r.Method, r.URL.Path)
			}
			w.WriteHeader(status)
		}))
		err := post(context.Background(), config{Panel: srv.URL + "/", Key: "k", Computer: "c"}, Report{})
		srv.Close()
		if (err == nil) != (want == "") || err != nil && !strings.Contains(err.Error(), want) {
			t.Errorf("%d: got %v, want %q", status, err, want)
		}
		if later := errors.As(err, new(notReached)); later != (status == 502 || status == 503) {
			t.Errorf("%d: is it worth another try? %v", status, later)
		}
	}
}

// The panel must understand every field that the reporter can send.
func TestCompleteReport(t *testing.T) {
	n := int64(2)
	w := &Window{45, claudeReset}
	r := Report{
		Provider: "openai", Account: "c93d1e", Email: "work@example.com", Plan: "Pro 200",
		Weekly: *w, FiveHour: w, BankedResets: &n, Live: true, Fable: w, Test: true,
	}
	for i, v := 0, reflect.ValueOf(r); i < v.NumField(); i++ {
		if name := v.Type().Field(i).Name; v.Field(i).IsZero() && name != "V" && name != "Computer" { // post adds these two
			t.Errorf("this test has no %s", name)
		}
	}
	panel := httptest.NewServer(standin.Handler("k", io.Discard))
	defer panel.Close()
	if err := post(context.Background(), config{Panel: panel.URL, Key: "k", Computer: "laptop"}, r); err != nil {
		t.Error(err)
	}
}

func TestConfig(t *testing.T) {
	a := app{home: t.TempDir()}
	for content, want := range map[string]string{
		`{"panel":"http://tokentanks.local","key":"k","computer":"c"}`:          "http://tokentanks.local",
		`{"panel":"192.168.1.50","key":"k","computer":"c"}`:                     "http://192.168.1.50",
		`{"panel":"192.168.1.50:8787","key":"k","computer":"c"}`:                "http://192.168.1.50:8787",
		"\ufeff" + `{"panel":"http://127.0.0.1:8787","key":"k","computer":"c"}`: "http://127.0.0.1:8787",
		`{"panel":"http://x","key":"k"}`:                                        "needs",
		`{"panel":"http://x","key":"k","computer":"c",}`:                        "not valid JSON",
	} {
		os.WriteFile(filepath.Join(a.home, "config.json"), []byte(content), 0o600)
		c, err := a.config()
		if err == nil && c.Panel != want || err != nil && !strings.Contains(err.Error(), want) {
			t.Errorf("%s gave %q, %v", content, c.Panel, err)
		}
	}
	if err := a.writable(); err != nil {
		t.Error(err)
	}
	if files, _ := os.ReadDir(a.stateDir()); len(files) != 0 {
		t.Errorf("left behind: %v", files)
	}
	os.RemoveAll(a.stateDir())
	os.WriteFile(a.stateDir(), nil, 0o600) // a file where the folder should be
	if a.writable() == nil {
		t.Error("a state folder that cannot be used is not noticed")
	}
	if _, err := a.lock("poll.lock"); err == nil || err == errRunning {
		t.Errorf("a state folder that cannot be used looks like another round: %v", err)
	}
}

func TestPostNeverFollowsRedirects(t *testing.T) {
	t.Parallel()
	leaked := false
	other := httptest.NewServer(http.HandlerFunc(func(http.ResponseWriter, *http.Request) { leaked = true }))
	defer other.Close()
	srv := httptest.NewServer(proving(http.RedirectHandler(other.URL, http.StatusTemporaryRedirect).ServeHTTP))
	defer srv.Close()
	if err := post(context.Background(), config{Panel: srv.URL, Key: "k"}, Report{}); err == nil || leaked {
		t.Errorf("err = %v, other host contacted: %v", err, leaked)
	}
}

func TestPostGivesUp(t *testing.T) {
	t.Parallel()
	silent, err := net.Listen("tcp", "127.0.0.1:0") // takes the connection and never answers
	if err != nil {
		t.Fatal(err)
	}
	defer silent.Close()
	start := time.Now()
	err = post(context.Background(), config{Panel: "http://" + silent.Addr().String(), Key: "k"}, Report{})
	if took := time.Since(start); err == nil || took < sendTimeout-100*time.Millisecond || took > sendTimeout+late {
		t.Errorf("err = %v after %v", err, took)
	}
}
