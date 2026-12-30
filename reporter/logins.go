package main

import (
	"cmp"
	"maps"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"time"
)

// Claude Code knows one account per folder. For each account besides the usual one, there is a folder in here, in which the user
// has signed in with Claude Code itself (PRD 7.6). These folders are for nothing else, so there never was another name in them.
func (a app) loginDir() string { return filepath.Join(a.home, "claude") }

// logins has the folder of each Claude account that this computer is signed in to. The usual one has none here: "".
func (a app) logins() []string {
	list := []string{""}
	folders, _ := os.ReadDir(a.loginDir())
	for _, f := range folders {
		if f.IsDir() {
			list = append(list, filepath.Join(a.loginDir(), f.Name()))
		}
	}
	return list
}

// ---- Until when they last (U-13) ----

// ending says from when on the login of an account can end.
type ending struct {
	Account string `json:"account"`
	Until   int64  `json:"until"` // Unix seconds, 0: not known
}

// endingsFile keeps this, because Claude Code may name neither the account nor the day any more when a login has ended.
const endingsFile = "endings.json"

var endingsLock sync.Mutex // "poll" can run at the same time as a round

const replaced = "-" // before the code of an account, in place of a folder: another one has taken its place in a login

// endingOf has the ending of each login that is there, by the name of its folder. The usual one is called ".". Then those of the
// accounts that had to make way for another one.
func (a app) endingOf() map[string]ending {
	saved, list := map[string]ending{}, map[string]ending{}
	a.load(endingsFile, &saved)
	for name, e := range saved {
		if strings.HasPrefix(name, replaced) {
			list[name] = e
		}
	}
	for _, dir := range a.logins() {
		name := filepath.Base(dir)
		list[name] = saved[name]
	}
	return list
}

// noteEnding keeps the ending of the login in this folder. Without an account, nobody is signed in there any more.
func (a app) noteEnding(dir string, e ending) {
	endingsLock.Lock()
	defer endingsLock.Unlock()
	list, name := a.endingOf(), filepath.Base(dir)
	was := list[name]
	if e.Account == "" {
		e = was.over(e.Until)
	} else if was.Account != "" && was.Account != e.Account {
		list[replaced+was.Account] = was.over(time.Now().Unix())
	}
	if e != was {
		list[name] = e
		a.save(endingsFile, list)
	}
}

// over is what is left of a login that is not there any more at this time.
func (e ending) over(at int64) ending {
	if e.Until == 0 || at < e.Until {
		e.Until = at
	}
	return e
}

// noteRenewal forgets the day of the login in this folder if Claude Code names a much later one for the same account. Then
// somebody has signed in again there. Whose login it is, only its numbers say for certain, and they can be a while in coming.
func (a app) noteRenewal(dir string, e ending) {
	endingsLock.Lock()
	defer endingsLock.Unlock()
	list, name := a.endingOf(), filepath.Base(dir)
	if was := list[name]; was.Account == e.Account && was.Until != 0 && e.Until > was.Until+int64(muchLonger.Seconds()) {
		list[name] = ending{Account: e.Account}
		a.save(endingsFile, list)
	}
}

const mostEndings = 8 // that the panel reads

// endings says for each account from when on it cannot be read here any more. Of several logins to one account, the one that
// lasts longest counts. An account is not in the list if one of them may never end.
func (a app) endings() []ending {
	last := map[string]ending{}
	for _, e := range a.endingOf() {
		if was, ok := last[e.Account]; !ok || e.Until == 0 || was.Until != 0 && e.Until > was.Until {
			last[e.Account] = e
		}
	}
	list := slices.SortedFunc(maps.Values(last), func(a, b ending) int {
		return cmp.Or(cmp.Compare(a.Until, b.Until), cmp.Compare(a.Account, b.Account))
	})
	list = slices.DeleteFunc(list, func(e ending) bool { return e.Account == "" || e.Until == 0 })
	return list[:min(len(list), mostEndings)]
}
