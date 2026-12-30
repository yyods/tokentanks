"""Sends made-up reports to the board over Wi-Fi and checks its answers and its screen. Then restarts it and checks that
its own accounts are still there. Needs a debug build, takes about three minutes.

    test_reports.py [--shots local]     --shots also saves pictures of the home screen

The panel's own accounts are set aside for the made-up ones. The rules have their own tests: tools/test_firmware.ps1.
At the end, the panel's clock is compared with that of this computer, so both have to be in the same time zone (settings page).
"""
import argparse
import hmac
import http.client
import json
import re
import secrets
import socket
import sys
import threading
import time
from datetime import datetime, timedelta

from board import PORT, ROOT, Board, command, shot

NOW = 1798263000  # Saturday 26 December 2026, 12:30 in Bangkok
HOUR, DAY = 3600, 86400
THU_22, MON_09, TUE_14, WED_08 = 1798729200, 1798423200, 1798527600, 1798592400
# Two differ only after the @, one is too long for its place, and the first one is used for Claude and OpenAI
EMAILS = {"xa": "work@example.com", "xb": "work@example.org", "xc": "somebody.with.a.long.name@department.example.com", "xo": "work@example.com"}


class Panel:
    def __init__(self, port):
        self.board, self.failed = Board(port), 0
        self.key = json.loads((ROOT / "local" / "reporter" / "config.json").read_text(encoding="utf-8-sig"))["key"]
        self.wait_for_server()
        self.address = re.search(r"connected, ([\d.]+)", "\n".join(self.ask("status")))[1]

    def wait_for_server(self):
        end = time.time() + 30
        while not "".join(self.ask("server")).startswith("Running"):  # or nothing, see board.command()
            if time.time() > end:
                sys.exit("The panel takes no reports. Has it a network and the time?")
            time.sleep(0.5)

    def ask(self, text):
        answer = command(self.board, text)
        if answer[-1] != "ok":
            sys.exit(f"{text}: {answer[-1]}")
        return answer[:-1]

    def touch(self, x, y):
        """A short tap. Returns the texts that are on the screen after it"""
        self.ask(f"finger 0 {x} {y}")
        time.sleep(0.04)
        self.ask("lift 0")
        time.sleep(0.8)
        rows = [line.split(" ", 3) for line in self.ask("look")]
        return [row[3] for row in rows if len(row) > 3]

    def colors(self):
        """Of the tanks, from left to right"""
        return re.findall(r"% used, \S+ (\w+), ", "\n".join(self.ask("accounts")))

    def check(self, what, ok, more=""):
        self.failed += not ok
        print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f"  {more}".replace(self.address, "<its address>")), flush=True)

    def send(self, body, key=None, method="POST", path="/api/v1/usage", scheme="Bearer "):
        """Returns the status, or what went wrong"""
        c = http.client.HTTPConnection(self.address, 80, timeout=5)
        try:
            headers = {} if key == "" else {"Authorization": scheme + (key or self.key)}
            c.request(method, path, body if isinstance(body, (str, bytes)) else json.dumps(body, ensure_ascii=False).encode(), headers)
            return c.getresponse().status
        except OSError as e:
            return type(e).__name__
        finally:
            c.close()

    def proof(self, message):
        """What a computer asks before it trusts the panel (7.3), without the key. Returns the status and the proof"""
        c = http.client.HTTPConnection(self.address, 80, timeout=5)
        try:
            c.request("POST", "/api/v1/proof", message if isinstance(message, str) else json.dumps(message))
            answer = c.getresponse()
            text = answer.read()
            return answer.status, json.loads(text)["proof"] if text else ""
        finally:
            c.close()

    def screen(self):
        """The texts in the bar at the top, and those in each of the four columns from top to bottom"""
        bar, columns = [], [[], [], [], []]
        for line in self.ask("look"):
            kind, x, y, *text = line.split(" ", 3)
            if kind == "text" and text and text[0]:
                (bar if int(y) < 50 else columns[int(x) // 256]).append((int(y), text[0]))
        return [text for _, text in bar], [[text for _, text in sorted(c)] for c in columns]

    def shows(self, what, *columns, bar=None):
        time.sleep(0.4)  # the screen looks for news five times a second
        seen_bar, seen = self.screen()
        if bar and seen_bar[2:] == ["The new version is installed"] and (not bar[2:] or bar[2].startswith(("Updated", "Getting the numbers"))):
            bar = bar[:2] + seen_bar[2:]  # for an hour after an update (PRD 6.1)
        self.check(what, all(set(want) <= set(got) for want, got in zip(columns, seen)) and bar in (None, seen_bar), (seen_bar, seen))


def running(panel):
    """Seconds since the panel has started. In the first two minutes, old numbers are no trouble yet (PRD 6.1)"""
    h, m, s = re.search(r"(\d+):(\d\d):(\d\d), start number", "\n".join(panel.ask("status"))).groups()
    return int(h) * HOUR + int(m) * 60 + int(s)


def report(code, used, resets_at, provider="claude", **more):
    return {"v": 1, "provider": provider, "account": code, "computer": "test", "weekly": {"used_percentage": used, "resets_at": resets_at},
            **({"email": EMAILS[code]} if code in EMAILS else {}), **more}


def test(panel, picture):
    send, check, shows = panel.send, panel.check, panel.shows
    panel.ask("sandbox off")  # in case an earlier test was cut off
    panel.ask(f"sandbox {NOW}")
    good = report("xa", 45, THU_22)
    for what, key in ("no key", ""), ("a wrong key", "x" * len(panel.key)), ("the beginning of the key", panel.key[:-1]), ("more than the key", panel.key + "x"), ("a very long key", "x" * 400):
        got = send(good, key)
        check(f"{what}: 401", got == 401, got)
    got = [send(good, scheme=s) for s in ("", "Basic ", "bearer")]
    check("the key alone, or in another form: 401", got == [401] * 3, got)
    riddles = [secrets.token_hex(n) for n in (16, 32, 20)]
    got = [panel.proof({"v": 1, "riddle": r}) for r in riddles]
    check("the panel proves that it knows the key", got == [(200, hmac.new(panel.key.encode(), r.encode(), "sha256").hexdigest()) for r in riddles])
    got = [panel.proof(m)[0] for m in ("", "{", {"v": 1}, *({"v": v, "riddle": r} for v, r in [(2, riddles[0]), (1, riddles[0][1:]), (1, riddles[1] + "0"), (1, "x" * 32), (1, 7)]))]
    check("riddles that make no sense: 400", got == [400] * 8, got)
    check("nothing of that has arrived", " xa " not in "".join(panel.ask("accounts")[:-1]))
    got = send("", path="/api/v1/other"), send("", path="/favicon.ico", method="GET"), send("", method="GET"), send("", path="/")
    check("other addresses: 404, other methods: 405", got == (404, 404, 405, 405), got)
    bad = {"nothing": "", "no JSON": "{", "another version": good | {"v": 2}, "101%": report("xa", 101, THU_22),
           "a time in milliseconds": report("xa", 45, THU_22 * 1000), "no nickname": good | {"computer": ""}, "a list": [good],
           "text after the end": json.dumps(good) + "x"}
    got = {name: send(body) for name, body in bad.items()}
    check("reports that make no sense: 400", set(got.values()) == {400}, got)
    got = [send(json.dumps(good) + " " * n) for n in (2000, 1_000_000)]  # the panel hangs up, often before the 400 can be read
    check("far too long ones: 400, or the connection ends", not {204, "TimeoutError"} & set(got), got)

    check("a test is accepted", send(report("test", 45, NOW + 3 * DAY, test=True)) == 204)
    time.sleep(0.4)
    seen = sum(panel.screen()[1], [])
    check("and changes nothing", "Now set up the first computer" in seen, seen)
    shows("the bar shows the time and the date", bar=["12:30", "Sat 26 Dec"])
    # Its week is over, so the panel would not keep it, even if it had just restarted and the made-up accounts were gone
    check("a real account is told to come later", send(report("ab12cd", 45, NOW - DAY)) == 503)

    start = time.time()
    got = [send(report("xo", 37, WED_08, "openai", live=True)), send(good), send(report("xb", 28, MON_09)), send(report("xc", 94, TUE_14))]
    check("four accounts are accepted", got == [204] * 4, got)
    check("and wait to be saved", "Not saved yet" in "".join(panel.ask("accounts")))
    shows("and stand in the right order", ["work", "@example.com", "55", "%", "left", "resets", "Thu 22:00"], ["work", "@example.org", "72", "Mon 09:00"],
          ["6", "Tue 14:00"], ["OpenAI", "work", "63", "Wed 08:00"], bar=["12:30", "Sat 26 Dec", "Updated just now"])
    print(f"        after {time.time() - start:.1f} s")
    long = panel.screen()[1][2][:2]
    check("an address that is too long ends with dots", bool(re.fullmatch(r"somebody\..+\.\.\.\n@depart.+\.\.\.", "\n".join(long))), long)
    picture("sample")
    check("a fifth has no place: 409", send(report("xe", 1, NOW + DAY)) == 409)
    check("but its test is accepted", send(report("xe", 1, NOW + DAY, test=True)) == 204)
    check("an old number is accepted", send(report("xa", 40, THU_22)) == 204)
    check("the numbers of another account are not: 422", send(report("xa", 28, MON_09)) == 422)
    check("nor is an unknown time", send(report("xa", 28, NOW + DAY)) == 422)
    shows("and none of these changes a tank", ["55", "Thu 22:00"], ["72", "Mon 09:00"], ["6"], ["63"])
    check("the panel remembers under which name they came", "sent as xa from test" in "".join(panel.ask("accounts")))
    check("a live number that is clearly lower counts", send(report("xa", 10, THU_22, live=True)) == 204)
    check("OpenAI's newest counts", send(report("xo", 0, NOW + 7 * DAY, "openai", live=True)) == 204)
    shows("both can be seen", ["90"], [], [], ["100", "starts", "on first use"])

    news = lambda text: text if running(panel) >= 120 else "Getting the numbers"  # the test after this one waits for that
    for minutes, first, says, colors in (20, "resets", "Updated 20 min ago", None), (22, "as of 12:30", "Updated 22 min ago", None), (59, "as of 12:30", "Updated 59 min ago", None), (61, "as of 12:30", "No report for 1 h", {"gray"}):
        panel.ask(f"sandbox {NOW + minutes * 60}")
        shows(f"{minutes} minutes later", [first], [first], [first], bar=[f"{12 + (30 + minutes) // 60}:{(30 + minutes) % 60:02}", "Sat 26 Dec", news(says) if colors else says])
        got = panel.colors()
        check("all gray" if colors else "in their colors", len(got) == 4 and (set(got) == colors if colors else "gray" not in got), got)
    panel.ask(f"sandbox {TUE_14 + 2 * HOUR}")  # three days without a report
    shows("later, the tanks say how old they are", ["as of Sat 12:30", "resets Thu 22:00"], ["–", "Reset", "reset", "Mon 09:00"], ["–", "Reset", "today 14:00"], ["starts on first use"],
          bar=["16:00", "Tue 29 Dec", news("No report for 3 days")])
    picture("states")
    check("a new week begins with its first report", send(report("xb", 2, MON_09 + 7 * DAY)) == 204)
    shows("on the screen too", [], ["98", "resets", "Mon 09:00"], bar=["16:00", "Tue 29 Dec", "Updated just now"])

    # Many computers at once, and some that only open a connection
    lazy = [socket.create_connection((panel.address, 80), timeout=5) for _ in range(10)]
    start = time.time()
    got = send(report("xb", 3, MON_09 + 7 * DAY))
    check("ten open connections block nobody", got == 204 and time.time() - start < 0.5, (got, time.time() - start))
    for s in lazy:
        s.close()
    for what, body in ("header", ""), ("body", "\r\n{"):
        with socket.create_connection((panel.address, 80), timeout=5) as s:
            s.sendall(f"POST /api/v1/usage HTTP/1.1\r\nHost: panel\r\nContent-Length: 100\r\n{body}".encode())
            time.sleep(0.1)
            start = time.time()
            got = send(report("xb", 3, MON_09 + 7 * DAY))
            check(f"a computer that stops in the middle of the {what} holds up the others for a second at most",
                  got == 204 and time.time() - start < 1.3, (got, time.time() - start))
    with socket.create_connection((panel.address, 80), timeout=5) as s:
        s.sendall(b"GET / HTTP/1.1\r\nHost: panel\r\nContent-Length: 1000000\r\n\r\n")
        start = time.time()
        got = send(report("xb", 3, MON_09 + 7 * DAY))
        check("nor does one that announces a million characters", got == 204 and time.time() - start < 1.3, (got, time.time() - start))

    def slowly(s, sends, pause):
        """A connection that sends its message or takes the answers bit by bit, until the panel or the test has had enough"""
        with s:
            try:
                for c in b"POST /api/v1/usage HTTP/1.1\r\nHost: panel\r\nX-Nothing: " + b"x" * 1000:
                    if stop.wait(pause) or not (s.send(bytes([c])) if sends else s.recv(100)):
                        break
                    moved.append(c)
            except OSError:
                pass
        ended.append(not stop.is_set())

    for what, sends, pause in ("sends a letter every 0.4 seconds", True, 0.4), ("sends one every 0.05 seconds", True, 0.05), ("hardly reads the answers", False, 0.4):
        stop, moved, ended = threading.Event(), [], []
        s = socket.socket()
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1000)  # before it connects. Otherwise the panel may send a lot at once
        s.settimeout(5)
        s.connect((panel.address, 80))
        if not sends:
            s.sendall(b"GET / HTTP/1.1\r\nHost: panel\r\n\r\n" * 20)
        helper = threading.Thread(target=slowly, args=(s, sends, pause))
        helper.start()
        worst, end = 0, time.time() + 6
        while time.time() < end:
            start = time.time()
            got = send(report("xb", 3, MON_09 + 7 * DAY))
            worst = max(worst, time.time() - start)
            if got != 204:
                break
            time.sleep(0.1)
        stop.set()
        helper.join()
        check(f"one that {what} holds up nobody for longer than a computer waits", got == 204 and worst < 4 and moved and (ended[0] or not sends),
              (got, worst, len(moved), ended))
        print(f"        at most {worst:.1f} s. The panel {'ended it' if ended[0] else 'let it go on'}")
    times = []
    for i in range(40):
        start = time.time()
        got = send(report("xb", 4 + i / 10, MON_09 + 7 * DAY))
        times.append(time.time() - start)
        if got != 204:
            check(f"report {i} of 40 in a row", False, got)
    shows("40 reports in a row arrive", [], ["92"])
    print(f"        {sorted(times)[len(times) // 2] * 1000:.0f} ms each, at most {max(times) * 1000:.0f} ms")


def restart(panel):
    """PRD D-6: the last known values survive, with their original times. This cuts no power, but nothing else is kept either."""
    def own():
        """The accounts without what changes with the time, and their colors"""
        lines = [re.fullmatch(r"(.+% used), \S+ (\w+), .+?; (.+)", line) for line in panel.ask("accounts")]
        return [m[1] + "; " + m[3] for m in lines if m], [m[2] for m in lines if m]

    end = time.time() + 5
    while "All saved" not in "".join(panel.ask("accounts")) and time.time() < end:
        time.sleep(0.5)
    before, colors = own()
    if not before:
        return print("        The panel has no accounts of its own yet, so this could not be tested: do they survive a restart?")
    panel.board.restart()
    start = time.time()
    on = next((time.time() - start for line in panel.board.lines(10) if "The home screen is on" in line), None)
    panel.check("after a restart, the home screen is on within 5 seconds", on and on < 5, on)
    after, gray = own()
    for _ in range(5): # the readings come from a file, a moment later than the accounts
        if after != before:
            time.sleep(0.2)
            after, gray = own()
    panel.check("with the same accounts and their original times", after == before, (before, after))
    panel.check("but gray, because the panel does not know the time yet", set(gray) <= {"gray", "empty"}, gray)
    bar = panel.screen()[0]
    panel.check("and the bar says so", bar[0] == "--:--" and bar[1] in ("Connecting to Wi-Fi", "Getting the time"), bar)
    print(f"        after {on or 0:.1f} s")
    panel.wait_for_server()
    panel.check("then in their colors", own()[1] == colors, (colors, own()[1]))
    print(f"        after {time.time() - start:.1f} s, and takes reports again")
    time.sleep(0.4)
    bar, now = panel.screen()[0], datetime.now()  # both in the same time zone
    clocks = [[f"{t:%H:%M}", f"{t:%a} {t.day} {t:%b}"] for t in (now + timedelta(seconds=s) for s in (-20, 0, 20))]  # a computer was once 8 s behind
    panel.check("the bar shows the same time and date as this computer", bar[:2] in clocks, (bar, clocks))

    # The panel was off for two hours. That is no trouble yet: the reporters only have to find it again
    panel.ask(f"sandbox {NOW}")
    panel.send(report("xa", 45, THU_22))
    panel.ask(f"sandbox {NOW + 2 * HOUR}")
    early = running(panel) < 110
    panel.shows("in its first two minutes, the bar does not complain about old numbers", ["55", "as of 12:30"], bar=["14:30", "Sat 26 Dec", "Getting the numbers"])
    texts = panel.touch(128, 350)
    panel.check("nor do the details", {"Getting the numbers", "The numbers are from 12:30"} <= set(texts), texts)
    panel.touch(954, 56)
    while running(panel) < 121:
        time.sleep(1)
    panel.ask(f"sandbox {NOW + 2 * HOUR + 5}")  # the panel shifts its clock by whole seconds
    panel.shows("after that it does", ["55", "as of 12:30"], bar=["14:30", "Sat 26 Dec", "No report for 2 h"])
    panel.check("and the tank is gray all the time", early and panel.colors() == ["gray"], (early, panel.colors()))
    panel.ask("sandbox off")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/home-{name}.png"
            shot(panel.board, a)

    try:
        test(panel, picture)
    finally:
        panel.ask("sandbox off")
    print("\n".join(panel.ask("server")))
    restart(panel)
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
