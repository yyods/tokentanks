"""Tests the details of an account on the board (PRD U-9, D-7, 6.3): the design's sample week arrives over Wi-Fi, then
simulated fingers tap. Needs a debug build, takes about two minutes.

    test_details.py [--shots local]     --shots also saves pictures of the screen

The panel's own accounts and readings are set aside meanwhile. Nobody should touch the panel.
"""
import argparse
import random
import re
import sys
import time

from board import PORT, picture as screenshot, shot
from test_free_place import CLOSE, Panel
from test_reports import HOUR, MON_09, NOW, THU_22, TUE_14, WED_08, report, running
from test_wifi_screen import OPENING

DAY = 24 * HOUR
WEEK = 7 * DAY
TANKS = [(128, 350), (384, 350), (640, 350), (896, 350)]
ROWS = [(116, 75 + i * 150) for i in range(4)]
EMAILS = {"xa": "work@example.com", "xb": "work@example.org", "xc": "studio.two@example.com", "xo": "work@example.com"}
MAC, MINI, WINDOWS, ONE, TWO, THREE = "MacBook Pro", "Mini PC", "Windows laptop", "Workstation 1", "Workstation 2", "Workstation 3"
# The design's sample week: when each week ends, and at which hour of it how much was used, by whom
SAMPLE = {
    "xa": (THU_22, {}, [(-1, 0, MAC), (11, 0, MAC), (14, 8, MAC), (19, 19, ONE), (24, 26, MAC), (35, 26, MAC), (36.9, 32, MAC), (37, 36, ONE), (37.1, 38, WINDOWS), (38.47, 45, WINDOWS)]),
    "xb": (MON_09, {}, [(-1, 0, MINI), (6, 5, MINI), (12, 9, THREE), (24, 9, MINI), (32, 14, MINI), (48, 14, MINI), (54, 17, THREE), (72, 17, MINI), (80, 21, THREE), (100, 23, MINI), (106, 28, MINI), (123.4, 28, MINI)]),
    "xc": (TUE_14, {}, [(-1, 0, TWO), (7.9, 12, ONE), (8, 14, TWO), (20, 16, TWO), (28, 34, ONE), (44, 36, TWO), (52, 58, TWO), (68, 60, TWO), (76, 82, TWO), (90, 84, MAC), (94.5, 94, MAC)]),
    "xo": (WED_08, {"provider": "openai", "plan": "Pro 200", "banked_resets": 1},
           [(-1, 0, MAC), (4, 4, MAC), (10, 9, MAC), (15.9, 10, MAC), (26, 11, MAC), (34, 20, MAC), (39.9, 21, MAC), (50, 22, MAC), (58, 30, MAC), (63.9, 31, MAC), (72, 33, MAC), (76.4, 37, MAC)]),
}
# What the details say about them on Saturday at 12:30, from the top to the bottom
DETAILS = {
    "xa": ["work@example.com", "Ultra", "Runs out Monday 11:30", "3 days before it resets, if you keep this pace", "Mon 11:30", "time left",
           "45% used, by computer", MAC, "21%", ONE, "15%", WINDOWS, "9%",
           "Resets in", "5 days 9 h", "Your pace", "28% a day", "Safe pace", "10% a day", "Last report", "2 min ago"],
    "xb": ["work@example.org", "Ultra", "Lasts until it resets", "About 62% will be left then, if you keep this pace", "62% left", "time left",
           "28% used, by computer", MINI, "17%", THREE, "11%",
           "Resets in", "1 day 20 h", "Your pace", "5% a day", "Safe pace", "39% a day", "Last report", "6 min ago"],
    "xc": ["studio.two@example.com", "Ultra", "Runs out today 18:30", "3 days before it resets, if you keep this pace", "18:30", "time left",
           "94% used, by computer", TWO, "52%", ONE, "30%", MAC, "12%",
           "Resets in", "3 days 1 h", "Your pace", "24% a day", "Safe pace", "2% a day", "Last report", "just now"],
    "xo": ["OpenAI", "Pro 200, work@example.com", "Lasts until it resets", "About 19% will be left then, if you keep this pace", "19% left", "time left",
           "37% used, by day", "We", "10", "Th", "11", "Fr", "10", "Sa", "6", "Su", "Mo", "Tu", "We",
           "Resets in", "3 days 19 h", "Your pace", "12% a day", "Safe pace", "17% a day", "Last report", "6 min ago", "Banked resets", "1"],
}
ORDER = ["xb", "xc", "xa", "xo"]  # of their tanks: as their first reports come, with OpenAI last


def replay(panel, weeks, until=NOW):
    """The reports of all accounts, in the order of their times"""
    story = sorted((resets_at - WEEK + round(hour * HOUR), code, used, computer) for code, (resets_at, _, week) in weeks.items() for hour, used, computer in week)
    for at, code, used, computer in story:
        resets_at, more, _ = weeks[code]
        panel.ask(f"sandbox {at}")
        panel.report(code, used, resets_at if at >= resets_at - WEEK else resets_at - WEEK, **{
            "provider": "claude", "plan": "Ultra", "email": EMAILS[code], "live": True, "computer": computer, **more})
    panel.ask(f"sandbox {until}")


def details(panel):
    """All texts to the right of the strip that are not empty, without the chart's percentages and days"""
    rows = [(x, y, text) for _, x, y, text in panel.look()[1:] if x > 232 and text]
    return [text for x, y, text in rows if not (y in range(345, 365) or (x < 320 and 150 < y < 345))]


def is_home(panel):
    return panel.look()[0][3] == "home"


def tap_and_time(panel, place):
    """Returns after how many milliseconds the details were drawn"""
    panel.tap(*place, up=0)
    took = None
    for line in panel.board.lines(OPENING / 1000):
        panel.unanswered -= line.startswith(("@ok", "@error"))
        if m := re.search(r"Drawn (\d+) ms after", line):
            took = int(m[1])
    return took


class Picture:
    """A screenshot, to look at what the board draws itself: it has no texts there that "look" could print"""
    def __init__(self, panel):
        panel.look()  # the answers to the taps come first
        self.width, _, self.pixels = screenshot(panel.board)

    def color(self, x, y):
        """In the way that the firmware writes colors, as far as the display can tell them apart"""
        at = (round(y) * self.width + round(x)) * 3
        r, g, b = self.pixels[at:at + 3]
        return (r * 31 // 255 << 19) | ((g * 63 + 254) // 255 << 10) | ((b * 31 + 254) // 255 << 3)

    def count(self, color, xs, ys):
        return sum(near(self.color(x, y), color) for x in xs for y in ys)


BLUE, AMBER, RED, TINT, CARD, LINE, AXIS, PART = 0x308CE8, 0xF8B010, 0xD83C38, 0x484020, 0x181C20, 0xB8BCB8, 0x485058, 0x98A0A0


def near(color, wanted):
    return all(abs((color >> s & 255) - (wanted >> s & 255)) <= 12 for s in (16, 8, 0))


def is_blank(panel, start, end):
    """Is there a dashed outline between these two places in the chart, and nothing else at its edges?"""
    picture = Picture(panel)
    across = [near(picture.color(x, 166), AXIS) for x in range(start, end)]
    up = [near(picture.color(x, y), AXIS) for x in (start, end - 1) for y in range(180, 320) if x > start or y < 300]
    return all(0.5 < sum(side) / len(side) < 0.72 for side in (across, up)) and not any(near(picture.color(x, 166), AXIS) for x in (start - 3, end + 2))


def test_chart(panel):
    """PRD 6.6: the chart is 672 x 168 px for 7 days and 0 to 100%. This is work@example.com, 45% used after 38.5 hours."""
    picture = Picture(panel)
    X, Y = (lambda hour: 320 + 4 * hour), (lambda used: 166 + 1.68 * used)
    week = SAMPLE["xa"][2]
    wrong = [f"level at hour {h}" for h, used, _ in week if 0 < h < 34 and not near(picture.color(X(h), Y(used)), AMBER)]
    wrong += [f"area at hour {h}" for h in range(2, 34, 4) if not near(picture.color(X(h), 300), TINT)]
    wrong += [f"nothing above hour {h}" for h in (16, 24, 32) if not near(picture.color(X(h), 166 + h / 2), CARD)]
    wrong += [f"time-left line at hour {h}" for h in range(40, 168, 8) if not near(picture.color(X(h), 166 + h), LINE)]
    wrong += [f"axis at hour {h}" for h in range(44, 164, 8) if h not in range(80, 90) and not near(picture.color(X(h), 334), AXIS)]
    wrong += [f"dot, {dx} {dy}" for dx, dy in ((0, 0), (5, 0), (-5, 0), (0, 5), (0, -5)) if not near(picture.color(X(38.5) + dx, Y(45) + dy), AMBER)]
    wrong += [f"rim, {dx} {dy}" for dx, dy in ((10, 0), (0, 10), (-7, 7)) if not near(picture.color(X(38.5) + dx, Y(45) + dy), CARD)]
    # The forecast: from the dot to a ring at 0%, at 100 / 45 of the time, in short dashes
    end = 38.5 * 100 / 45
    on = [near(picture.color(X(38.5 + (end - 38.5) * i / 400), Y(45 + 55 * i / 400)), AMBER) for i in range(30, 390)]
    wrong += [f"forecast: {sum(on)} of {len(on)}"] if not 0.3 < sum(on) / len(on) < 0.7 else []
    wrong += [f"ring, {dx} {dy}" for dx, dy, color in ((0, 0, CARD), (5.5, 0, AMBER), (-5.5, 0, AMBER), (0, -5.5, AMBER), (0, 5.5, AMBER), (0, -9, CARD), (9, 0, CARD))
              if not near(picture.color(X(end) + dx, Y(100) + dy), color)]
    wrong += ["something after the forecast"] if any(near(picture.color(x, y), AMBER) for x in range(round(X(end)) + 8, 992, 3) for y in range(176, 330, 3)) else []
    panel.check("the chart: level, area, time-left line, dot, forecast and ring are where they belong", not wrong, wrong)

    places = {text: (x, y) for _, x, y, text in panel.look()[1:] if x > 232}
    lines = DETAILS["xa"][DETAILS["xa"].index(MAC):]
    wrong = [(name, value) for name, value in zip(lines[::2], lines[1::2]) if places[name][1] != places[value][1] or places[name][0] > places[value][0]]
    panel.check("each number stands beside its name", not wrong, wrong)
    # 184 px are 100%. Of a level that reaches beyond the time-left line, the 8 px around that line are missing
    strip = [picture.count(color, range(24, 208), [126 + i * 150]) for i, color in enumerate((BLUE, RED, AMBER, BLUE))]
    panel.check("the bars in the strip are as long as the levels", strip == [132 - 8, 11, 101, 116 - 8], strip)
    lying = [picture.count(PART, range(456, 560), [439 + i * 36]) for i in range(3)]
    panel.tap(*ROWS[3], up=OPENING)
    picture = Picture(panel)
    standing = [picture.count(PART, [281 + i * 44], range(446, 535)) for i in range(8)]
    panel.check("the bars of the computers, and of OpenAI's days", lying == [72, 51, 30] and standing == [73, 80, 73, 43, 0, 0, 0, 0], (lying, standing))


def test_taps(panel, picture):
    """Acceptance test 14"""
    check = panel.check
    times = []
    for i, code in enumerate(ORDER):
        times.append(tap_and_time(panel, TANKS[i]))
        seen = details(panel)
        check(f"a tap on tank {i + 1}: the details of that account", seen == DETAILS[code], seen)
        picture(code)
        panel.tap(*CLOSE, up=OPENING)
        check("× closes them", is_home(panel))
    check("each was drawn less than 180 ms after the tap", None not in times and max(times) < 180, times)
    print(f"        {sorted(times)} ms, and up to 17 ms more until the display shows it")

    panel.tap(*TANKS[0])
    panel.tap(*TANKS[0], up=OPENING)
    check("a double tap on a tank: the same", details(panel) == DETAILS["xb"], details(panel))
    times = [tap_and_time(panel, ROWS[i]) for i in (2, 1, 3)]
    check("a tap in the strip: another account", details(panel) == DETAILS["xo"], details(panel))
    check("faster still", None not in times and max(times) < 130, times)
    panel.tap(*ROWS[2])
    panel.tap(*ROWS[2], up=OPENING)
    check("a double tap in the strip: also just that account", details(panel) == DETAILS["xa"], details(panel))
    names = [text for _, x, y, text in panel.look() if x < 232 and "%" in text]
    check("all four accounts stay in sight", names == ["72%", "6%", "55%", "63%"], names)
    for x, y in ((500, 80), (600, 250), (700, 480), (980, 560)):
        panel.tap(x, y)
    panel.fingers(*[(f"finger 0 116 {80 + i * 25}", 12) for i in range(12)], ("lift 0", OPENING))
    check("taps beside the strip and a swipe over it change nothing", details(panel) == DETAILS["xa"], details(panel))
    panel.tap(*ROWS[2], up=OPENING)
    check("a tap on the account that is open: home", is_home(panel))
    panel.tap(*TANKS[3], up=OPENING)
    panel.tap(*CLOSE)
    panel.tap(*CLOSE, up=OPENING)
    check("a double tap on ×: home too", is_home(panel))
    panel.tap(*TANKS[1], down=3400, up=OPENING)
    check("a finger that rests on a tank for three seconds still opens the settings", panel.look()[0][3] == "settings")
    panel.tap(*CLOSE, up=OPENING)


def test_minute(panel, picture):
    """Nobody touches the panel for a minute. Meanwhile, an account lives through its week."""
    check = panel.check
    panel.tap(*TANKS[2], up=OPENING)
    start = time.time()

    def says(what, *expected, name=None):
        """The new texts are there within a second"""
        def find(rows):
            texts = [text for _, x, _, text in rows if x > 232]
            return all(text in texts for text in expected)
        check(what, bool(panel.until(find, 1)), details(panel))
        if name:
            picture(name)

    def used(percent, at, resets_at=THU_22, computer=MAC):
        panel.ask(f"sandbox {at}")
        panel.report("xa", percent, resets_at, plan="Ultra", email=EMAILS["xa"], live=True, computer=computer)

    used(48, NOW + 300, computer=ONE)
    says("a new report shows at once", "48% used, by computer", "18%", "just now")
    used(2, NOW + 3 * HOUR, computer=MINI)
    says("an early reset: its split and pace start again (acceptance test 15)", "2% used, by computer", MINI, "2%", "Your pace", "2% in 1 min", name="early")
    used(9, NOW + 14 * HOUR, computer=ONE)
    says("and add up", "9% used, by computer", ONE, "7%", MINI, "2%")
    used(100, NOW + 3 * DAY, computer=ONE)
    says("nothing left, and nobody saw how it was used", "Nothing left", "It resets on Thursday at 22:00", "100% used, by computer", ONE, "7%", "not recorded", "91%", name="nothing")
    panel.ask(f"sandbox {NOW + 5 * DAY}")
    says("a day without a report", "No report for 2 days", "no report|since Tue 12:30", name="old")
    check("an outline shows since when", is_blank(panel, 320 + 442, 992))  # Tuesday 12:30 is hour 110.5 of this week
    panel.ask(f"sandbox {THU_22 + HOUR}")
    says("after the reset", "Was reset today 22:00", "no report|since Tue 12:30", name="reset")
    check("and then there is one for the whole new week", is_blank(panel, 320, 992))
    used(3, THU_22 + 5 * HOUR, THU_22 + WEEK, computer=MAC)
    says("a new week", "New week", "3% used, by computer", MAC, "3%", name="new")
    panel.ask("clear xa")
    says("and after \"Clear this week\"", "Waiting for the next report", name="cleared")
    used(5, THU_22 + 6 * HOUR, THU_22 + WEEK, computer=MAC)
    says("nobody knows who used what is reported next", "5% used, by computer", "not recorded", "5%")
    check("reports are no touch, and a minute is not over", not is_home(panel) and time.time() - start < 58, time.time() - start)
    time.sleep(max(0, start + 58 - time.time()))
    still = not is_home(panel)
    while not is_home(panel) and time.time() < start + 70:
        time.sleep(0.2)
    took = time.time() - start
    check("after a minute without a touch, the home screen comes back", still and 58 < took < 62, took)


def test_places(panel):
    """The places move when an account comes. The one that is open stays open."""
    check = panel.check
    panel.ask("sandbox off")
    panel.begin(NOW)
    replay(panel, {code: SAMPLE[code] for code in ("xa", "xo")})
    time.sleep(OPENING / 1000)  # the home screen may have come only now
    panel.tap(*TANKS[0], up=OPENING)
    panel.report("xb", 28, MON_09, email=EMAILS["xb"])
    names = [text for _, x, _, text in panel.look() if x < 232]
    check("another account comes: it stands in the strip", bool(panel.until(lambda rows: any(t == "@example.org" for _, x, _, t in rows if x < 232), 1)), names)
    check("and the open one stays open", details(panel) == DETAILS["xa"], details(panel))
    panel.tap(*ROWS[3], up=OPENING)
    check("a tap on the free place: the settings", panel.look()[0][3] == "settings")
    panel.tap(*CLOSE, up=OPENING)
    check("and × leads home", is_home(panel))
    panel.tap(*TANKS[2], up=OPENING)
    panel.ask("sandbox off")
    check("an account that is gone: home", bool(panel.until(lambda rows: rows[0][3] == "home", 1)), panel.look()[0])


def test_wild(panel):
    """Taps anywhere, while numbers change, are cleared, and the week ends"""
    def status(pattern):
        return int(re.search(pattern, "\n".join(panel.ask("status")))[1])
    panel.ask("sandbox off")
    panel.begin(NOW)
    replay(panel, SAMPLE)
    start, free = status(r"start number (\d+)"), status(r"(\d+) kB inside")
    for i in range(20):
        panel.tap(*TANKS[i % 4], up=OPENING)
        panel.tap(*CLOSE, up=OPENING)
    now = status(r"(\d+) kB inside")
    panel.check(f"20 times open and closed: {free} kB free before, {now} kB after", is_home(panel) and now > free - 8)
    end, opened = time.time() + 10, 0
    while time.time() < end:
        for _ in range(8):
            panel.fingers((f"finger 0 {random.randrange(1024)} {random.randrange(600)}", random.randrange(5, 60)), ("lift 0", random.randrange(5, 40)))
        code = random.choice(ORDER)
        if random.random() < 0.3:
            panel.ask("clear " + code)
        panel.ask(f"sandbox {NOW + random.randrange(5 * DAY)}")
        panel.post("usage", report(code, random.randrange(101), SAMPLE[code][0], "openai" if code == "xo" else "claude",
                                   email=EMAILS[code], computer=random.choice((MAC, MINI, ONE)), live=True))  # taken or not
        opened += not is_home(panel)
    panel.check("10 seconds of wild tapping do no harm", status(r"start number (\d+)") == start and opened > 2, opened)
    stacks = next(line for line in panel.ask("status") if line.startswith("Stacks"))
    panel.check("each task still has more than 1 kB of stack that it has never used", min(map(int, re.findall(r" (\d+)", stacks))) > 1024)
    print("       ", stacks)


def own_readings(panel):
    """Of the panel's own accounts: how many there are, and how many of them are in flash"""
    found = re.findall(r"^\S+ \w +(\w+) .*?(\d+) readings, (\d+) in flash", "\n".join(panel.ask("accounts")), re.M)
    return {code: (int(count), int(saved)) for code, count, saved in found}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            panel.look()
            a.file = f"{a.shots}/details-{name}.png"
            shot(panel.board, a)

    before = own_readings(panel)
    try:
        panel.begin(NOW)
        replay(panel, SAMPLE)
        test_taps(panel, picture)
        panel.tap(*TANKS[2], up=OPENING)
        test_chart(panel)
        panel.tap(*CLOSE, up=OPENING)
        while running(panel) < 121:  # the panel may have started just before. Then it would not complain yet about old numbers
            time.sleep(1)
        test_minute(panel, picture)
        test_places(panel)
        test_wild(panel)
    finally:
        panel.finish()
    panel.wait_for_server()
    after = own_readings(panel)
    kept = any(saved for _, saved in before.values()) and all(after.get(code, (0, 0))[0] >= saved for code, (_, saved) in before.items())
    panel.check(f"the panel's own readings are still there after the restart: {len(before)} accounts", kept, (before, after))
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
