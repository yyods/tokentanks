package main

import (
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"time"
)

// launchd starts the reporter when the user signs in at the Mac's screen, and again whenever it has ended. It does that
// through Apple's osascript: since macOS 15, a program that launchd itself starts needs a permission to reach the panel, and
// for one like this macOS usually does not even ask. One that osascript starts gets through. (Others have measured that on
// macOS 15.7, 26.3 and 27.0. Apple does not document it.) In the list of login items, the user sees "osascript".
const (
	jobLabel = "local.tokentanks.reporter"
	agent    = `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key>
	<string>` + jobLabel + `</string>
	<key>ProgramArguments</key>
	<array>
		<string>/usr/bin/osascript</string>
		<string>-l</string>
		<string>JavaScript</string>
		<string>-e</string>
		<string>ObjC.import("stdlib"); $.system("cd ~/.tokentanks; exec ~/.tokentanks/tokentanks-reporter run")</string>
	</array>
	<key>KeepAlive</key>
	<true/>
</dict>
</plist>
`
)

func installJob(string) error {
	path, err := agentFile()
	if err != nil {
		return err
	}
	launchctl("bootout", me()+"/"+jobLabel) // an earlier one. When there is none, this fails, and that does no harm
	os.MkdirAll(filepath.Dir(path), 0o755)
	if err := os.WriteFile(path, []byte(agent), 0o644); err != nil {
		return errors.New("cannot write to " + inHome(filepath.Dir(path)))
	}
	launchctl("enable", me()+"/"+jobLabel) // in case somebody has switched it off
	// Until the earlier one has ended, which takes up to 5 seconds, launchd does not take the new one
	for i := 0; ; i++ {
		if err = launchctl("bootstrap", me(), path); err == nil || i == 15 {
			return err
		}
		time.Sleep(time.Second)
	}
}

func noJob() bool { return false }

func removeJob() error {
	launchctl("bootout", me()+"/"+jobLabel)
	path, err := agentFile()
	if err == nil {
		err = os.Remove(path)
	}
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	return err
}

func agentFile() (string, error) {
	home, err := os.UserHomeDir()
	return filepath.Join(home, "Library", "LaunchAgents", jobLabel+".plist"), err
}

func me() string { return fmt.Sprintf("gui/%d", os.Getuid()) }

func launchctl(args ...string) error {
	if out, err := exec.Command("/bin/launchctl", args...).CombinedOutput(); err != nil {
		return failure{fmt.Errorf("launchd does not do it (%s). Sign in at the screen of this Mac and try again", args[0]), firstLine(out)}
	}
	return nil
}

// Only a Linux computer can be a server
func stayOn() (changed bool, err error) { return false, errors.ErrUnsupported }
func stayOff() error                    { return nil }

// For a person: when the reporter in the background does not reach the panel, when it does not even start, and in the end
const (
	blocked     = "Look in System Settings > Privacy & Security > Local Network. If osascript or tokentanks-reporter is there, switch it on"
	notStarted  = "Look in System Settings > General > Login Items & Extensions. macOS calls the reporter osascript there, and it must be on"
	goodToKnow  = "macOS calls it osascript. If it ever asks whether osascript may open a folder, choose \"Don't Allow\".\n"
	otherApp    = ". If this is not Apple's own Terminal, do it there: macOS lets other apps reach the panel only with a permission"
	aboutLogins = "You can delete it. If you have signed in to more accounts there, their logins are in your keychain: in the app Keychain Access, " +
		"their entries begin with \"Claude Code\"."
)
