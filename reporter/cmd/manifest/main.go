// Command manifest writes manifest_windows_<arch>.syso into the current folder. `go build` links these files by itself,
// because of their names. They tell Windows that the reporter needs no console window of its own. They are in Git, so
// this is needed only when the text below changes: in reporter, `go run ./cmd/manifest`.
package main

import (
	"bytes"
	"encoding/binary"
	"log"
	"os"
)

const manifest = `<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <application>
    <windowsSettings>
      <consoleAllocationPolicy xmlns="http://schemas.microsoft.com/SMI/2024/WindowsSettings">detached</consoleAllocationPolicy>
    </windowsSettings>
  </application>
</assembly>
`

func main() {
	for arch, kind := range map[string]struct{ machine, relocation uint16 }{"amd64": {0x8664, 3}, "arm64": {0xAA64, 2}} {
		if err := os.WriteFile("manifest_windows_"+arch+".syso", object(kind.machine, kind.relocation), 0o644); err != nil {
			log.Fatal(err)
		}
	}
}

// object packs the manifest into an object file with one section, the program's resources.
func object(machine, relocation uint16) []byte {
	var section, file bytes.Buffer
	put := func(b *bytes.Buffer, values ...any) {
		for _, v := range values {
			binary.Write(b, binary.LittleEndian, v)
		}
	}
	// Three folders in each other, for the type (24: manifest), the name (1: for the program itself) and the language.
	const isFolder = 1 << 31
	for _, entry := range [][2]uint32{{24, isFolder | 24}, {1, isFolder | 48}, {0x409, 72}} {
		put(&section, uint32(0), uint32(0), uint32(0), uint16(0), uint16(1), entry)
	}
	put(&section, uint32(88), uint32(len(manifest)), uint32(0), uint32(0)) // where it is. The linker corrects the first number
	section.WriteString(manifest)
	for section.Len()%8 != 0 {
		section.WriteByte(0)
	}
	const head = 20 + 40 // file header and one section header
	size := uint32(section.Len())
	put(&file, machine, uint16(1), uint32(0), head+size+10, uint32(1), uint16(0), uint16(0))
	put(&file, [8]byte{'.', 'r', 's', 'r', 'c'}, uint32(0), uint32(0), size, uint32(head), head+size, uint32(0), uint16(1), uint16(0), uint32(0x40000040))
	file.Write(section.Bytes())
	put(&file, uint32(72), uint32(0), relocation)
	put(&file, [8]byte{'.', 'r', 's', 'r', 'c'}, uint32(0), int16(1), uint16(0), uint8(3), uint8(0), uint32(4))
	return file.Bytes()
}
