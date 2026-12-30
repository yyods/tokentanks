package main

import (
	"encoding/binary"
	"encoding/xml"
	"strings"
	"testing"
	"unicode/utf16"
)

// The Task Scheduler itself is tried on a real computer. It takes only UTF-16, and a path can have any letter.
func TestTaskFile(t *testing.T) {
	b := taskFile(`C:\Users\สมชาย & Co\.tokentanks\tokentanks-reporter.exe`)
	units := make([]uint16, len(b)/2)
	for i := range units {
		units[i] = binary.LittleEndian.Uint16(b[2*i:])
	}
	text, ok := strings.CutPrefix(string(utf16.Decode(units)), "\ufeff")
	if !ok {
		t.Error("it does not say that it is UTF-16")
	}
	var there struct {
		Actions struct {
			Exec struct{ Command, Arguments, WorkingDirectory string }
		}
	}
	text = strings.Replace(text, `encoding="UTF-16"`, "", 1) // Go reads only UTF-8
	if err := xml.Unmarshal([]byte(text), &there); err != nil {
		t.Fatal(err)
	}
	if e := there.Actions.Exec; e.Command != `C:\Users\สมชาย & Co\.tokentanks\tokentanks-reporter.exe` || e.Arguments != "run" || e.WorkingDirectory != `C:\Users\สมชาย & Co\.tokentanks` {
		t.Errorf("%+v", e)
	}
}
