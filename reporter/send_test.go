package main

import (
	"errors"
	"math/rand/v2"
	"testing"
)

// Claude Code names account b. Whose are the numbers of a reply? That depends on what this computer knows about
// b, on what /usage says about the login in use, and on how many other accounts have the time of the reply:
// none, only a, or a and a2. Account c always has another time. A plus: b's time is remembered.
func TestMatch(t *testing.T) {
	const ofReply, ofB, ofC, unknown = int64(1798660800), int64(1798400000), int64(1798500000), int64(1798600000)
	const notAsked, fails = int64(-1), int64(-2)
	for _, tc := range []struct {
		name  string
		b     int64 // the time that is known for b, 0: b is new on this computer
		usage int64
		want  [3]string
	}{
		{"b's own numbers", ofReply, notAsked, [3]string{"b", "b", "b"}},
		{"b has another time: an old login in that terminal, or a wrong name", ofB, notAsked, [3]string{"", "a", ""}},
		{"b is new, and /usage fails", 0, fails, [3]string{"", "", ""}},
		{"b is new, and these are the numbers of the login in use", 0, ofReply, [3]string{"b+", "", ""}},
		{"b is new, but the login in use has c's time: a wrong name", 0, ofC, [3]string{"", "a", ""}},
		{"b is new and in use, but the numbers come from another login", 0, unknown, [3]string{"+", "a+", "+"}},
	} {
		for others, want := range tc.want {
			for _, later := range []int64{0, 3*7*24*3600 - 60} { // the same times of the week, three weeks later and a minute off
				var accounts []known
				know := func(code string, resets int64) {
					accounts = append(accounts, known{Identity: Identity{Account: code}, reading: reading{Weekly: Window{10, resets}}})
				}
				for _, code := range []string{"a", "a2"}[:others] {
					know(code, ofReply)
				}
				if tc.b != 0 {
					know("b", tc.b)
				}
				know("c", ofC)
				asked := false
				who, learned, err := match(Identity{Account: "b"}, Window{10, ofReply + later}, accounts, func() (Window, error) {
					if asked = true; tc.usage == fails {
						return Window{}, errors.New("no answer")
					}
					return Window{20, tc.usage + later}, nil
				})
				got := who.Account
				if learned != nil {
					got += "+"
					for _, k := range accounts {
						if sameTimeOfWeek(k.Weekly.ResetsAt, learned.ResetsAt) {
							t.Errorf("%s, %d others: %s's time is remembered for b", tc.name, others, k.Account)
						}
					}
				}
				if got != want || (err == nil) != (who.Account != "") || asked != (tc.usage != notAsked) {
					t.Errorf("%s, %d others: got %q, want %q, asked %v, error %v", tc.name, others, got, want, asked, err)
				}
			}
		}
	}
}

// Accounts, logins and terminals go through thousands of random lives here, and the test always knows whose
// numbers it shows. Only one mix-up may happen: when Claude Code gives a wrong name, and neither this name nor the
// time of the week has been seen on this computer before. No program on this computer could notice that. As soon as
// the names are right again, deleting what check names must repair everything.
func TestMatchInManyLives(t *testing.T) {
	r := rand.New(rand.NewPCG(1, 2))
	const start, hour, week = 1798660800, 3600, 7 * 24 * 3600
	count := map[string]int{}
	for life := range 5000 {
		reliable := life%2 == 0 // Claude Code always gives the right name
		names := []string{"a", "b", "c", "d"}[:2+r.IntN(3)]
		now := int64(0) // weeks since the start
		windowOf := func(account int) Window {
			return Window{float64(r.IntN(100)), start + now*week + int64(account)*10*hour + r.Int64N(121) - 60}
		}
		inUse := r.IntN(len(names))
		named := inUse
		login := func() {
			before := inUse
			inUse = r.IntN(len(names))
			named = inUse
			if !reliable && r.IntN(3) == 0 {
				named = before // this happens after some logins, and it can last for days
			}
		}
		terminals := []int{inUse}
		learned := map[string]int{} // whose time this computer has learned for a name
		accounts := func() (list []known) {
			for name, whose := range learned {
				list = append(list, known{Identity: Identity{Account: name}, reading: reading{Weekly: windowOf(whose)}})
			}
			return list
		}
		rightName := true // when the numbers were read
		learn := func(name string, w Window) {
			whose := int(w.ResetsAt-start+hour) % week / (10 * hour)
			switch before, ok := learned[name]; {
			case ok && before != whose:
				t.Fatalf("life %d: %s suddenly has another time", life, name)
			case !ok && rightName && name != names[whose]:
				t.Fatalf("life %d: %s gets the time of %s, although the name is right", life, name, names[whose])
			}
			learned[name] = whose
			for other, before := range learned {
				if other != name && before == whose {
					t.Fatalf("life %d: %s and %s are both remembered with the time of %s", life, name, other, names[whose])
				}
			}
		}
		for range 60 {
			action := r.IntN(8)
			round := action == 3 || action == 4 // of poll. It asks for the login in use
			owner := inUse
			switch {
			case action == 0:
				login()
				continue
			case action == 1:
				terminals = append(terminals, inUse)
				continue
			case action == 2:
				now++
				continue
			case !round: // a reply in one of the terminals
				owner = terminals[r.IntN(len(terminals))]
			}
			signedIn, numbers, answered := names[named], windowOf(owner), true
			rightName = named == inUse
			who, new, err := match(Identity{Account: signedIn}, numbers, accounts(), func() (Window, error) {
				if round {
					return numbers, nil
				}
				usage := windowOf(inUse)
				switch r.IntN(8) {
				case 0:
					answered = false
					return Window{}, errors.New("no answer")
				case 1: // somebody signs in at this moment
					if login(); names[named] != signedIn {
						answered = false
						return Window{}, errors.New("the account changed in the meantime")
					}
				}
				return usage, nil
			})
			whose, isKnown := learned[signedIn]
			if new != nil {
				learn(signedIn, *new)
			}
			if err != nil {
				count["not sent"]++
				if reliable && answered && (round || isKnown && whose == owner) {
					t.Fatalf("life %d: the numbers of %s are not sent, although all is well: %v", life, names[owner], err)
				}
				continue
			}
			learn(who.Account, numbers) // as send and poll do
			if who.Account == names[owner] {
				count["right"]++
			} else if count["wrong"]++; reliable {
				t.Fatalf("life %d: the numbers of %s are sent for %s", life, names[owner], who.Account)
			}
		}
		rightName = true
		for _, account := range r.Perm(len(names)) {
			signedIn, numbers := Identity{Account: names[account]}, windowOf(account)
			for _, k := range contradicting(signedIn, numbers, accounts()) {
				if names[learned[k.Account]] == k.Account {
					t.Fatalf("life %d: check wants the file of %s deleted, which is right", life, k.Account)
				}
				delete(learned, k.Account)
			}
			who, _, err := match(signedIn, numbers, accounts(), func() (Window, error) { return numbers, nil })
			if err != nil || who != signedIn {
				t.Fatalf("life %d, after doing what check says: the numbers of %s are sent for %q, %v", life, names[account], who.Account, err)
			}
			learn(who.Account, numbers)
		}
	}
	if count["right"] < 100000 || count["not sent"] < 10000 || count["wrong"] < 1000 {
		t.Errorf("these lives are too dull: %v", count)
	}
}
