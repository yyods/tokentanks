"""Tests the taps on the home screen, above all on a free place (PRD U-12), and what computers say once a minute (7.6): simulated
fingers on the panel, and a made-up computer that talks to it over Wi-Fi. Needs a debug build, takes about half a minute.

    test_free_place.py [--shots local]     --shots also saves pictures of the screen, which takes longer

The panel's own accounts are set aside meanwhile. Nobody should touch the panel.
"""
import argparse
import http.client
import json
import re
import sys
import time

from board import PORT, ROOT, shot
from test_reports import MON_09, NOW, THU_22, WED_08, report
from test_wifi_screen import OPENING, Panel as Fingers

CLOSE = 962, 44   # the × of every screen
FREE = 896, 300   # the fourth column of the home screen
PIN = "123456"    # while the panel's own accounts are set aside


class Panel(Fingers):
    def __init__(self, port):
        super().__init__(port)
        self.key = json.loads((ROOT / "local" / "reporter" / "config.json").read_text(encoding="utf-8-sig"))["key"]
        self.wait_for_server()

    def wait_for_server(self):
        end = time.time() + 30
        while not "".join(self.ask("server")).startswith("Running"):  # or nothing, see board.command()
            if time.time() > end:
                sys.exit("The panel takes no reports. Has it a network and the time?")
            time.sleep(0.5)
        self.address = re.search(r"connected, ([\d.]+)", "\n".join(self.ask("status")))[1]

    def post(self, path, body, key=None, method="POST"):
        """Returns the status and the answer"""
        c = http.client.HTTPConnection(self.address, 80, timeout=5)
        try:
            c.request(method, "/api/v1/" + path, body if isinstance(body, str) else json.dumps(body), {"Authorization": "Bearer " + (key or self.key)})
            answer = c.getresponse()
            return answer.status, answer.read()
        finally:
            c.close()

    def report(self, *what, **more):
        status, _ = self.post("usage", report(*what, **more))
        if status != 204:
            sys.exit(f"The panel did not take a report: {status}")

    def page(self, do=None, account=None, pin=PIN, **more):
        """What the settings page does: without `do`, it asks for the state. Returns the status and the answer"""
        c = http.client.HTTPConnection(self.address, 80, timeout=5)
        try:
            of = {"provider": "openai" if account == "xo" else "claude", "account": account} if account else {}
            c.request("POST" if do else "GET", "/api/v1/settings", json.dumps({"v": 1, "do": do} | of | more) if do else None, {"X-Pin": pin} if pin else {})
            answer = c.getresponse()
            return answer.status, json.loads(answer.read())
        finally:
            c.close()

    def sees(self, what, pattern, seconds=3):
        seen = self.wait(pattern, seconds)
        self.check(what, bool(seen), "" if seen else self.look())

    def check(self, what, ok, more=""):
        super().check(what, ok)
        if not ok and more != "":
            print("       ", str(more).replace(self.address, "<its address>"))


def test(panel, picture):
    check, sees = panel.check, panel.sees
    panel.begin(NOW)
    if not panel.wait("^home$"):
        sys.exit("The home screen is not there.")

    hello = {"v": 1, "computer": "x-laptop"}
    got = [panel.post("computer", hello, key="x" * len(panel.key))[0], panel.post("computer", hello, method="GET")[0],
           *(panel.post("computer", bad)[0] for bad in ("", "{", {"v": 2, "computer": "x-laptop"}, {"v": 1}))]
    check("a computer that says that it is there. With a wrong key: 401, with GET: 405, without a sense: 400", got == [401, 405] + [400] * 4, got)
    got = panel.post("computer", hello)
    check("rightly: 204, and not a word more", got == (204, b""), got)
    got = panel.post("computer", hello | {"computer": "laptop"})[0]
    check("a real computer has to wait: 503", got == 503, got)

    panel.tap(300, 450, up=OPENING)
    sees("before the first report, a tap anywhere opens the settings", "^settings$", 1)
    panel.tap(*CLOSE, up=OPENING)
    sees("× closes them", "^home$", 1)

    for r in (("xa", 100, MON_09), ("xb", 26, THU_22, "claude"), ("xo", 0, WED_08, "openai")):
        panel.report(*r, email=f"{r[0]}@example.com")
    sees("the fourth place is free", "^Free$[^$]*^tap to add$")
    picture("free")
    panel.tap(128, 350, up=OPENING)
    check("a tap on a tank opens its details", bool(panel.wait("^details$", 0)))
    panel.tap(*CLOSE, up=OPENING)
    panel.fingers(*[(f"finger 0 {860 + i * 15} 350", 12) for i in range(8)], ("lift 0", OPENING))
    panel.fingers(*[(f"finger 0 {860 + i * 5} 350", 30) for i in range(20)], ("lift 0", OPENING))
    check("a swipe over the free place opens nothing, fast or slow", bool(panel.wait("^home$", 0)))
    panel.tap(*FREE, down=1500, up=OPENING)
    check("nor a finger that rests there for a moment", bool(panel.wait("^home$", 0)))
    panel.tap(*FREE, down=3400, up=OPENING)
    check("after three seconds, it opens the settings", bool(panel.wait("^settings$", 0)))
    panel.tap(*CLOSE, up=OPENING)
    panel.tap(*FREE, up=OPENING)
    sees("so does a tap. Their page says how to add an account", "^settings$", 1)
    picture("settings")
    panel.tap(*CLOSE)
    panel.tap(*CLOSE, up=OPENING)
    check("a double tap on × opens nothing", bool(panel.wait("^home$", 0)))

    low = FREE[0], 546  # in the settings, there is "Choose Wi-Fi"
    panel.tap(*low)
    panel.tap(*low, up=OPENING)
    check("a double tap on the free place presses nothing on the next screen", bool(panel.wait("^settings$", 0)), panel.look()[0])
    panel.tap(*CLOSE, up=OPENING)

    panel.report("xc", 6, THU_22, email="xc@example.com")
    sees("a new account takes the free place", "^home$[^$]*^xc$")
    opened = []
    for x in (128, 384, 640, 896):
        panel.tap(x, 300, up=OPENING)
        opened.append(panel.look()[0][3])
        panel.tap(*CLOSE, up=OPENING)
    check("without a free place, a tap opens the details everywhere", opened == ["details"] * 4, opened)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/free-{name}.png"
            shot(panel.board, a)

    try:
        test(panel, picture)
    finally:
        panel.finish()
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
