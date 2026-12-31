"""Full, verified flash backup. READ-ONLY: never writes or erases.

The chip computes an MD5 per 1 MB block. Blocks that are entirely 0xFF are proven blank by that MD5
and filled in locally; every other block is read out and compared with the chip's MD5.
At the end the MD5 of the whole image is compared with the chip's MD5 of the whole flash.
"""
import hashlib
import pathlib
import sys
import time

import esptool

port, out = sys.argv[1], pathlib.Path(sys.argv[2])
if out.exists():
    sys.exit(f"{out} is there already, and it stays as it is. For another backup, choose another name.")
TOTAL, BLOCK = 32 * 1024 * 1024, 1024 * 1024
t0 = time.time()

esp = esptool.cmds.detect_chip(port, 115200)
print(esp.get_chip_description())
esp = esp.run_stub()
esp.change_baud(3000000)
esptool.cmds.attach_flash(esp, None) if hasattr(esptool.cmds, "attach_flash") else None
esp.flash_set_parameters(TOTAL)

blank = b"\xff" * BLOCK
blank_md5 = hashlib.md5(blank).hexdigest()
sums = [esp.flash_md5sum(i * BLOCK, BLOCK) for i in range(TOTAL // BLOCK)]
used = [i for i, s in enumerate(sums) if s != blank_md5]
print(f"{len(used)} of {len(sums)} MB contain data: {used}  ({time.time() - t0:.0f}s)", flush=True)

image = bytearray()
for i, want in enumerate(sums):
    if want == blank_md5:
        image += blank
        continue
    for attempt in range(3):
        data = esp.read_flash(i * BLOCK, BLOCK, None)
        if hashlib.md5(data).hexdigest() == want:
            break
        print(f"  block {i}: mismatch, retry {attempt + 1}", flush=True)
    else:
        sys.exit(f"block {i} could not be read reliably")
    image += data
print(f"read done ({time.time() - t0:.0f}s)", flush=True)

chip_md5 = esp.flash_md5sum(0, TOTAL)
file_md5 = hashlib.md5(image).hexdigest()
print("whole flash MD5 on chip:", chip_md5)
print("whole image MD5 on disk:", file_md5)
if chip_md5 != file_md5 or len(image) != TOTAL:
    sys.exit("MISMATCH: backup not saved")
out.parent.mkdir(parents=True, exist_ok=True)
out.write_bytes(image)
sha = hashlib.sha256(out.read_bytes()).hexdigest()
out.with_suffix(".sha256").write_text(f"{sha}  {out.name}\n")
print(f"OK: saved {out} ({len(image)} bytes)\nSHA-256 {sha}\ntotal {time.time() - t0:.0f}s")
esp.hard_reset()
