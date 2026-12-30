"""Talks to the board over its "USB TO UART" port.

    board.py log                      restart the board and show its log for 15 seconds
    board.py log --no-reset --seconds 60 --grep "wifi|error"
    board.py cmd status               send one command and show the answer
    board.py wifi                     join the network in local/wifi.json, without showing its name or password
    board.py wifi --wrong             try the saved network with a wrong password; the panel must keep the right one
    board.py key                      give the panel the device key in local/reporter/config.json, without showing it
    board.py traffic --seconds 60     send data to the panel over Wi-Fi as fast as it goes
    board.py shot local/panel.png     save what the panel shows
    board.py programs                 give the panel the reporters that it hands out (reporter/dist/programs.bin)

Say once where the board is, such as $env:ESPPORT = 'COM5', which ESP-IDF understands, too. Or --port COM5, before the command.
All but `log` and `programs` need a debug build. Needs pyserial and esptool, which ESP-IDF's Python environment has.
"""
import argparse
import base64
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

import serial

ROOT = pathlib.Path(__file__).resolve().parent.parent
PORT = os.environ.get("ESPPORT")


def known(port):
    return port or sys.exit("Where is the board? Say it once, such as $env:ESPPORT = 'COM5', or with --port COM5.")


class Board:
    def __init__(self, port, baud=115200):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = known(port), baud, 0.1
        self.usual = baud
        self.s.dtr = self.s.rts = False  # opening the port must not restart the board
        self.s.open()
        self.pending = b""
        self.fresh = True

    def restart(self):
        self.s.rts = True
        time.sleep(0.12)
        self.s.reset_input_buffer()
        self.s.rts = False
        self.fresh = True

    def send(self, line):
        self.s.write(line.encode() + b"\n")
        self.s.flush()

    def find_place(self):
        """There can be stray characters in the board's input, and old answers on their way. Or it is just starting."""
        for attempt in range(10):
            found, mark = False, f"{time.time_ns():x}"
            self.send(f"\necho {mark}")
            for line in self.lines(1):
                found = found or line == "@" + mark
                if found and line == "@ok":
                    self.fresh = False
                    return
        sys.exit("The board did not answer. Is a debug build running? If `log` shows nothing either, unplug the USB cable and plug it in again.")

    def lines(self, seconds):
        """Yields log lines without color codes until the time is up. The board sends pictures at a higher rate."""
        end = time.time() + seconds
        while time.time() < end:
            self.pending += self.s.read(max(1, self.s.in_waiting))
            *done, self.pending = self.pending.split(b"\n")
            for raw in done:
                if raw.startswith((b"@shot-size", b"@shot-end")):
                    self.s.baudrate = 2000000 if raw.startswith(b"@shot-size") else self.usual
                yield re.sub(r"\x1b\[[0-9;]*m", "", raw.decode("utf-8", "replace")).rstrip()


def log(board, a):
    if not a.no_reset:
        board.restart()
    keep = re.compile(a.grep, re.I) if a.grep else None
    total = shown = 0
    for line in board.lines(a.seconds):
        total += 1
        if line and (keep is None or keep.search(line)):
            print(line, flush=True)
            shown += 1
    print(f"-- {shown} of {total} lines shown, {a.seconds:.0f} s", file=sys.stderr)


def command(board, text, seconds=5):
    """Sends a command and returns its answer: the lines that start with "@", up to "@ok" or "@error". For half a second
    after a start, the Wi-Fi driver prints a list piece by piece. Then a line of the answer can stand behind such a piece."""
    if board.fresh:
        board.find_place()
    board.send(text)
    answer = []
    for line in board.lines(seconds):
        if not line.startswith("@"):
            if not line.endswith("@ok"):
                continue
            line = "@ok"
        answer.append(line[1:])
        if line.startswith(("@ok", "@error")):
            board.fresh = text == "restart"
            return answer
    sys.exit("The board did not answer. Is a debug build running?")


def wifi(board, a):
    if a.wrong:
        return print(*command(board, "wifi wrong", 60), sep="\n")
    path = ROOT / "local" / "wifi.json"
    d = json.loads(path.read_text(encoding="utf-8-sig")) if path.exists() else {}
    if not d.get("ssid"):
        sys.exit(f'First write {{"ssid": "...", "password": "..."}} of a 2.4 GHz network into {path}.')
    print(*command(board, "wifi " + json.dumps({"ssid": d["ssid"], "password": d.get("password", "")}), 60), sep="\n")


def key(board, a):
    d = json.loads((ROOT / "local" / "reporter" / "config.json").read_text(encoding="utf-8-sig"))
    print(*command(board, "key " + d["key"]), sep="\n")


def traffic(board, a):
    """The debug build throws away whatever arrives on port 5001."""
    found = re.search(r"connected, ([\d.]+)", "\n".join(command(board, "status")))
    if not found:
        sys.exit("The panel is not connected.")
    sent, start = 0, time.time()
    with socket.create_connection((found[1], 5001), timeout=10) as s:
        while time.time() - start < a.seconds:
            sent += s.send(bytes(65536))
    print(f"{sent / 1e6:.1f} MB in {time.time() - start:.0f} s, {sent * 8 / 1e6 / (time.time() - start):.1f} Mbit/s")
    print(*command(board, "status"), sep="\n")


def picture(board):
    """What the screen shows: width, height, and three bytes for each pixel. It arrives as numbered base64 lines between
    ordinary log lines, with a checksum."""
    for attempt in range(3):
        lines = command(board, "shot", 40)
        if not lines[-1].startswith("ok"):
            sys.exit(lines[-1])
        size, parts, crc = None, {}, None
        for line in lines:
            word = line.split()
            if word[0] == "shot-size":
                size = int(word[1]), int(word[2])
            elif word[0] == "shot-end":
                crc = int(word[1], 16)
            elif word[0] == "s" and len(word) == 3:
                parts[int(word[1])] = word[2]
        try:
            data = b"".join(base64.b64decode(parts[i]) for i in range(len(parts)))
        except (KeyError, ValueError):
            continue
        if size and crc == zlib.crc32(data):
            break
    else:
        sys.exit("The picture arrived damaged three times.")
    width, height = size
    rgb = bytearray()
    for count, color in struct.iter_unpack("<BH", data):  # run length, RGB565
        r, g, b = color >> 11, color >> 5 & 63, color & 31
        rgb += bytes((r * 255 // 31, g * 255 // 63, b * 255 // 31)) * (count + 1)
    if len(rgb) != width * height * 3:
        sys.exit("The picture has the wrong size.")
    return width, height, rgb


def shot(board, a):
    width, height, rgb = picture(board)
    save_png(a.file, width, height, rgb)
    print(f"Saved {a.file}: {width} x {height}")


def save_png(path, width, height, rgb):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    pathlib.Path(path).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                                   + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def slot_in_use(entries):
    """0 or 1. Of the bootloader's two entries, the one with the higher number counts, unless its version has failed"""
    both = [struct.unpack_from("<I20xI", entries, at) for at in (0, 4096)]
    good = [number for number, state in both if number != 0xFFFFFFFF and state not in (3, 4)]
    return (max(good) - 1) % 2 if good else 0


def programs(port):
    """Writes only the partition of the version that runs (firmware/main/update.h). The panel then starts again"""
    table = (ROOT / "firmware" / "partitions.csv").read_text(encoding="utf-8")
    place = {name: re.search(rf"^{name},.*?(0x[0-9a-fA-F]+)", table, re.M)[1] for name in ("otadata", "programs", "programs_1")}
    esptool = [sys.executable, "-m", "esptool", "--chip", "esp32p4", "-p", known(port), "-b", "2000000"]
    with tempfile.TemporaryDirectory() as folder:
        entries = pathlib.Path(folder) / "otadata.bin"
        read = subprocess.run([*esptool, "--after", "no_reset", "read_flash", place["otadata"], "0x2000", str(entries)], stdout=subprocess.PIPE, text=True, errors="replace")
        code = read.returncode
        if code:
            print(read.stdout)
        else:
            at = place["programs_1" if slot_in_use(entries.read_bytes()) else "programs"]
            code = subprocess.run([*esptool, "write_flash", at, str(ROOT / "reporter" / "dist" / "programs.bin")]).returncode
    if code:  # when esptool cannot connect, the chip stays in its loader, and the panel stays dark
        Board(port).restart()
    return code


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    sub = p.add_subparsers(dest="what", required=True)
    s = sub.add_parser("log")
    s.add_argument("--seconds", type=float, default=15)
    s.add_argument("--no-reset", action="store_true", help="listen only; the board keeps running")
    s.add_argument("--grep", help="show only lines that match this regular expression")
    s = sub.add_parser("cmd")
    s.add_argument("text", nargs="+")
    s = sub.add_parser("wifi")
    s.add_argument("--wrong", action="store_true")
    sub.add_parser("key")
    s = sub.add_parser("traffic")
    s.add_argument("--seconds", type=float, default=60)
    s = sub.add_parser("shot")
    s.add_argument("file")
    sub.add_parser("programs")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if a.what == "programs":
        sys.exit(programs(a.port))
    board = Board(a.port)
    if a.what == "cmd":
        print(*command(board, " ".join(a.text)), sep="\n")
    else:
        {"log": log, "wifi": wifi, "key": key, "traffic": traffic, "shot": shot}[a.what](board, a)


if __name__ == "__main__":
    main()
