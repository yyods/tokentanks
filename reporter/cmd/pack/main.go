// Command pack puts the four programs in dist into one file, dist/programs.bin, for the partition from which the panel hands
// them out. firmware/main/programs.c reads it. tools/build_reporter.ps1 builds the programs and then calls this.
package main

import (
	"bytes"
	"compress/flate"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"strings"
)

const (
	block = 4096    // the list takes the first one, and each program begins with a new one
	most  = 8 << 20 // as in firmware/partitions.csv
)

type list struct {
	Version string   `json:"version"`
	Systems []system `json:"systems"`
}

type system struct {
	System string `json:"system"`
	At     int    `json:"at"`     // from the start of the file
	Packed int    `json:"packed"` // bytes in the file
	Size   int    `json:"size"`   // of the program itself, like the checksum
	SHA256 string `json:"sha256"`
}

func main() {
	log.SetFlags(0)
	version := flag.String("version", "", "version of the programs, for example 0.1.0+a96e93d")
	flag.Parse()
	file, err := pack("dist", *version, os.Stdout)
	if err == nil {
		err = os.WriteFile(filepath.Join("dist", "programs.bin"), file, 0o644)
	}
	if err != nil {
		log.Fatal(err)
	}
}

func pack(dir, version string, out io.Writer) ([]byte, error) {
	if version == "" {
		return nil, errors.New("give the version of the programs with -version")
	}
	l := list{Version: version}
	file := bytes.NewBuffer(make([]byte, block))
	for _, name := range []string{"windows-amd64", "darwin-arm64", "darwin-amd64", "linux-amd64"} {
		path := filepath.Join(dir, "tokentanks-reporter-"+name)
		if strings.HasPrefix(name, "windows") {
			path += ".exe"
		}
		program, err := os.ReadFile(path)
		if err != nil {
			return nil, fmt.Errorf("a program is missing: %w", err)
		}
		file.Write(make([]byte, -file.Len()&(block-1))) // zeros up to the next block
		at := file.Len()
		w, _ := flate.NewWriter(file, flate.BestCompression) // fails only for an unknown level
		w.Write(program)
		w.Close()
		sum := sha256.Sum256(program)
		l.Systems = append(l.Systems, system{name, at, file.Len() - at, len(program), hex.EncodeToString(sum[:])})
		fmt.Fprintf(out, "%-14s %9d bytes, packed %9d\n", name, len(program), file.Len()-at)
	}
	fmt.Fprintf(out, "%-14s %9d bytes, at most %d\n", "programs.bin", file.Len(), most)
	if file.Len() > most {
		return nil, fmt.Errorf("the programs are too large for the panel: %d bytes, and at most %d fit", file.Len(), most)
	}
	head, _ := json.Marshal(l)
	if len(head) > block {
		return nil, fmt.Errorf("the list of the programs is too long: %d bytes, and at most %d fit", len(head), block)
	}
	copy(file.Bytes(), head)
	return file.Bytes(), nil
}
