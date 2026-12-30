"""Tests updates on the board (PRD M-5). A debug build takes its own version again. So it installs itself through the settings page,
again and again, and misbehaves on purpose. Takes about an hour, with --quick half an hour.

    tools\\make_update.ps1 -Debug           makes update\\debug.tokentanks
    tools\\idf.ps1 flash                    the same build, so that both slots know the debug commands
    test_update.py [--quick]

The panel keeps its own accounts and settings, and this checks that too, without showing them. Nobody should touch the panel or its
page meanwhile. The restarts go over the reset line: for the program that is like a pulled plug, but the flash keeps its power. So
pull the plug a few times by hand, too.
"""
import argparse
import hashlib
import http.client
import json
import re
import socket
import subprocess
import sys
import threading
import time

from board import PORT, ROOT, Board, command

PIECE = 16384
SLOTS = 0x100000, 0x400000  # firmware/partitions.csv
BACK = "The panel goes on with the version before."


class Panel:
    def __init__(self, port):
        self.port, self.board, self.failed = port, Board(port), 0
        self.pin = self.ask("pin")[0]
        self.online()

    def check(self, what, ok, more=""):
        self.failed += not ok
        print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f"  {more}".replace(self.address, "<its address>")), flush=True)

    def ask(self, text):
        """It can be starting at this very moment, so it gets a few chances"""
        for _ in range(4):
            try:
                answer = command(self.board, text)
                if answer[-1] == "ok":
                    return answer[:-1]
            except SystemExit:
                pass
            self.board.fresh = True
        sys.exit(f"The panel does not answer: {text}")

    def online(self):
        end = time.time() + 90
        while not (found := re.search(r"connected, ([\d.]+)", "\n".join(self.ask("status")))):
            if time.time() > end:
                sys.exit("The panel is not in the network.")
            time.sleep(1)
        self.address = found[1]

    def state(self):
        """What the command "update" says in its first line"""
        m = re.match(r'Slot (\d)( on trial)?, step "(\w*)", (\d+)%, crashes (\d+), problem "(.*)"$', self.ask("update")[0])
        return {"slot": int(m[1]), "trial": bool(m[2]), "step": m[3], "percent": int(m[4]), "crashes": int(m[5]), "problem": m[6]}

    def get(self, path, port=80):
        c = http.client.HTTPConnection(self.address, port, timeout=10)
        try:
            c.request("GET", path, headers={"X-Pin": self.pin} if port == 80 else {})
            return c.getresponse().read()
        finally:
            c.close()

    def change(self, **what):
        """As the page does. Returns the status"""
        c = http.client.HTTPConnection(self.address, 80, timeout=10)
        try:
            c.request("POST", "/api/v1/settings", json.dumps({"v": 1, **what}), {"X-Pin": self.pin})
            return c.getresponse().status
        finally:
            c.close()

    def tap(self, x, y, seconds=0.04):
        """A simulated finger. After a tap, that place ignores everything for 0.4 seconds"""
        self.ask(f"finger 0 {x} {y}")
        time.sleep(seconds)
        self.ask("lift 0")
        time.sleep(0.5)

    def reads(self):
        """The name of the screen and all that stands on it. It can be private, so never print it"""
        return [(line.split(" ", 3) + [""])[3] for line in self.ask("look")]

    def owns(self):
        """A checksum of what the owner has chosen, because that is private. Numbers change with each report"""
        s = json.loads(self.get("/api/v1/settings"))
        chosen = [s["zone"], s["key"], s.get("night"), [(a["account"], a["name"], a["on_panel"]) for a in s["accounts"]]]
        return hashlib.sha256(json.dumps(chosen).encode()).hexdigest(), len(s["accounts"])

    def send(self, data, until=None):
        """As the page does. Returns the panel's problem, or None. until: gives up at this byte"""
        at = misses = 0
        c = http.client.HTTPConnection(self.address, 80, timeout=10)
        try:
            while at < (until or len(data)):
                try:
                    c.request("POST", f"/api/v1/update?at={at}&of={len(data)}", data[at:at + PIECE], {"X-Pin": self.pin})
                    answer = json.loads(c.getresponse().read())
                except (OSError, http.client.HTTPException, ValueError):
                    c.close()  # the next question connects again
                    misses += 1
                    if misses == 20:
                        sys.exit("The panel does not answer any more.")
                    time.sleep(1)
                    continue
                if "problem" in answer:
                    return answer["problem"]
                at, misses = answer["at"], 0
        finally:
            c.close()

    def until(self, good, seconds):
        """Waits for a state like this, and returns the last one"""
        end = time.time() + seconds
        while not good(s := self.state()):
            if time.time() > end:
                self.check(f"within {seconds} seconds", False, s)
                break
            time.sleep(0.5)
        return s

    def ends(self, seconds=600):
        """The new version is accepted, or the one before is back"""
        return self.until(lambda s: s["step"] not in ("installing", "trying"), seconds)

    def reset(self):
        self.board.restart()

    def forget(self):
        """Erases the version that does not run. Otherwise, the next update finds it there and has nothing to write"""
        place = SLOTS[1 - self.state()["slot"]]
        self.board.s.close()
        code = subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32p4", "-p", self.port, "-b", "2000000", "erase_region", hex(place), "0x200000"],
                              stdout=subprocess.DEVNULL).returncode
        self.board = Board(self.port)
        self.reset()
        self.online()
        if code:
            sys.exit("esptool could not erase the other slot.")


def test_files(panel, data):
    """None of them may change anything"""
    before = panel.ask("update")[1:]
    old = data[:8] + b"2020-01-01.0000-aaaaaaa".ljust(32, b"\0") + data[40:]
    for what, file, words in (("another file", b"\x89PNG" + bytes(50_000), "This is no update"), ("one that was cut off", data[:-4096], "not complete"),
                              ("an older version", old, "or a newer one")):
        problem = panel.send(file)
        panel.check(f"{what}: {words}", words in (problem or ""), problem)
    for what, at, words in (("another signature", 200, "not made for this panel"), ("one other bit in its last byte", len(data) - 1, "damaged on the way")):
        problem = panel.send(data[:at] + bytes([data[at] ^ 1]) + data[at + 1:])
        s = panel.ends(30)
        panel.check(f"{what}: {words}", not problem and words in s["problem"] and not s["step"], (problem, s))
    panel.check("nothing in the flash has changed", panel.ask("update")[1:] == before)


def test_good(panel, data, own):
    """While it is installed, six others ask as fast as they can"""
    panel.forget()
    slot, start, stop, trouble = panel.state()["slot"], time.time(), threading.Event(), []

    def ask():
        while not stop.is_set():
            try:
                panel.get("/"), panel.get("/api/v1/settings")
            except (OSError, http.client.HTTPException) as e:
                trouble.append(type(e).__name__)
    others = [threading.Thread(target=ask, daemon=True) for _ in range(6)]
    panel.ask("zero")
    for t in others:
        t.start()
    problem, sent = panel.send(data), time.time() - start
    s = panel.until(lambda s: s["percent"] >= 95 or s["step"] != "installing", 400)
    rows = [line for line in panel.ask("status") if line.startswith(("Memory", "Its data", "Stacks"))]
    stop.set()
    panel.check("while it is sent and installed, the display and the memory are all right", s["step"] == "installing" and "DENIED" not in "".join(rows)
                and any(line.split()[2] == "0" for line in rows if line.startswith("Its data")), (s, rows))
    print(*("        " + row for row in rows), f"        {len(trouble)} questions of the others got no answer", sep="\n")
    s = panel.ends()
    panel.check("a good update", not problem and s["step"] == "done" and s["slot"] == 1 - slot and not s["problem"], (problem, s))
    print(f"        sent in {sent:.0f} s, done after {time.time() - start:.0f} s")
    panel.online()
    panel.check("the owner's accounts and settings are the same", panel.owns() == own)
    listed = json.loads(panel.get("/", 81))["systems"]
    sums = [hashlib.sha256(panel.get("/" + p["system"], 81)).hexdigest() for p in listed]
    panel.check("and it hands out its own four programs", len(listed) == 4 and sums == [p["sha256"] for p in listed])


def starts(panel):
    return int(re.search(r"start number (\d+)", "\n".join(panel.ask("status")))[1])


def test_silent_chip(panel, data):
    """The Wi-Fi chip misses the first three starts of the new version, which is the most that it is forgiven (BOARD.md, known fault 10)"""
    for _ in range(3):
        panel.online()
        slot, before = panel.state()["slot"], starts(panel)
        panel.ask("mute later")
        start, problem, s = time.time(), panel.send(data), panel.ends()
        if "CRASH in task sdio_read" not in s["problem"]:
            break
        print("        it fell silent a few milliseconds too early, so its driver stopped the program (known fault 4): once more")
    panel.check("the Wi-Fi chip misses the first three starts on trial: there is a fourth one, and then the update works", not problem and s["slot"] == 1 - slot
                and s["step"] == "done" and starts(panel) - before == 5, (problem, s, starts(panel) - before))
    print(f"        after {time.time() - start:.0f} s")


def test_slow_connections(panel, data, many=12):
    """From the end of the sending on, so many connections send one byte after the other. That takes nearly all of the web server's time"""
    slot, stop = panel.state()["slot"], threading.Event()

    def slow():
        while not stop.is_set():
            try:
                with socket.create_connection((panel.address, 80), 5) as s:
                    s.sendall(b"GET /")
                    s.settimeout(0.4)
                    while not stop.is_set():
                        s.sendall(b"a")
                        try:
                            if not s.recv(1000):
                                break  # the panel has ended it
                        except TimeoutError:
                            pass
            except OSError:
                time.sleep(0.1)
    start, problem = time.time(), panel.send(data)
    for _ in range(many):
        threading.Thread(target=slow, daemon=True).start()
    s = panel.ends()
    stop.set()
    panel.check(f"{many} slow connections cannot make a good update fail", not problem and s["slot"] == 1 - slot and s["step"] == "done", (problem, s))
    print(f"        after {time.time() - start:.0f} s")


def test_faults(panel, data, own, quick):
    """later: it passes its trial, and from then on it crashes whenever it is in the network. Three such starts must not switch the Wi-Fi off"""
    faults = [("crash", "it stopped ("), ("2", "its touch screen did not work"), ("later", "it crashed five times in a row")]
    for fault, words in faults if quick else faults + [("hang", "it stopped ("), ("4", "it could not read the saved"), ("32", "its settings page did not answer")]:
        slot = panel.state()["slot"]
        panel.ask("fault " + fault)
        start, problem, s = time.time(), panel.send(data), panel.until(lambda s: s["slot"] == slot and s["problem"], 600)
        panel.online()
        panel.check(f'fault {fault}: the version before is back, in the network, and says "{words}..."', not problem and s["slot"] == slot and words in s["problem"] and BACK in s["problem"], (problem, s))
        print(f"        after {time.time() - start:.0f} s")
    panel.ask("fault none")
    panel.online()
    panel.check("the owner's accounts and settings are the same", panel.owns() == own)


def test_change_meanwhile(panel, data):
    """Somebody changes the light at night while an update is installed, and then the plug is pulled"""
    light = json.loads(panel.get("/api/v1/settings"))["night"]["light"]
    other = light - 1 or 2
    panel.forget()
    panel.send(data)
    panel.until(lambda s: s["percent"] >= 82 or s["step"] != "installing", 300)
    try:
        status = panel.change(do="night", light=other)
        time.sleep(2)
        step = panel.state()["step"]
        panel.reset()
        panel.ends()
        panel.online()
        now = json.loads(panel.get("/api/v1/settings"))["night"]["light"]
    finally:
        panel.change(do="night", light=light)  # as it was
    panel.check("what is changed while it is installed survives a restart", status == 200 and step == "installing" and now == other, (status, step, now, other))
    time.sleep(3)  # until that is saved


def test_screens_on_trial(panel):
    panel.tap(512, 300, 3.4)  # the settings
    panel.tap(134, 546)       # "Light at night"
    before = panel.reads()
    for y in 146, 250, 354:
        panel.tap(688, y)     # its three buttons with a plus
    after = panel.reads()
    panel.tap(962, 44)
    left = panel.reads()[0]
    panel.tap(962, 44)
    panel.check("nor do its own screens, and they say why", before[0] == "night" and after == before and "The panel is trying a new version. Change this in a few minutes." in after
                and left == "settings" and panel.reads()[0] == "home" and panel.state()["trial"], (before[0], after == before, left))


def test_resets(panel, data, own, quick):
    panel.send(data, len(data) // 2)
    panel.reset()
    panel.online()
    problem, s = panel.send(data), panel.ends()
    panel.check("a restart while it is sent: the page begins again, and then it works", not problem and s["step"] == "done", (problem, s))

    for percent in (85,) if quick else (81, 85, 90, 95, 99):  # the programs come first and are there already, so the firmware begins at about 80%
        panel.forget()
        slot = panel.state()["slot"]
        panel.send(data)
        panel.until(lambda s: s["percent"] >= percent or s["step"] != "installing", 300)
        panel.reset()
        s = panel.ends()
        panel.check(f"a restart at {percent}% of the installing", s["slot"] == slot and "switched off too early" in s["problem"], s)

    for seconds in (30,) if quick else (0, 10, 30, 55):
        slot = panel.state()["slot"]
        panel.send(data)
        panel.until(lambda s: s["trial"], 300)
        time.sleep(seconds)
        panel.reset()
        s = panel.ends()
        panel.check(f"a restart after {seconds} s on trial", s["slot"] == slot and "switched off too early" in s["problem"], s)

    panel.online()
    slot, light = panel.state()["slot"], json.loads(panel.get("/api/v1/settings"))["night"]["light"]
    panel.send(data)
    panel.until(lambda s: s["trial"], 300)
    panel.online()
    status = panel.change(do="night", light=light)  # the same as it is, in case it is taken
    panel.check("on trial, it takes no change, because that could be gone again", status == 409 and panel.state()["trial"], status)
    test_screens_on_trial(panel)
    panel.until(lambda s: not s["trial"], 300)  # accepted
    panel.reset()
    s = panel.ends()
    panel.check("a restart right after the trial: the new version stays", s["slot"] == 1 - slot and not s["problem"], s)
    panel.online()
    panel.check("the owner's accounts and settings are the same", panel.owns() == own)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--quick", action="store_true")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    data = (ROOT / "update" / "debug.tokentanks").read_bytes()
    panel = Panel(a.port)
    own = panel.owns()
    if panel.state()["step"] in ("installing", "trying"):
        sys.exit("The panel is busy with an update.")
    panel.ask("fault none")
    try:
        test_files(panel, data)
        test_good(panel, data, own)  # the first one also writes the programs, which takes three minutes
        test_good(panel, data, own)  # and the way back into the first slot
        test_silent_chip(panel, data)
        test_slow_connections(panel, data)
        test_faults(panel, data, own, a.quick)
        test_change_meanwhile(panel, data)
        test_resets(panel, data, own, a.quick)
    finally:
        panel.ask("fault none")
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
