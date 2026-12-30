"""Tests the Wi-Fi screen, and the way to it, on the board with simulated fingers. Needs a debug build, takes about two
minutes.

    test_wifi_screen.py [--shots local]     --shots also saves pictures of the screen, which takes longer

The networks and the results of joining are made up, so the radio joins nothing and a saved network stays. The panel's
accounts are set aside, and it takes nothing from a real computer. At the end the panel restarts. Nobody should touch
the panel meanwhile.
"""
import argparse
import random
import re
import string
import sys
import time

from board import PORT, Board, command, shot

SIGNS = "".join(c for c in map(chr, range(33, 127)) if not c.isalnum())
ALL = string.ascii_letters + string.digits + SIGNS + " "
assert len(ALL) == 95
OPENING = 450  # ms. After a tap, that place ignores everything for 400, because of double taps


class Panel:
    def __init__(self, port):
        self.board = Board(port)
        self.keys = {}      # per page: the character or name of a key, and where it is
        self.failed = 0
        self.unanswered = 0  # finger commands

    def ask(self, text, seconds=5):
        lines = self.board.lines(5)
        while self.unanswered:
            line = next(lines, None)
            if line is None:
                sys.exit("The board did not answer a finger command.")
            self.unanswered -= line.startswith(("@ok", "@error"))
        return command(self.board, text, seconds)

    def begin(self, now=1798263000):
        """From here on, the panel has no accounts, and takes nothing from a real computer."""
        self.ask("sandbox off")  # in case an earlier test was cut off
        self.ask(f"sandbox {now}")

    def finish(self):
        """The real accounts are back. The restart closes every screen, but first, new numbers must be saved."""
        self.unanswered = 0
        self.ask("sandbox off")
        end = time.time() + 5
        while "All saved" not in "".join(self.ask("accounts")) and time.time() < end:
            time.sleep(0.5)
        self.ask("restart")

    def look(self):
        """What is on the screen: (kind, x, y, text). The first one is the name of the screen."""
        answer = self.ask("look")
        if answer[-1] != "ok":
            sys.exit(f"The screen hangs: {answer[-1]}")
        rows = [line.split(" ", 3) for line in answer[:-1]]
        return [(r[0], int(r[1]), int(r[2]), r[3] if len(r) > 3 else "") for r in rows]

    def until(self, find, seconds):
        """Looks until find(rows) gives something. Under load, a tap needs a moment to take effect."""
        end = time.time() + seconds
        while True:
            found = find(self.look())
            if found or time.time() > end:
                return found or None

    def fingers(self, *steps):
        """Each step: a command, and the milliseconds until the next one"""
        for text, wait in steps:
            self.board.s.write(text.encode() + b"\n")
            self.board.s.flush()
            self.unanswered += 1
            time.sleep(wait / 1000)

    def tap(self, x, y, down=40, up=30):
        self.fingers((f"finger 0 {x} {y}", down), ("lift 0", up))

    def where(self, text):
        """The middle of the button or row with this text, or with a text that begins like this"""
        def find(rows):
            for fits in str.__eq__, str.startswith:
                for _, x, y, found in rows:
                    if 0 < y < 600 and fits(found, text):
                        return x, y
        return self.until(find, 3) or sys.exit(f'There is no "{text}" on the screen.')

    def press(self, text, up=OPENING):
        self.tap(*self.where(text), up=up)

    def open(self):
        self.ask("wifi-screen")
        time.sleep(OPENING / 1000)

    def wait(self, pattern, seconds=8):
        def find(rows):
            screen = "\n".join(text for _, _, _, text in rows)
            return screen if re.search(pattern, screen, re.M) else None
        screen = self.until(find, seconds)
        if seconds:
            time.sleep(OPENING / 1000)  # it may have changed by itself, and then it ignores everything for a moment
        return screen or ""

    def slide(self, start, end, up=OPENING):
        """One finger that lands, moves about 2 px per millisecond, and lifts at the end"""
        n = max(abs(end[0] - start[0]), abs(end[1] - start[1])) // 25 + 1
        self.fingers(*[(f"finger 0 {start[0] + (end[0] - start[0]) * i // n} {start[1] + (end[1] - start[1]) * i // n}", 12) for i in range(n + 1)],
                     ("lift 0", up))

    def starts(self):
        """The number of the panel's last start. A crash changes it"""
        return re.search(r"start number (\d+)", "\n".join(self.ask("status")))[1]

    def home(self):
        """From any screen back to the home screen, with the × or the arrow at the top. False: there is no way"""
        for _ in range(8):
            for x in 962, 62:
                if self.look()[0][3] == "home":
                    return True
                self.tap(x, 44, up=OPENING)
        return False

    def check(self, what, ok):
        self.failed += not ok
        print(("ok      " if ok else "FAILED  ") + what, flush=True)

    # ---- Typing ----

    def learn(self):
        """Where is which key? Starts and ends on the page with small letters."""
        def page(key):
            def find(rows):
                keys = {text: (x, y) for kind, x, y, text in rows if kind == "key"}
                return keys if key in keys else None
            return self.until(find, 3) or sys.exit(f'The page with the key "{key}" did not come.')
        self.keys["small"] = page("q")
        self.press("Shift", 30)
        self.keys["capital"] = page("Q")
        self.press("Shift", 30)
        self.press("CAPS", 30)
        self.press("#+=", 30)
        self.keys["signs"] = page("!")
        self.press("abc", 30)

    def route(self, text):
        """The keys to press for a text, from the page with small letters back to it."""
        for c in text:
            name = "space" if c == " " else c
            if name in self.keys["small"]:
                yield self.keys["small"][name]
            elif name in self.keys["capital"]:
                yield self.keys["small"]["Shift"]
                yield self.keys["capital"][name]
            else:
                yield self.keys["small"]["#+="]
                yield self.keys["signs"][name]
                yield self.keys["signs"]["abc"]

    def type(self, text, down=40, up=30):
        for x, y in self.route(text):
            self.tap(x, y, down, up)

    def type_overlapping(self, text, gap, overlap):
        """Two fingers in turn. Each lands while the other is still down. Returns the keys per second."""
        finger, start = 0, time.time()
        for i, (x, y) in enumerate(self.route(text)):
            self.fingers((f"finger {finger} {x} {y}", overlap if i else gap))
            if i:
                self.fingers((f"lift {1 - finger}", gap))
            finger = 1 - finger
        self.fingers((f"lift {1 - finger}", 60))
        return (i + 1) / (time.time() - start)

    def field(self):
        """Is the text in the field hidden or readable?"""
        return next((text for kind, _, _, text in self.look() if kind == "field"), "no field")

    def symbols(self):
        """Backspace, left, right"""
        return [(x, y) for kind, x, y, t in self.look() if kind == "key" and t[:1] > "\uf000"]

    def clear(self):
        self.tap(62, 44, up=OPENING)  # back to the list
        self.press("Home")

    def any_view_to_list(self):
        for _ in range(8):
            seen = {text: (x, y) for _, x, y, text in self.look()}
            if "Search again" in seen:
                return True
            if "home" in seen or "settings" in seen:  # the names of the screens below this one
                self.open()
            elif "night" in seen or "diagnostics" in seen:  # from the home screen, wild taps get into the settings, and from there into these
                self.tap(962, 44, up=OPENING)
            else:  # No second look: "Connecting" may turn into "Connected" at any moment. Then the next round finds "Done"
                self.tap(*next((seen[b] for b in ("Cancel", "Back", "Done") if b in seen), (62, 44)), up=OPENING)
        return False

    def typed(self, text):
        for _ in range(4):  # after very fast typing, the screen needs a moment
            answer = self.ask("typed " + text)
            if answer[-1] == "ok":
                return True
        print(f"        {text!r} arrived as {answer[0]!r}")
        return False


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/wifi-{name}.png"
            shot(panel.board, a)

    try:
        test(panel, picture)
    finally:  # also after a mistake, because the panel joins nothing as long as results are made up
        panel.finish()
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


def test(panel, picture):
    panel.begin()
    panel.ask("fake networks")
    if not panel.wait("^home$"):
        sys.exit("The home screen is not there.")
    panel.tap(512, 300, down=2500)
    panel.check("a finger on the home screen does nothing at first", bool(panel.wait("^home$", 0)))
    panel.tap(888, 546, down=3400, up=OPENING)  # by now, there is a button under the finger
    panel.check("after three seconds, it opens the settings, and no more than that", bool(panel.wait("^settings$", 0)))
    picture("settings")
    panel.press("Choose Wi-Fi")
    if not panel.wait("^Cancel$|^Search again$"):
        sys.exit("The Wi-Fi screen did not open.")
    panel.press("Search again")
    if not panel.wait("Far away"):  # from here on, only made-up names are on the screen
        sys.exit("The made-up networks did not appear.")
    panel.check("the list shows the networks, also the ones that the panel cannot join",
                all(t in panel.wait("Far away") for t in ("Home", "Cafe guest", "no password", "needs a user name", "too old")))
    picture("list")
    panel.press("University")
    panel.check("a network that needs a user name cannot be picked", bool(panel.wait("Search again", 0)))
    x, y = panel.where("Cafe guest")
    panel.fingers(*[(f"finger 0 {x + i * 60} {y}", 10) for i in range(6)], ("lift 0", OPENING))
    panel.check("a swipe sideways over a network is no tap", bool(panel.wait("Search again", 0)))
    # Commands without a pause between them arrive one per look, so this is 11 px per millisecond from the start
    panel.fingers(*[(f"finger 0 300 {480 - i * 110}", 0) for i in range(4)], ("lift 0", 900))
    panel.check("a very fast swipe scrolls the list", bool(panel.wait("Search again", 0)) and panel.where("Cafe guest")[1] < y - 60)
    to_top = [*[(f"finger 0 300 {130 + i * 110}", 0) for i in range(4)], ("lift 0", 900)]
    panel.fingers(*to_top)
    panel.check("and back", bool(panel.wait("Search again", 0)) and panel.where("Cafe guest")[1] == y)
    panel.fingers(*[(f"finger 0 300 {400 - i * 8}", 12) for i in range(5)], ("lift 0", 60))
    panel.tap(300, 262, down=300, up=OPENING)  # the row at rest at 334 is here now, on its way to 196
    panel.check("a tap that stops the moving list opens nothing", bool(panel.wait("Search again", 0)) and 210 < panel.where("WWW")[1] < 320)
    panel.fingers(*to_top)
    x, below = panel.where("Other network")
    panel.slide((x, below), (x, below - 150), up=900)
    panel.check("a swipe that starts on a button below the list scrolls it", bool(panel.wait("Search again", 0)) and panel.where("Cafe guest")[1] < y - 60)
    panel.fingers(*to_top)

    x, y = panel.where("WWW")
    panel.tap(x, y)
    panel.tap(x, y, up=OPENING)  # by now there is a key under the finger
    panel.check("a double tap on a network types nothing", bool(panel.wait("Password for WWW")) and panel.typed(""))
    panel.tap(62, 44, up=OPENING)
    panel.press("Home")
    panel.check("a protected network asks for its password", bool(panel.wait("Password for Home")))
    panel.learn()
    panel.tap(62, 44, up=OPENING)
    panel.tap(*panel.where("Home"), up=100)
    panel.type("first", up=60)
    panel.check("the first letter counts, however fast it comes", panel.typed("first"))
    panel.clear()
    panel.type("short")
    panel.press("Join")
    panel.check("a password with fewer than 8 characters cannot be sent", bool(panel.wait("Password for Home", 0)))
    backspace, left, _ = panel.symbols()
    panel.fingers(("finger 0 %d %d" % backspace, 1100), ("lift 0", 60))
    panel.check("a held backspace empties the field", panel.typed(""))
    for part in (ALL[:48], ALL[48:]):
        panel.type(part)
        panel.check(f"{len(part)} of the 95 characters, one finger", panel.typed(part))
        panel.clear()
    for gap, overlap in ((90, 60), (60, 30), (40, 20)):
        text = "".join(random.sample(string.ascii_lowercase + string.digits + "-_.@", 30)) * 2
        speed = panel.type_overlapping(text, gap, overlap)
        panel.check(f"60 characters, two fingers that overlap by {overlap} ms, {speed:.0f} keys per second", panel.typed(text))
        panel.clear()
    panel.type("abcd")
    for key in (left, left, backspace):
        panel.tap(*key)
    panel.check("the arrows and backspace correct the middle of the text", panel.typed("acd"))
    panel.clear()

    panel.type("Secret 1?")
    panel.check("the password is hidden", panel.field() == "hidden")
    panel.press("Show")
    panel.check('until "Show", which turns into "Hide"', bool(panel.wait("^Hide$", 1)) and panel.field() == "readable")
    picture("password")
    for reason, text in ((15, "did not accept this password"), (201, "No network with this name"), (210, "has no password, or"), (211, "cannot join this kind"),
                         (5, "takes no more devices"), (2, "Could not connect")):
        panel.ask(f"fake {reason}")
        panel.press("Join")
        panel.check(f'reason {reason}: "{text}"', bool(panel.wait(text)))
        if reason == 15:
            picture("wrong")
    panel.ask("fake wait")
    panel.press("Join")
    panel.check("while it takes long, there is a way back", bool(panel.wait("^Cancel$")))
    panel.press("Cancel")
    panel.check("and then an old reason is gone", "Could not connect" not in panel.wait("Password for Home"))
    panel.check("the password is still there for another try", panel.typed("Secret 1?"))
    panel.ask("fake 0")
    panel.press("Join")
    panel.check("a network that works", bool(panel.wait("Connected to Home")))
    picture("done")
    panel.ask("fake 201")
    panel.ask("drop")
    panel.check("when the connection is lost, the page says so", bool(panel.wait("^Not connected to Home$")))
    panel.ask("fake 0")
    panel.check("and the panel connects again by itself", bool(panel.wait("Connected to Home", 12)))
    panel.press("Done")
    panel.check('"Done" closes the screen', bool(panel.wait("^settings$")))
    panel.tap(962, 44, up=OPENING)
    panel.check("and the settings can be closed too", bool(panel.wait("^home$")))

    panel.open()
    panel.wait("Far away")
    rows = panel.look()
    marked = [y for _, _, y, text in rows if text == "connected"]
    panel.check("the list says which network is connected", len(marked) == 1 and abs(marked[0] - panel.where("Home")[1]) < 10)
    panel.ask("fake 201")
    panel.press("Cafe guest")
    panel.check("a network without a password asks first", bool(panel.wait(r"Join Cafe guest\?")))
    picture("open")
    join, back = panel.where("Join"), panel.where("Back")
    panel.slide(join, (join[0] + 300, join[1] - 160))
    panel.slide(back, join)
    panel.check('sliding off "Join", or from "Back" onto it, joins nothing', bool(panel.wait(r"Join Cafe guest\?", 0)))
    panel.press("Join")
    panel.check("if it fails, the list comes back", "Search again" in panel.wait("No network with this name"))
    panel.ask("fake wait")
    for text in ("Search again", "Cafe guest", "Join", "Cancel"):
        panel.press(text)
    start = time.time()
    found = "Far away" in panel.wait("^Tap a network|^No network found")
    # A complete search takes more than 2 seconds. A list that comes at once is the rest of the one that was cut off.
    panel.check("Cancel cuts off a search, and a complete one follows", found and time.time() - start > 1.5)
    panel.press("Other network")
    panel.type("Hidden one")
    panel.ask("fake 210")
    x, y = panel.where("Next")
    panel.tap(x, y)
    panel.tap(x, y, up=OPENING)  # by now "Join" is under the finger
    panel.check("a name can be typed, and a double tap does not skip the password", "Leave it empty" in panel.wait("Password for Hidden one"))
    panel.press("Join")
    panel.check("a password that is missing gets its own message", bool(panel.wait("needs a password")))
    panel.ask("fake 0")
    panel.press("Join")
    panel.check("and it may have no password", bool(panel.wait("Connected to Hidden one")))
    panel.press("Done")

    # Wild tapping with two fingers must not crash anything
    start = panel.starts()
    for _ in range(4):
        panel.open()  # one of the taps may have closed it
        end = time.time() + 3
        while time.time() < end:
            n = random.randrange(2)
            panel.fingers((f"finger {n} {random.randrange(1024)} {random.randrange(600)}", random.randrange(5, 60)),
                          (f"lift {random.randrange(2)}", random.randrange(5, 40)))
        panel.fingers(("lift 0", 50), ("lift 1", 200))
    alive = panel.any_view_to_list()
    if alive:
        panel.press("Other network")
        panel.type("still here")
    panel.check("12 seconds of wild tapping do no harm", alive and panel.typed("still here") and panel.starts() == start)
    print(*("        " + line for line in panel.ask("status") if line.startswith(("Memory", "Stacks"))), sep="\n")


if __name__ == "__main__":
    sys.exit(main())
