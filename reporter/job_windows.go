package main

import (
	"encoding/binary"
	"encoding/xml"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/user"
	"path/filepath"
	"strings"
	"syscall"
	"unicode/utf16"
)

// The Windows Task Scheduler starts the reporter every minute, but never a second one. So it is there soon after somebody has
// signed in, and comes back if it should ever end. It needs no administrator rights and runs only while this user is
// signed in. Without the other settings, Windows would end it after three days, give it little time, and stop it on
// battery. HideAppWindow is for Windows before 11 24H2, where a window would open. Later versions know from the manifest
// that it needs none (cmd/manifest).
const task = `<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.6" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>Tells the TokenTanks panel how much is left on the AI accounts.</Description>
  </RegistrationInfo>
  <Triggers>
    <TimeTrigger>
      <StartBoundary>2020-01-01T00:00:00</StartBoundary>
      <Repetition>
        <Interval>PT1M</Interval>
      </Repetition>
    </TimeTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>
    <Priority>4</Priority>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>%s</Command>
      <Arguments>run</Arguments>
      <WorkingDirectory>%s</WorkingDirectory>
      <HideAppWindow>true</HideAppWindow>
    </Exec>
  </Actions>
</Task>
`

func installJob(program string) error {
	file := program + ".xml"
	defer os.Remove(file)
	if err := os.WriteFile(file, taskFile(program), 0o600); err != nil {
		return errors.New("cannot write to the settings folder")
	}
	if err := schtasks("/Create", "/F", "/XML", file); err != nil {
		return err
	}
	return schtasks("/Run") // or it would begin within the next minute
}

func noJob() bool { return false }

func removeJob() error {
	if schtasks("/Query") != nil { // there is none
		return nil
	}
	return schtasks("/Delete", "/F")
}

func schtasks(args ...string) error {
	me, err := user.Current()
	if err != nil {
		return err
	}
	// All users of a computer share the names of their tasks
	cmd := exec.Command(system("schtasks.exe"), append(args, "/TN", "TokenTanks-"+me.Uid)...)
	hideWindow(cmd)
	if out, err := cmd.CombinedOutput(); err != nil {
		return failure{fmt.Errorf("the Windows Task Scheduler does not do it (%s)", args[0]), firstLine(out)}
	}
	return nil
}

// taskFile is what schtasks reads. It takes a file for Unicode only if it is UTF-16 and says so in front.
func taskFile(program string) []byte {
	escaped := func(s string) string {
		var b strings.Builder
		xml.EscapeText(&b, []byte(s))
		return b.String()
	}
	b := []byte{0xFF, 0xFE}
	for _, unit := range utf16.Encode([]rune(fmt.Sprintf(task, escaped(program), escaped(filepath.Dir(program))))) {
		b = binary.LittleEndian.AppendUint16(b, unit)
	}
	return b
}

// mayInstall turns down a window that was opened as administrator: a task from there would belong to the administrators, and
// this user could never change it again.
func mayInstall() error {
	const elevationType, elevated = 18, 2
	token, err := syscall.OpenCurrentProcessToken()
	if err != nil {
		return nil
	}
	defer token.Close()
	var kind [4]byte
	var size uint32
	if syscall.GetTokenInformation(token, elevationType, &kind[0], 4, &size) == nil && kind[0] == elevated {
		return errors.New("this window was opened as administrator. Open a normal one, and paste the command there")
	}
	return nil
}

// Only a Linux computer can be a server
func stayOn() (changed bool, err error) { return false, errors.ErrUnsupported }
func stayOff() error                    { return nil }

// For a person: when the reporter in the background does not reach the panel, when it does not even start, and in the end
const (
	blocked     = "Perhaps a firewall on this computer blocks it"
	notStarted  = "Perhaps Windows has blocked it. The app Windows Security tells that under Protection history"
	goodToKnow  = ""
	aboutLogins = "If you do not need the logins in it, you can delete it."
	otherApp    = ""
)
