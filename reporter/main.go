// Command tokentanks-reporter tells the TokenTanks panel how much is left on the AI accounts that are
// used on this computer. Requirements: docs/development/PRD.md, sections 4, 5 and 7.
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"
)

var version = "dev" // set by tools/build_reporter.ps1

const help = `Usage: tokentanks-reporter <command>

  setup <panel> <key> [name]    set up this computer. The panel's settings page has the whole command
  workstation <name> [name]     set up a workstation from here. The first name is what you type after ssh
  server <name> [name]          the same for a server, which the panel then calls by itself, wherever it is
  remove                        undo the setup

  check         show the accounts, plans and limits on this computer; sends nothing
  check -live   the same, and open Claude Code once to try the status line
  test          send a test report and say whether the panel received it
  poll          read the Claude and OpenAI limits once and send them
  run           keep running: poll every 10 minutes
  statusline    run by Claude Code: print the status line, send the limit in the background
  panel         run by the panel's key on a server: join the panel to the reporter there
  version       print the version
`

func main() { os.Exit(run(os.Args[1:], os.Stdin, os.Stdout, os.Stderr)) }

func run(args []string, stdin io.Reader, stdout, stderr io.Writer) int {
	if len(args) == 0 {
		fmt.Fprint(stderr, help)
		return 2
	}
	flags := flag.NewFlagSet(args[0], flag.ContinueOnError)
	flags.SetOutput(stderr)
	home := flags.String("home", "", "folder with config.json, if not the usual one")
	live := flags.Bool("live", false, "check: open Claude Code once")
	pass := flags.Bool("pass", false, "statusline: print the input instead, for another status line that comes after this one")
	if flags.Parse(args[1:]) != nil {
		return 2
	}
	if *home == "" {
		*home = defaultHome()
	} else if abs, err := filepath.Abs(*home); err == nil {
		*home = abs // the background copy starts in another folder
	}
	a := app{home: *home}
	ctx := context.Background()

	switch args[0] {
	case "statusline":
		// Whatever goes wrong here must not disturb Claude Code (R-5).
		defer func() { recover() }()
		if *pass {
			signal.Ignore(syscall.SIGPIPE) // the other one may end without reading, and the report must still go out
			input, _ := io.ReadAll(stdin)
			stdout.Write(input)
			if f, ok := stdout.(*os.File); ok {
				f.Close() // many scripts wait for the end of their input
			}
			stdin, stdout = bytes.NewReader(input), io.Discard
		}
		a.statusline(stdin, stdout, a.startSender)
		return 0
	case "send": // the background half of statusline
		var h handoff
		if json.NewDecoder(stdin).Decode(&h) == nil {
			a.send(ctx, h)
		}
		return 0
	case "setup":
		return a.setup(ctx, flags.Args(), stdin, stdout, stderr)
	case "workstation":
		return a.overThere(ctx, flags.Args(), stdout, stderr, a.setUpWorkstation)
	case "server":
		return a.overThere(ctx, flags.Args(), stdout, stderr, a.setUpServer)
	case "panel":
		return a.panel(stdin, stdout)
	case "remove":
		return a.remove(stdout, stderr)
	case "poll":
		return a.poll(ctx, stdout, stderr)
	case "run":
		return a.run(stdout, stderr)
	case "test":
		return a.test(ctx, stdout, stderr)
	case "check":
		a.check(stdout, *live)
		return 0
	case "version":
		fmt.Fprintln(stdout, version)
		return 0
	}
	fmt.Fprint(stderr, help)
	return 2
}

// testReport is made up and says so. The panel checks and answers it, but stores nothing.
func testReport() Report {
	return Report{
		Provider: "claude", Account: "test", Plan: "Test", Test: true,
		Weekly: Window{UsedPercentage: 45, ResetsAt: time.Now().Add(3 * 24 * time.Hour).Unix()},
	}
}

// test sends such a report.
func (a app) test(ctx context.Context, stdout, stderr io.Writer) int {
	c, err := a.config()
	if err == nil {
		err = a.writable()
	}
	if err == nil {
		err = postFromTerminal(ctx, c, testReport())
	}
	if err != nil {
		fmt.Fprintln(stderr, "The test failed:", err)
		return 1
	}
	fmt.Fprintln(stdout, "The panel received the test report.")
	return 0
}
