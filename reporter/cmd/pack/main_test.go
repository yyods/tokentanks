package main

import (
	"bytes"
	"compress/flate"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"math/rand/v2"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

var names = []string{"windows-amd64", "darwin-arm64", "darwin-amd64", "linux-amd64"}

// dist makes a folder with a file for each system, as tools/build_reporter.ps1 does.
func dist(t *testing.T, programs ...[]byte) (dir string) {
	dir = t.TempDir()
	for i, program := range programs {
		name := "tokentanks-reporter-" + names[i]
		if i == 0 {
			name += ".exe"
		}
		if err := os.WriteFile(filepath.Join(dir, name), program, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	return dir
}

// chance gives bytes that nothing can make smaller.
func chance(n int) []byte {
	b := make([]byte, n)
	rand.NewChaCha8([32]byte{}).Read(b)
	return b
}

// filling gives a program that has exactly this many bytes when it is packed.
func filling(t *testing.T, size int) []byte {
	program := chance(size)
	for range 10 {
		var b bytes.Buffer
		w, _ := flate.NewWriter(&b, flate.BestCompression)
		w.Write(program)
		w.Close()
		if b.Len() == size {
			return program
		}
		program = chance(len(program) + size - b.Len())
	}
	t.Fatalf("no program has %d bytes when it is packed", size)
	return nil
}

func TestPack(t *testing.T) {
	programs := [][]byte{bytes.Repeat([]byte("The same again. "), 50_000), filling(t, 2*block), {}, chance(100_000)}
	dir := dist(t, programs...)
	var out strings.Builder
	file, err := pack(dir, "0.1.0+a96e93d", &out)
	if err != nil {
		t.Fatal(err)
	}

	// From here on, everything is as in firmware/main/programs.c.
	text, rest, _ := bytes.Cut(file[:block], []byte{0})
	if len(bytes.Trim(rest, "\x00")) > 0 {
		t.Errorf("the list ends with %q", rest)
	}
	var l list
	if err := json.Unmarshal(text, &l); err != nil || len(l.Systems) != len(names) {
		t.Fatalf("%v in %s", err, text)
	}
	end := block
	var entries []string
	for i, p := range l.Systems {
		entries = append(entries, fmt.Sprintf(`{"system":"%s","at":%d,"packed":%d,"size":%d,"sha256":"%s"}`, p.System, p.At, p.Packed, p.Size, p.SHA256))
		if p.System != names[i] || p.At%block != 0 || p.At < end || p.At >= end+block || len(bytes.Trim(file[end:p.At], "\x00")) > 0 {
			t.Fatalf("%s begins at %d, after %d", p.System, p.At, end)
		}
		end = p.At + p.Packed
		in := bytes.NewReader(file[p.At:end])
		program, err := io.ReadAll(flate.NewReader(in))
		if err != nil || in.Len() > 0 || len(program) != p.Size || !bytes.Equal(program, programs[i]) {
			t.Errorf("%s: %d bytes came out, and %d are left: %v", p.System, len(program), in.Len(), err)
		}
		if sum := sha256.Sum256(programs[i]); p.SHA256 != hex.EncodeToString(sum[:]) {
			t.Errorf("%s: wrong checksum %s", p.System, p.SHA256)
		}
		if !strings.Contains(out.String(), fmt.Sprintf("%-14s %9d bytes, packed %9d\n", p.System, p.Size, p.Packed)) {
			t.Errorf("%s is missing in\n%s", p.System, &out)
		}
	}
	if end != len(file) || !strings.Contains(out.String(), fmt.Sprint(end, " bytes, at most 8388608\n")) {
		t.Errorf("the last program ends at %d of %d\n%s", end, len(file), &out)
	}

	if want := `{"version":"0.1.0+a96e93d","systems":[` + strings.Join(entries, ",") + `]}`; string(text) != want { // the panel wants exactly these names
		t.Errorf("got  %s\nwant %s", text, want)
	}

	if again, err := pack(dir, "0.1.0+a96e93d", io.Discard); err != nil || !bytes.Equal(again, file) {
		t.Error("the same programs gave another file", err)
	}
}

func TestPackErrors(t *testing.T) {
	small, large := []byte("program"), chance(2_200_000)
	for _, tc := range []struct{ name, dir, version, want string }{
		{"no version", dist(t, small, small, small, small), "", "-version"},
		{"no program at all", t.TempDir(), "1", "reporter-windows-amd64.exe"},
		{"the last one is missing", dist(t, small, small, small), "1", "reporter-linux-amd64"},
		{"too large", dist(t, large, large, large, large), "1", "too large"},
		{"a list without end", dist(t, small, small, small, small), strings.Repeat("1", block), "too long"},
	} {
		if file, err := pack(tc.dir, tc.version, io.Discard); err == nil || !strings.Contains(err.Error(), tc.want) || file != nil {
			t.Errorf("%s: %v", tc.name, err)
		}
	}
}

// The panel's partition may be full to the last byte.
func TestFullPartition(t *testing.T) {
	const size = 450 * block
	large, last := filling(t, size), filling(t, most-block-3*size)
	if file, err := pack(dist(t, large, large, large, last), "1", io.Discard); err != nil || len(file) != most {
		t.Errorf("%d bytes, %v", len(file), err)
	}
	if _, err := pack(dist(t, large, large, large, append(last, 0)), "1", io.Discard); err == nil {
		t.Error("one byte too much is not noticed")
	}
}
