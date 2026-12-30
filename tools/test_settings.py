"""Tests the settings page together with the board (PRD 6.4, 6.5, M-2 to M-4, M-6, M-7, R-2): what the page asks over Wi-Fi,
the page itself in a browser without a window, the programs that the panel hands out, and with simulated fingers the screens
that lead there. Needs a debug build, takes about three minutes. page/test_page.py tests the page alone, without the board.

    test_settings.py [--shots local]     --shots also saves pictures of the screen, which takes longer

The panel's own accounts are set aside for made-up ones, and the PIN is 123456 meanwhile. Nobody should touch the panel.
"""
import argparse
import gzip
import hashlib
import http.client
import itertools
import json
import random
import re
import socket
import sys
import threading
import time

from board import PORT, shot
from page.browser import Browser
from test_free_place import CLOSE, OPENING, PIN, Panel as Fingers
from test_reports import MON_09, NOW, THU_22, TUE_14, WED_08, report

THAI = "ที่ทำงาน"  # its first tone mark has to move up (firmware/main/thai.h)


class Panel(Fingers):
    def report(self, code, *what):
        super().report(code, *what, email=f"{code}@example.com")

    def get(self, path, port=80, headers={}):
        """Returns the status, the headers and what comes with them"""
        c = http.client.HTTPConnection(self.address, port, timeout=10)
        try:
            c.request("GET", path, headers=headers)
            answer = c.getresponse()
            return answer.status, answer.headers, answer.read()
        finally:
            c.close()

    def tanks(self):
        """The texts in each of the four columns of the home screen, from top to bottom"""
        columns = [[], [], [], []]
        for kind, x, y, text in self.look()[1:]:
            if kind == "text" and text and y >= 50:
                columns[x // 256].append((y, re.sub("[\ue020-\ue07f]", lambda mark: chr(0x0E30 + ord(mark[0]) % 32), text)))
        return [[text for _, text in sorted(c)] for c in columns]

    def changes(self, what, names, *change, column=None, texts=(), **more):
        """Makes a change as the page does. The panel has to show these names, in this order, within 2 seconds (test 17)"""
        start = time.time()
        status, state = self.page(*change, **more)
        while True:
            tanks = self.tanks()
            good, seconds = [t[0] if t else "" for t in tanks] == names and (column is None or set(texts) <= set(tanks[column])), time.time() - start
            if good or seconds > 2:
                break
        self.check(what, status == 200 and good and seconds <= 2, (status, state.get("problem"), f"{seconds:.1f} s", tanks))
        self.slowest = max(getattr(self, "slowest", 0), seconds)
        return state


def test(panel, picture):
    check, sees, page, changes = panel.check, panel.sees, panel.page, panel.changes
    panel.begin(NOW)
    sees("before the first report, the home screen says what to do", rf"^Now set up the first computer$[^$]*^Open http://{panel.address} in its browser\. The PIN is {PIN}\.$")
    picture("start")

    status, headers, text = panel.get("/")
    check("the page comes without a PIN, and may load nothing from elsewhere", status == 200 and b"TokenTanks" in gzip.decompress(text)
          and headers["Content-Type"].startswith("text/html") and "default-src 'none'" in (headers["Content-Security-Policy"] or "")
          and headers["Cache-Control"] == "no-store", (status, headers))
    got = [page(pin=p)[0] for p in (None, "123457", "12345", "1234567", PIN)]
    check("without the right PIN, it gets nothing: 401", got == [401] * 4 + [200], got)
    got = [panel.post("settings", {"v": 1, "do": "new key"})[0], panel.post("settings", "", method="PUT")[0]]
    check("the device key is no PIN, and other methods are not known", got == [401, 405], got)

    for r in ("xa", 45, THU_22), ("xb", 28, MON_09), ("xc", 94, TUE_14), ("xo", 37, WED_08, "openai"):
        panel.report(*r)
    status, state = page()
    accounts = state["accounts"]
    check("the page gets the accounts in the order of their tanks", [(a["label"], a["number"], a["look"], a["on_panel"], a["new"]) for a in accounts] ==
          [("xa", "55", "amber", True, True), ("xb", "72", "blue", True, True), ("xc", "6", "red", True, True), ("OpenAI", "63", "blue", True, True)], accounts)
    check("and the computers, the zone and the time", [state["computers"], state["zone"], state["clock"]] ==
          [[{"name": "test", "ago": "just now"}], "Asia/Bangkok", "Saturday, 12:30"], state["computers"])

    names = ["xa", "xb", "xc", "OpenAI"]
    changes("a name", ["Studio", *names[1:]], "rename", "xa", name=" Studio ", column=0, texts=["xa", "55"])
    changes("a Thai one", ["Studio", "xb", THAI, "OpenAI"], "rename", "xc", name=THAI, column=2, texts=["xc", "6"])
    check("with its first tone mark above the vowel", THAI.replace("\u0e48", "\ue038", 1) in [text for _, _, _, text in panel.look()])
    picture("names")
    for what, name in ("too long", "Thirteen char"), ("with an emoji", "Fun \N{PARTY POPPER}"):
        status, answer = page("rename", "xa", name=name)
        check(f"a name {what} is turned down, in words", status == 409 and "12 letters" in answer["problem"], (status, answer.get("problem")))
    changes("another order", ["OpenAI", "Studio", "xb", THAI], "place", "xo", place=0)
    changes("no names", ["OpenAI", "xa", "xb", THAI], "rename", "xa", name="")
    changes("again another order", ["OpenAI", "xb", THAI, "xa"], "place", "xa", place=3)

    changes("removed", ["OpenAI", THAI, "xa", "Free"], "place", "xb", place=None)
    panel.report("xb", 30, MON_09)
    time.sleep(0.5)
    check("its reports arrive, but it stays away (test 18)", [t[0] for t in panel.tanks()] == ["OpenAI", THAI, "xa", "Free"], panel.tanks())
    panel.report("xe", 1, THU_22)
    sees("another account takes the place", "^xe$", 2)
    status, answer = page("place", "xb", place=0)
    check("now it cannot come back: the panel is full", status == 409 and "full" in answer["problem"], (status, answer.get("problem")))
    changes("until one goes", ["OpenAI", THAI, "xa", "Free"], "place", "xe", place=None)
    changes("then it comes with its newest numbers", ["OpenAI", THAI, "xa", "xb"], "place", "xb", place=3, column=3, texts=["70", "Mon 09:00"])
    readings = [line for line in panel.ask("accounts") if " xb " in line]
    check("and all its readings", "2 readings" in readings[0], readings)
    changes("cleared", ["OpenAI", THAI, "xa", "xb"], "clear", "xb", column=3, texts=["waiting for", "the next report"])
    status, answer = page("clear", "nobody")
    check("an account that is not there", status == 409 and "does not know" in answer["problem"], (status, answer.get("problem")))
    got = [page(*bad)[0] for bad in (("explode",), ("rename", "xa"), ("zone",))]
    check("changes that make no sense: 400", got == [400] * 3, got)
    print(f"        the slowest change took {panel.slowest:.1f} s to reach the screen")

    status, state = page("zone", zone="Europe/Berlin", rule="CET-1CEST,M3.5.0,M10.5.0/3")
    check("the time zone", (status, state["zone"], state["clock"]) == (200, "Europe/Berlin", "Saturday, 06:30"), state.get("clock"))
    sees("on the panel too", "^06:30$", 2)
    page("zone", zone="Asia/Bangkok", rule="<+07>-7")

    old, state = panel.key, page("new key")[1]
    panel.key = state["key"]
    got = [panel.post("usage", report("xa", 46, THU_22, email="xa@example.com"), key=k)[0] for k in (old, panel.key)]
    check("a new device key: the old one is worth nothing now", got == [401, 204] and len(panel.key) == 32, got)


def test_screens(panel, picture):
    """What does not fit is only in the pictures: these two screens show the panel's address and the name of its network"""
    check = panel.check
    panel.tap(512, 300, down=3400, up=OPENING)
    check("the settings show the address and the PIN, and a code with both", bool(panel.wait(
        rf"^http://{panel.address}/#{PIN}$[^$]*^http://tokentanks\.local$[^$]*^or http://{panel.address}$[^$]*^PIN$[^$]*^123 456$", 1)))
    picture("settings")
    end = time.time() + 10
    found = None
    while found != panel.address and time.time() < end:
        try:
            found = socket.gethostbyname("tokentanks.local")
        except OSError:
            found = None
    check("this computer finds the panel by that name", found == panel.address, "It finds " + ("another address" if found else "nothing"))
    panel.press("Diagnostics")
    check("and lead to the diagnostics", bool(panel.wait(r"^diagnostics$[^$]*^Reports$[^$]*^test, [^$]*^Wi-Fi$[^$]*: connected, [^$]*^Software$[^$]*^Memory$", 3)))
    picture("diagnostics")
    panel.tap(*CLOSE, up=OPENING)
    check("× leads back", bool(panel.wait("^settings$", 1)))
    panel.tap(*CLOSE, up=OPENING)
    check("and home", bool(panel.wait("^home$", 1)))


def test_wild_taps(panel):
    """Above all on the settings and what they open. The networks, joining them and the computers are made up"""
    panel.ask("fake networks")
    panel.ask("fake 15")
    start, end, opened, buttons = panel.starts(), time.time() + 20, set(), itertools.cycle((176, 512, 848))
    while time.time() < end:
        now = panel.look()[0][3]
        opened.add(now)
        if now == "home":
            panel.tap(512, 300, down=3400, up=OPENING)
        elif now == "settings":
            panel.tap(next(buttons), 546, up=OPENING)
        for _ in range(8):
            panel.fingers((f"finger 0 {random.randrange(1024)} {random.randrange(600)}", random.randrange(5, 60)), ("lift 0", random.randrange(5, 40)))
        if now not in ("home", "settings"):
            panel.tap(*CLOSE, up=OPENING)
    home = panel.home()
    panel.tap(512, 300, down=3400, up=OPENING)
    panel.check("20 seconds of wild tapping do no harm", home and panel.starts() == start and panel.look()[0][3] == "settings" and len(opened) > 3, opened)
    panel.home()


def test_page(panel, shots):
    """From the click in a browser to the tanks on the panel (test 17)"""
    names = ["OpenAI", THAI, "xa", "xb"]  # test() leaves them like this
    slowest = 0
    card = "[...document.querySelectorAll('.card')].find(e => e.querySelector('.label').textContent === '{}').querySelector('{}')"
    with Browser() as browser:
        page = browser.page()
        page.open(f"http://{panel.address}/#{PIN}")  # this is what the code on the panel says
        labels = "[...document.querySelectorAll('#cards .label')].map(e => e.textContent)"
        panel.check("a browser shows the page, with the accounts in the order of the tanks",
                    page.until("!document.getElementById('settings').hidden") and page.js(labels) == names, page.js(labels))
        if shots:
            page.shot(f"{shots}/settings-page.png")
        for what, act, names in [
                ("a name", lambda: (page.press(card.format("xa", "input")), page.type("Studio"), page.key("Enter")), ["OpenAI", THAI, "Studio", "xb"]),
                ("an arrow", lambda: page.press(card.format("Studio", ".up")), ["OpenAI", "Studio", THAI, "xb"]),
                ("Remove", lambda: page.press(card.format("xb", ".remove")), ["OpenAI", "Studio", THAI, "Free"]),
                ("Add back", lambda: page.press(card.format("xb", ".main")), ["OpenAI", "Studio", THAI, "xb"])]:
            if what in ("a name", "Remove"):
                page.press(card.format("xa" if what == "a name" else "xb", ".main"))  # Edit
            start = time.time()
            act()
            while [t[0] for t in panel.tanks()] != names and time.time() < start + 4:
                pass
            seconds = time.time() - start
            slowest = max(slowest, seconds)
            panel.check(f"{what} on the page reaches the panel within 2 seconds", seconds < 2, (seconds, panel.tanks()))
        command, sums = page.js("document.getElementById('command').textContent"), [p["sha256"] for p in panel.page()[1]["programs"]["systems"]]
        panel.check("the command has the address, the new key and a checksum of the panel", f"http://{panel.address}" in command and panel.key in command
                    and any(s in command for s in sums))
    print(f"        the slowest click took {slowest:.1f} s to reach the screen")


def late(panel):
    """How many pictures came too late since the start"""
    return next(int(line.split()[2]) for line in panel.ask("status") if line.startswith("Its data"))


def test_programs(panel):
    status, _, text = panel.get("/", 81)
    if status != 200:
        return panel.check("the panel has programs to hand out (tools\\build_reporter.ps1, then board.py programs)", False)
    before, slow, answers, stop = late(panel), [], [], threading.Event()
    systems = json.loads(text)["systems"]
    panel.check("for Windows, Linux and both kinds of Macs", sorted(p["system"] for p in systems) == ["darwin-amd64", "darwin-arm64", "linux-amd64", "windows-amd64"], systems)

    def others():  # reports and the page must not have to wait meanwhile
        while not stop.is_set():
            for ask, good in (lambda: panel.post("usage", report("xa", 47, THU_22)), 204), (panel.page, 200):
                start = time.time()
                try:
                    got = ask()[0]
                except (OSError, http.client.HTTPException) as e:
                    got = type(e).__name__
                answers.append(got == good or got)
                slow.append(time.time() - start)
                time.sleep(0.05)

    helper = threading.Thread(target=others)
    helper.start()
    for p in systems:
        start = time.time()
        status, headers, program = panel.get("/" + p["system"], 81)
        seconds = time.time() - start
        panel.check(f"{p['system']}: {len(program) / 1e6:.1f} MB in {seconds:.1f} s", status == 200 and len(program) == p["size"]
                    and hashlib.sha256(program).hexdigest() == p["sha256"], (status, len(program)))
    with socket.create_connection((panel.address, 81), timeout=5) as s:
        s.sendall(f"GET /{p['system']} HTTP/1.1\r\nHost: panel\r\n\r\n".encode())
        s.recv(100000)
    earlier = len(answers)
    status, _, program = panel.get("/" + p["system"], 81)
    panel.check("after a download that somebody broke off, the next one is whole", hashlib.sha256(program).hexdigest() == p["sha256"])
    stop.set()
    helper.join()
    status, _, _ = panel.get("/windows-3.11", 81)
    panel.check("another system: 404", status == 404, status)
    panel.check("meanwhile, reports and the page get through", set(answers) == {True} and max(slow) < 1 and len(answers) > earlier > 20,
                (set(answers), max(slow), len(answers), earlier))
    print(f"        {len(slow)} answers, {sorted(slow)[len(slow) // 2] * 1000:.0f} ms each, at most {max(slow) * 1000:.0f} ms. {late(panel) - before} pictures were late")


def test_crowd(panel, short=False):
    """Twelve quick connections at a time while a program is handed out. The Wi-Fi driver ended the whole program when it got
    no memory for DMA, and half as many were once enough for that (BOARD.md). `short`: all of that memory is gone before"""
    def facts():
        text = "\n".join(panel.ask("status"))
        denied = re.search(r"DENIED (\d+) times", text)
        return re.search(r"start number (\d+)", text)[1], int(denied[1]) if denied else 0, int(re.search(r"for DMA \((\d+) at the lowest", text)[1])

    system = json.loads(panel.get("/", 81)[2])["systems"][0]
    if short:
        panel.ask("hog")
    panel.ask("memory")  # from here on, the lowest value counts anew
    before = facts()[:2]
    answers, again, stop = [], [], threading.Event()

    def visitor(asks_for_the_page):
        while not stop.is_set():
            for attempt in 1, 2:  # with more connections than places, the server may close one that waits. Reporters ask again, too
                try:
                    answer = (panel.get("/") if asks_for_the_page else panel.post("proof", {"v": 1, "riddle": "0" * 32}))[0]
                    break
                except (OSError, http.client.HTTPException) as e:
                    answer = type(e).__name__
                    if attempt == 1:
                        again.append(answer)
            answers.append(answer)

    crowd = [threading.Thread(target=visitor, args=(i % 2,)) for i in range(12)]
    for one in crowd:
        one.start()
    try:
        program = panel.get("/" + system["system"], 81)[2]
    except (OSError, http.client.HTTPException):
        program = b""
    stop.set()
    for one in crowd:
        one.join()
    *after, lowest = facts()
    if short:
        print("        Now the same without any memory for DMA:")
    panel.check("twelve quick connections at a time do not disturb a download", hashlib.sha256(program).hexdigest() == system["sha256"], len(program))
    panel.check("each of them gets its answer", set(answers) == {200} and len(answers) > 200 and len(again) < len(answers) / 20,
                ({a: answers.count(a) for a in answers}, {a: again.count(a) for a in again}))
    panel.check("the panel does not restart, and nobody in it asks for memory in vain", tuple(after) == before and (short or lowest >= 8),
                (before, after, lowest))
    print(f"        {len(answers)} answers, {len(again)} of them at the second try" + ("" if short else f". At the lowest, {lowest} kB of the memory for DMA were free"))


def test_wrong_pins(panel):
    """Returns the moment of the last wrong one"""
    got = [panel.page(pin=f"99999{i}")[0] for i in range(5)]
    at = time.time()
    got += [panel.page(pin=pin) for pin in ("999999", PIN)]
    panel.check("after five wrong PINs in a row, even the right one has to wait", got[:5] == [401] * 5 and [g[0] for g in got[5:]] == [429] * 2
                and "in a minute" in got[6][1]["problem"], [g if isinstance(g, int) else g[0] for g in got])
    return at


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/settings-{name}.png"
            shot(panel.board, a)

    try:
        test(panel, picture)
        test_page(panel, a.shots)
        test_programs(panel)
        test_crowd(panel)
        wrong = test_wrong_pins(panel)
        test_screens(panel, picture)
        time.sleep(max(0, wrong + 61 - time.time()))
        got = [panel.page(pin=pin)[0] for pin in (PIN, "999999", PIN)]
        panel.check("a minute later, the right one opens the page again", got == [200, 401, 200], got)
        print("        " + panel.ask("server")[0])
        test_wild_taps(panel)
        test_crowd(panel, short=True)  # the last one, because the memory only comes back with the restart in finish()
    finally:
        panel.finish()
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
