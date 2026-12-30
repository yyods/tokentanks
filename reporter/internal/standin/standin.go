// Package standin checks reports as PRD 7.3 describes them. It stores nothing and applies no merge
// rules: those exist once, in the firmware.
package standin

import (
	"bytes"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"regexp"
	"time"
)

type window struct {
	Used     *float64 `json:"used_percentage"`
	ResetsAt *int64   `json:"resets_at"`
}

type report struct {
	V            int      `json:"v"`
	Provider     string   `json:"provider"`
	Account      string   `json:"account"`
	Email        string   `json:"email"`
	Plan         string   `json:"plan"`
	Computer     string   `json:"computer"`
	Weekly       *window  `json:"weekly"`
	FiveHour     *window  `json:"five_hour"`
	BankedResets *float64 `json:"banked_resets"`
	Live         bool     `json:"live"`
	Fable        *window  `json:"fable"`
	Test         bool     `json:"test"`
}

func (w *window) ok() bool {
	return w.Used != nil && w.ResetsAt != nil && *w.Used >= 0 && *w.Used <= 100 && *w.ResetsAt > 1e9 && *w.ResetsAt < 1e11
}

func (r report) ok() bool {
	return r.V == 1 && (r.Provider == "claude" || r.Provider == "openai") && r.Account != "" && r.Computer != "" &&
		r.Weekly != nil && r.Weekly.ok() && (r.FiveHour == nil || r.FiveHour.ok()) && (r.Fable == nil || r.Fable.ok())
}

// hello is what a reporter says every minute (PRD 7.6).
type hello struct {
	V        int        `json:"v"`
	Computer string     `json:"computer"`
	Logins   []struct { // only a server says this
		Account string `json:"account"`
		Until   int64  `json:"until"`
	} `json:"logins"`
}

func (h hello) ok() bool {
	for _, l := range h.Logins {
		if l.Account == "" || l.Until < 1e9 || l.Until > 1e11 {
			return false
		}
	}
	return h.V == 1 && h.Computer != ""
}

var riddle = regexp.MustCompile(`^[0-9a-f]{32,64}$`)

// Handler answers like the panel and prints everything that arrives to out.
func Handler(key string, out io.Writer) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("POST /api/v1/proof", func(w http.ResponseWriter, req *http.Request) {
		var ask struct {
			V      int    `json:"v"`
			Riddle string `json:"riddle"`
		}
		strict := json.NewDecoder(io.LimitReader(req.Body, 8192))
		strict.DisallowUnknownFields()
		if strict.Decode(&ask) != nil || ask.V != 1 || !riddle.MatchString(ask.Riddle) || len(req.Header["Authorization"]) > 0 { // that would give the key away
			w.WriteHeader(http.StatusBadRequest)
			return
		}
		sum := hmac.New(sha256.New, []byte(key))
		io.WriteString(sum, ask.Riddle)
		fmt.Fprintf(w, `{"proof":"%x"}`, sum.Sum(nil))
	})
	serve := func(path string, good func(*json.Decoder) bool) {
		mux.HandleFunc("POST "+path, func(w http.ResponseWriter, req *http.Request) {
			body, _ := io.ReadAll(io.LimitReader(req.Body, 8192))
			strict := json.NewDecoder(bytes.NewReader(body))
			strict.DisallowUnknownFields() // anything that R-3 does not list must show up here
			status := http.StatusNoContent
			if req.Header.Get("Authorization") != "Bearer "+key {
				status = http.StatusUnauthorized
			} else if !good(strict) {
				status = http.StatusBadRequest
			}
			fmt.Fprintf(out, "%s  %d  %s\n", time.Now().Format("15:04:05.000"), status, bytes.TrimSpace(body))
			w.WriteHeader(status)
		})
	}
	serve("/api/v1/usage", func(strict *json.Decoder) bool {
		var r report
		return strict.Decode(&r) == nil && r.ok()
	})
	serve("/api/v1/computer", func(strict *json.Decoder) bool {
		var h hello
		return strict.Decode(&h) == nil && h.ok()
	})
	return mux
}
