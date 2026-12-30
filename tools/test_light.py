"""Tests the light at night on the board (PRD U-8, M-2, chapter 12): the hours, a touch, the screen and the page that set it, and
the way of the home screen against image retention. Needs a debug build, takes about three minutes.

    test_light.py [--shots local]     --shots also saves pictures of the screen, which takes longer

The panel says what its lamps get. How that looks, only a person can see. The panel's own accounts and hours are set aside
meanwhile. Nobody should touch the panel.
"""
import argparse
import re
import sys
import time

from board import PORT, shot
from test_free_place import CLOSE, OPENING, Panel
from test_reports import HOUR, THU_22

MIDNIGHT = 1798218000                      # at the start of Saturday 26 December 2026 in Bangkok
NIGHT, BRIGHT = (6, 142), (10, 1023)       # step and power
LESS, MORE = 352, 688                      # the buttons of the screen "Light at night"
FROM, UNTIL, LIGHT = 146, 250, 354         # and its rows


def test(panel, picture):
    check, sees, page = panel.check, panel.sees, panel.page

    def at(hour, second=0):
        panel.ask(f"sandbox {MIDNIGHT + hour * HOUR + second}")

    def gets(what, wanted, seconds):
        """The lamps get this step and power within so many seconds"""
        end = time.time() + seconds
        while True:
            seen = tuple(map(int, re.search(r"step (\d+) of 10, power (\d+) of", "\n".join(panel.ask("status"))).groups()))
            if seen == wanted or time.time() > end:
                return check(what, seen == wanted, seen)

    def night(**values):
        return {"from": 46, "until": 14, "light": 6} | {k.strip("_"): v for k, v in values.items()}

    panel.begin()
    page("zone", zone="Asia/Bangkok", rule="<+07>-7")
    at(23, -8)
    panel.report("xa", 45, THU_22, email="xa@example.com")  # its tank says "xa"
    gets("before 23:00, there is the light of the day", BRIGHT, 1)
    gets("then it gets dim within 3 seconds", NIGHT, 12)
    picture("home")
    panel.tap(128, 350, up=OPENING)
    sees("a tap at night opens the details at once", "^details$", 1)
    gets("with the light of the day", BRIGHT, 1)
    panel.tap(*CLOSE, up=OPENING)
    closed = time.time()
    time.sleep(55)
    gets("which stays for a minute after the last touch", BRIGHT, 0)
    gets("and goes again", NIGHT, closed + 66 - time.time())
    panel.ask("dark 2")
    gets("dark on command", (0, 0), 1)
    gets("and then as before", NIGHT, 4)
    panel.ask("repair")
    time.sleep(3)
    gets("so it is after a repair of the display", NIGHT, 5)
    at(31, -5)
    gets("a moment before 07:00", NIGHT, 1)
    gets("the day begins", BRIGHT, 8)

    panel.tap(512, 300, down=3400, up=OPENING)
    panel.press("Light at night")
    sees("the settings lead to the light", r"^night$[^$]*^23:00$[^$]*^07:00$[^$]*^6 of 10$[^$]*^At night, a touch", 2)
    picture("night")
    panel.tap(LESS, LIGHT)
    gets("a step less is shown at once", (5, 90), 1)
    gets("for 5 seconds", BRIGHT, 7)
    for x, y in (LESS, FROM), (LESS, FROM), (MORE, UNTIL):
        panel.tap(x, y, up=60)
    sees("the hours go by halves", r"^22:00$[^$]*^07:30$[^$]*^5 of 10$", 1)
    state = page()[1]
    check("the page gets all that", state["night"] == night(from_=44, until=15, light=5), state["night"])

    status, state = page("night", **night(from_=30, until=30, light=3))
    check("and can change it", status == 200 and state["night"] == night(from_=30, until=30, light=3), (status, state.get("night")))
    gets("the panel shows its step", (3, 40), 1)
    sees("and says what that means", r"^15:00$[^$]*^15:00$[^$]*^3 of 10$[^$]*^Like this, the panel never gets dim\.$", 1)
    got = page("night", until=31)[1]["night"]
    check("what the page leaves out stays as it is on the panel", got == night(from_=30, until=31, light=3), got)
    got = [page("night", **night(**bad))[0] for bad in ({"from_": 48}, {"until": -1}, {"light": 0}, {"light": 11}, {"light": "6"})]
    check("what makes no sense: 400", got == [400] * 5, got)
    panel.home()

    def place(hour):
        at(hour)
        time.sleep(1.5)
        return next((x, y) for _, x, y, text in panel.look() if text == "xa")

    a, b = place(35), place(45)
    check("in these 10 hours, the picture goes 2 pixels to the right and 10 up", (b[0] - a[0], b[1] - a[1]) == (2, -10), (a, b))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/light-{name}.png"
            shot(panel.board, a)

    try:
        test(panel, picture)
    finally:
        panel.finish()
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
