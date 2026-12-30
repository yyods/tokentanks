package main

import (
	"fmt"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"sync"
	"testing"
	"time"
)

// Until when the logins of a server last (U-13).
func TestEndings(t *testing.T) {
	t.Parallel()
	a := app{home: t.TempDir()}
	step := 0
	are := func(want ...ending) {
		t.Helper()
		step++
		if got := (app{home: a.home}).endings(); len(got) != len(want) || len(want) > 0 && !reflect.DeepEqual(got, want) {
			t.Errorf("step %d: %v, not %v", step, got, want)
		}
	}
	added := func(name string) (dir string) { // nobody has read it yet
		t.Helper()
		dir = filepath.Join(a.loginDir(), name)
		if err := os.MkdirAll(dir, 0o700); err != nil {
			t.Fatal(err)
		}
		return dir
	}
	are()
	a.noteEnding("", ending{Until: 70}) // nobody has ever signed in there
	are()
	a.noteEnding("", ending{"x", 100})
	are(ending{"x", 100})
	y := added("1")
	are(ending{"x", 100})
	a.noteEnding(y, ending{"y", 50})
	are(ending{"y", 50}, ending{"x", 100})

	second := added("2")
	a.noteEnding(second, ending{"x", 0}) // perhaps it never ends
	are(ending{"y", 50})
	a.noteEnding(second, ending{"x", 200})
	are(ending{"y", 50}, ending{"x", 200})
	a.noteEnding(second, ending{"x", 80})
	are(ending{"y", 50}, ending{"x", 100})
	a.noteEnding(second, ending{"x", 0})
	are(ending{"y", 50})
	a.noteEnding("", ending{"x", 0})
	a.noteEnding(second, ending{"x", 200})
	are(ending{"y", 50})
	a.noteEnding("", ending{"x", 100})
	os.RemoveAll(second)
	are(ending{"y", 50}, ending{"x", 100})
	a.noteEnding(second, ending{"x", 300}) // the reading took longer than the login was there
	are(ending{"y", 50}, ending{"x", 100})

	a.noteEnding("", ending{Until: 90}) // somebody has signed out
	are(ending{"y", 50}, ending{"x", 90})
	a.noteEnding("", ending{Until: 95}) // still so
	a.noteEnding(y, ending{Until: 60})
	are(ending{"y", 50}, ending{"x", 90})
	a.noteEnding("", ending{"z", 300}) // and in to another account. The one from before still has no login
	are(ending{"y", 50}, ending{"x", 90}, ending{"z", 300})
	a.noteEnding("", ending{"z", 0})
	are(ending{"y", 50}, ending{"x", 90})
	a.noteEnding("", ending{Until: 95})
	are(ending{"y", 50}, ending{"x", 90}, ending{"z", 95})
	third := added("3")
	a.noteEnding(third, ending{Until: 40}) // nobody has signed in there yet
	are(ending{"y", 50}, ending{"x", 90}, ending{"z", 95})
	a.noteEnding("", ending{"x", 500}) // back to the first one
	are(ending{"y", 50}, ending{"z", 95}, ending{"x", 500})
	a.noteEnding(y, ending{"y", 0})
	a.noteEnding(third, ending{"z", 600}) // it has a login elsewhere
	are(ending{"x", 500}, ending{"z", 600})

	// Somebody has signed in again, but there are no numbers yet
	const day = 24 * 60 * 60
	a.noteRenewal("", ending{"x", 500 + day})
	a.noteRenewal("", ending{"x", 0})
	a.noteRenewal("", ending{"z", 500 + 9*day}) // that can be the wrong name
	a.noteRenewal(second, ending{"x", 500 + 9*day})
	are(ending{"x", 500}, ending{"z", 600})
	a.noteRenewal("", ending{"x", 501 + day})
	are(ending{"z", 600})
	a.noteRenewal("", ending{"x", 501 + 9*day})
	are(ending{"z", 600})
	begin := time.Now().Unix()
	a.noteEnding("", ending{"v", 700}) // the numbers say that it was another account, so the first one has no login now
	list := a.endings()
	if len(list) != 3 || list[1] != (ending{"v", 700}) || list[2].Account != "x" || list[2].Until < begin || list[2].Until > time.Now().Unix() {
		t.Errorf("another account in place of one without a known day: %v", list)
	}
	a.noteEnding("", ending{"x", 0}) // perhaps it never ends
	are(ending{"z", 600}, ending{"v", 700})

	var nine []string
	for i := range 9 {
		nine = append(nine, added(fmt.Sprint("n", i)))
	}
	for round := range 20 { // all at the same time
		var all sync.WaitGroup
		for i, dir := range nine {
			all.Go(func() { a.noteEnding(dir, ending{filepath.Base(dir), int64(1000*(20-round) + i)}) })
		}
		all.Wait()
		for i, dir := range nine {
			if got := a.endingOf()[filepath.Base(dir)].Until; got != int64(1000*(20-round)+i) {
				t.Fatalf("all at once: in round %d, the day of %s got lost: %d", round, dir, got)
			}
		}
	}
	for i, dir := range nine {
		a.noteEnding(dir, ending{filepath.Base(dir), int64(20 - i)})
	}
	list = a.endings()
	if len(list) != mostEndings || list[0] != (ending{"n8", 12}) || list[7] != (ending{"n1", 19}) {
		t.Errorf("many: %v", list)
	}
	if b, _ := os.ReadFile(filepath.Join(a.stateDir(), endingsFile)); len(b) > 750 {
		t.Errorf("logins that are gone are still in the file: %s", b)
	}
	os.WriteFile(filepath.Join(a.stateDir(), endingsFile), []byte("[1,2"), 0o600)
	are()
}

// in is a time that many days from now, as Claude Code writes it, and from when on the panel has to count with the end.
func in(days float64) (text string, until int64) {
	at := time.Now().Add(time.Duration(days * 24 * float64(time.Hour))).UTC().Truncate(time.Second)
	return at.Format("2006-01-02T15:04:05.000Z"), at.Add(-endsEarly).Unix()
}

func (c *computer) hearsEndings(why string, want ...ending) {
	c.t.Helper()
	var got []ending
	for end := time.Now().Add(20 * time.Second); time.Now().Before(end); time.Sleep(20 * time.Millisecond) {
		if q := c.last.Load(); q != nil {
			if got = q.Logins; len(got) == len(want) && (len(want) == 0 || reflect.DeepEqual(got, want)) {
				return
			}
		}
	}
	c.t.Errorf("%s: the panel heard %v, not %v", why, got, want)
}

// What the panel hears about the logins of a server, until the user has signed in again there.
func TestEndingsOnThePanel(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	var untilSoon, untilLater, untilOther int64
	c.lasts, untilSoon = in(4.5)
	usual := c.signIn("owner@example.com", "org-a", claudeReset)
	c.lasts, untilOther = in(20)
	_, second := c.signInThere("work", "second@example.com", "org-b", claudeReset+90000)
	c.called("TEST_LOOKS=100ms")
	p := c.calls()
	c.hearsEndings("after the first round", ending{usual, untilSoon}, ending{second, untilOther})

	// Another login to the same account. The one that lasts longest counts, also when the first one has ended
	c.lasts, untilLater = in(28)
	c.signInThere("spare", "owner@example.com", "org-a", claudeReset)
	c.poll()
	c.hearsEndings("a second login", ending{second, untilOther}, ending{usual, untilLater})
	c.write("claude.json", `{"loggedIn":false,"authMethod":"none"}`)
	c.poll()
	c.hearsEndings("after the end of the first one", ending{second, untilOther}, ending{usual, untilLater})

	// A connection that breaks forgets nothing
	c.last.Store(nil)
	p.in.Close()
	p.hasEnded(t, "the panel has hung up")
	c.calls()
	c.hearsEndings("in the next connection", ending{second, untilOther}, ending{usual, untilLater})
}

// What a round notes.
func TestEndingsOfARound(t *testing.T) {
	t.Parallel()
	c := newComputer(t)
	const now = -1 // the time of the round
	var begin int64
	are := func(why string, want ...ending) { // in any order, because two can end in the same second
		t.Helper()
		got := (app{home: c.home}).endings()
		right := len(got) == len(want)
		for _, w := range want {
			right = right && slices.ContainsFunc(got, func(e ending) bool {
				return e == w || e.Account == w.Account && w.Until == now && e.Until >= begin && e.Until <= time.Now().Unix()
			})
		}
		if !right {
			t.Errorf("%s: %v, not %v", why, got, want)
		}
	}
	noted := func(account string) ending {
		list := (app{home: c.home}).endings()
		return list[slices.IndexFunc(list, func(e ending) bool { return e.Account == account })]
	}
	round := func(numbers bool) {
		if !numbers {
			c.write("usage.json", `{"type":"result","result":"Please run /login"}`)
		}
		begin = time.Now().Unix()
		c.poll()
	}
	text, first := in(20)
	c.lasts = text
	usual := c.signIn("owner@example.com", "org-a", claudeReset)
	round(true)
	are("a good round", ending{usual, first})

	// Without numbers, only a much later day says something: somebody has signed in again there. But perhaps it was to another
	// account, so its day has to wait
	c.lasts, _ = in(3)
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(false)
	are("no numbers, and an earlier day", ending{usual, first})
	text, later := in(25)
	c.lasts = text
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(false)
	are("no numbers, and a later day")
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(true)
	are("the numbers have come", ending{usual, later})
	c.write("claude.json", `{"loggedIn":false,"authMethod":"none"}`)
	round(true)
	are("signed out", ending{usual, now})
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(false)
	are("signed in again, and no numbers")
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(true)

	// The usual login can name the account from before, while its numbers are those of another one. The first one has no login then
	third := c.signIn("third@example.com", "org-c", claudeReset+90000)
	round(true)
	are("another account", ending{usual, now}, ending{third, later})
	gone := noted(usual)
	c.signIn("owner@example.com", "org-a", claudeReset+90000)
	round(true)
	are("only the name of the first one", gone, ending{third, later})

	c.write("claude.json", `{"loggedIn":true,"email":"third@example.com","orgId":"org-c"}`) // an older Claude Code
	round(true)
	are("no day", gone)
	c.signIn("third@example.com", "org-c", claudeReset+90000)
	round(true)
	are("the day is back", gone, ending{third, later})
	c.write("claude.json", `{"loggedIn":false,"authMethod":"none"}`)
	round(true)
	are("signed out there, too", gone, ending{third, now})
	gone3 := noted(third)
	time.Sleep(1100 * time.Millisecond)
	round(true)
	are("still signed out", gone, gone3)
	c.signIn("owner@example.com", "org-a", claudeReset)
	round(true)
	are("the first one is back", gone3, ending{usual, later})
	c.nothingPrivate()
}
