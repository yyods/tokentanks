"""Tests the way to the owner's server on the board (PRD 7.10): the question on the panel, the line over SSH, reports through it,
a login there that ends (U-13), and a line that breaks. Needs a debug build, and Ubuntu 22.04 or 24.04 as the default Linux in WSL,
for a real SSH server: that server does not start in 26.04. Takes about two and a half minutes.

    test_server.py [--shots local]     --shots also saves pictures of the screen
    test_server.py --soak 30           for so many minutes, one connection after the other, with a look at the memory

The panel's own accounts and its own server are set aside meanwhile. For a server called "test", the panel does not call: it waits
for this program, which leads the line to an SSH server on this computer and plays the reporter there. Nobody should touch the panel.
"""
import argparse
import json
import pathlib
import re
import socket
import subprocess
import sys
import threading
import time

from board import PORT, shot
from test_free_place import CLOSE, Panel
from test_line import in_wsl, wsl
from test_reports import DAY, HOUR, MON_09, NOW, THU_22, report
from test_wifi_screen import OPENING

DOOR, SSHD, REPORTER = 5022, 22100, 22101  # ports: of the panel, and in WSL

# What the panel's key starts there. It leads the line on to this program
RELAY = f"""#!/usr/bin/env python3
import os, socket, threading, time
print("Something that a shell says", flush=True)
door = socket.socket()
door.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
for i in range(50):
    try: door.bind(("127.0.0.1", {REPORTER})); break
    except OSError: time.sleep(0.1)
door.listen(1)
door.settimeout(20)
while True:  # when the computer is busy, this program can have turned to the next connection already
    line, _ = door.accept()
    line.settimeout(5)
    try:
        line.sendall(b"here\\n")
        if line.recv(6) == b"hello\\n": break
    except OSError: pass
    line.close()
line.settimeout(None)
door.close()
def up():
    while data := os.read(0, 65536): line.sendall(data)
    os._exit(0)
threading.Thread(target=up, daemon=True).start()
while data := line.recv(65536): os.write(1, data)
"""


class Bridge(threading.Thread):
    """Leads the panel's line to the SSH server, again and again. It can also break it, or leave the
    panel waiting (away)"""
    def __init__(self, address):
        super().__init__(daemon=True)
        self.address, self.open, self.lines, self.bytes, self.damage, self.away, self.sockets = address, True, 0, 0, False, False, []
        self.start()

    def run(self):
        while self.open:
            try:
                panel = None if self.away else socket.create_connection((self.address, DOOR), timeout=5)
            except OSError:
                panel = None
            if not panel:
                time.sleep(0.2)
                continue
            try:
                server = socket.create_connection(("127.0.0.1", SSHD), timeout=5)
            except OSError:
                panel.close()
                print("The SSH server in WSL does not answer.")
                return
            self.sockets = [panel, server]
            for s in self.sockets:
                s.settimeout(None)
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.lines += 1
            up = threading.Thread(target=self.lead, args=(panel, server, False), daemon=True)
            up.start()
            self.lead(server, panel, True)
            up.join()
            panel.close(), server.close()

    def lead(self, a, b, to_panel):
        try:
            while data := a.recv(65536):
                self.bytes += len(data)
                if to_panel and self.damage:
                    self.damage, data = False, data[:-1] + bytes([data[-1] ^ 1])
                b.sendall(data)
        except OSError:
            pass
        self.cut()

    def cut(self):
        for s in self.sockets:
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


class Reporter:
    """The one on the server. It speaks as reporter/link.go does"""
    def __init__(self, seconds=25):
        end = time.time() + seconds
        while True:  # for a moment, Windows also leads a connection to a program in WSL that has just ended
            try:
                self.line = socket.create_connection(("127.0.0.1", REPORTER), timeout=2)
            except OSError:
                self.line = None
            try:
                if self.line and self.line.recv(5) == b"here\n":
                    self.line.sendall(b"hello\n")
                    break
            except OSError:
                pass
            if self.line:
                self.line.close()
            if time.time() > end:
                raise TimeoutError("The panel has not come to the reporter.")
            time.sleep(0.05)
        self.line.settimeout(0.05)
        self.rest = b""
        self.say(f"TokenTanks 1 {int(time.time())}")

    def say(self, text):
        self.line.sendall(text.encode() + b"\n")

    def hears(self, seconds):
        """The next answer of the panel"""
        end = time.time() + seconds
        while True:
            if b"\n" in self.rest:
                line, self.rest = self.rest.split(b"\n", 1)
                return line.decode()
            if time.time() > end:
                return None
            try:
                data = self.line.recv(65536)
            except TimeoutError:
                continue
            if not data:
                raise ConnectionError("The line has ended.")
            self.rest += data

    def tell(self, path, message):
        """Returns the status"""
        self.say(path + " " + (message if isinstance(message, str) else json.dumps(message, separators=(",", ":"))))
        answer = self.hears(15)
        if answer is None:
            raise TimeoutError("The panel does not answer.")
        return int(answer)

    def ends(self, seconds=5):
        """Does the line end?"""
        end = time.time() + seconds
        try:
            while time.time() < end:
                self.hears(1)
            return False
        except ConnectionError:
            return True

    def hello(self, logins=None):
        """What it says once a minute, and until when the logins there last"""
        status = self.tell("computer", {"v": 1, "computer": "x-server"} | ({"logins": logins} if logins else {}))
        if status != 204:
            raise ValueError(f"the panel answers a hello with {status}")

    def report(self, *what, **more):
        return self.tell("usage", report(*what, **more) | {"computer": "x-server"})


class Server:
    """The SSH server in WSL, with the panel's key"""
    def __init__(self, key):
        said = wsl("bash", in_wsl(pathlib.Path(__file__).resolve().parent / "test_sshd.sh"), "8.9", str(SSHD), "3600", key)
        self.user, self.key = said.split()
        done = subprocess.run(["wsl.exe", "-e", "sh", "-c", f"cat > /var/tmp/tokentanks-ssh/8.9/{SSHD}/command"], input=RELAY.encode())
        if done.returncode:
            sys.exit("WSL does not take the reporter's stand-in.")

    def whereabouts(self, **other):
        return {"v": 1, "host": "test", "port": DOOR, "user": self.user, "key": self.key} | other


def about(panel):
    """What the panel says about its server, and what the command "link" does"""
    return json.loads(panel.post("server", {"v": 1})[1]), panel.ask("link")[0]


def a_day(bridge, reporter):
    """How much data the line takes: a hello each minute, and four reports every ten minutes"""
    def each(do):
        before = bridge.bytes
        for _ in range(20):
            do()
        return (bridge.bytes - before) / 20 + 4 * 40  # with the headers of TCP and IP, there and back
    hello, a_report = each(reporter.hello), each(lambda: reporter.report("xb", 26, THU_22, "claude", email="xb@example.com"))
    return f"{hello:.0f} bytes for a hello, {a_report:.0f} for a report: {(hello * 1440 + a_report * 4 * 144) / 1e6:.1f} MB a day"


def prepare(panel):
    """For the sandbox, the panel makes a new key. But first it ends its call to the real server, and until then it tells the real key"""
    end = time.time() + 60
    while not panel.ask("link")[0].startswith("none"):
        if time.time() > end:
            sys.exit("The panel goes on calling the real server.")
        time.sleep(0.2)
    time.sleep(1)  # without a real server, it looks every half second whether it needs a key
    while (got := panel.post("server", {"v": 1}))[0] == 503 and time.time() < end:
        time.sleep(0.2)
    if got[0] != 200:
        sys.exit(f"The panel does not tell its key: {got[0]}")
    return Server(json.loads(got[1])["key"])


def test_login(panel, reporter, picture):
    """The login to xb on the server can end on Monday, so it is time to sign in again (U-13)"""
    check, sees = panel.check, panel.sees
    ends, hint = [{"account": "xb", "until": NOW + 2 * DAY + 5 * HOUR}], r"^home$[^$]*^resets Thu 22:00$[^$]*^sign in by Sun$"
    said = lambda: any(text.startswith("sign in") for *_, text in panel.look())
    status, _ = panel.post("computer", {"v": 1, "computer": "x-server", "logins": ends})
    time.sleep(0.5)
    check("somebody in the network tells of a login that ends: nobody believes it", status == 204 and not said(), status)
    reporter.hello(ends)
    sees("the server does: the tank says by when to sign in again", hint, 1)
    picture("ends")
    panel.tap(384, 300, up=OPENING)
    sees("and its details say why", r"^details$[^$]*^Login on your server$[^$]*^can end on Mon 28 Dec$[^$]*^Sign in there again\.$", 1)
    picture("ends-details")

    panel.tap(*CLOSE, up=OPENING)
    sees("× leads home, where nothing has changed", hint, 1)
    reporter.hello([{"account": "xb", "until": NOW + 28 * DAY}])  # its owner has signed in there again
    sees("the tank is as before", r"^home$[^$]*^74$[^$]*^resets$[^$]*^Thu 22:00$", 1)
    check("without a word about the login", not said(), panel.look())


def test_ended(panel, reporter):
    """An old number says that a login has probably ended, but only if a report could have come since the line is open (PRD 6.3)"""
    open_for = lambda: int(re.search(r"^connected For (\d+) s", panel.ask("link")[0])[1])
    for seconds, words in (0, "can end any time"), (121, "has probably ended"):
        while True:
            reporter.hello([{"account": "xb", "until": NOW + DAY}])  # also so that the line lives
            if open_for() >= seconds:
                break
            time.sleep(2)
        panel.ask(f"sandbox {NOW + 2 * DAY}")
        panel.tap(384, 300, up=OPENING)
        panel.sees(f'"{words}", {open_for()} s after the line has opened', rf"^details$[^$]*^Login on your server$[^$]*^{words}$", 1)
        panel.tap(*CLOSE, up=OPENING)
        panel.ask(f"sandbox {NOW}")
    reporter.hello([{"account": "xb", "until": NOW + 28 * DAY}])


def test(panel, picture):
    check, sees = panel.check, panel.sees
    panel.begin(NOW)
    if not panel.wait("^home$"):
        sys.exit("The home screen is not there.")
    panel.report("xa", 40, MON_09, email="xa@example.com")
    server = prepare(panel)
    there = server.whereabouts()
    got = [panel.post("server", there, key="x" * len(panel.key))[0], panel.post("server", there | {"port": 0})[0], panel.post("server", there | {"key": "AAAA"})[0]]
    check("wrong key: 401, whereabouts that make no sense: 400", got == [401, 400, 400], got)
    is_, said = about(panel)
    check("without a server, nobody waits for a finger", not is_["asks"] and not is_["problem"] and said.startswith("none"), (is_["asks"], is_["problem"], said))

    # The question
    offered = json.loads(panel.post("server", there)[1])
    check("a new server needs a finger", offered["asks"] is True, offered)
    sees("so the panel asks", r"^Shall the panel get numbers from this server\?$[^$]*^" + re.escape(server.user) + "@test$[^$]*^Yes, use it$[^$]*^No$", 2)
    picture("question")
    panel.press("No")
    sees('"No" closes it', "^home$", 1)
    is_, said = about(panel)
    check("and nothing has changed", not is_["asks"] and said.startswith("none"), said)
    panel.tap(512, 300, down=3400, up=OPENING)
    panel.post("server", there)
    sees("it also asks above the settings", "^Shall the panel get numbers", 2)
    start = time.time()
    panel.press("Yes, use it", up=0)
    sees("then it calls", "^The panel is calling it\\.$", 2)
    bridge = Bridge(panel.address)
    try:
        reporter = Reporter()
    except TimeoutError as e:
        sys.exit(f"{e} It says {panel.ask('link')}, and {bridge.lines} connections to it were there.")
    took = time.time() - start
    sees("and is connected", "^Connected\\.$", 5)
    print(f"        {took:.1f} s after the tap")
    picture("connected")
    is_, said = about(panel)
    check("the computer hears that, too", not is_["asks"] and not is_["problem"] and said.startswith("connected"), said)
    sees("the words close by themselves", "^settings$", 14)
    panel.tap(*CLOSE, up=OPENING)

    # Reports
    status = reporter.report("xb", 26, THU_22, "claude", email="xb@example.com")
    check("a report through the line", status == 204, status)
    sees("its tank is there", "^home$[^$]*^74$")
    got = [reporter.tell("usage", "{"), reporter.tell("computer", {"v": 1}), reporter.tell("nonsense", "x")]
    check("what makes no sense: 400, and what it does not know: 404", got == [400, 400, 404], got)
    began = time.time()
    good = [reporter.report("xb", 26, THU_22, "claude", email="xb@example.com") for _ in range(100)]
    check("100 reports, one after the other", good == [204] * 100, good)
    print(f"        {(time.time() - began) * 10:.0f} ms for each")
    print("        " + a_day(bridge, reporter))
    computers = panel.page()[1]["computers"]
    check("the settings page knows the computer", computers[0]["name"] == "x-server", [c["name"] for c in computers])
    state = panel.page()[1]
    check("and the server", state["server"] == {"name": f"{server.user}@test", "open": True, "text": "connected"}, state["server"]["text"])
    fact = [line for line in panel.ask("status") if line.startswith("Server")]
    check("so do the diagnostics, without its name", len(fact) == 1 and re.search(r"connected for \d min$", fact[0]), fact)

    test_login(panel, reporter, picture)
    test_ended(panel, reporter)

    # The line breaks
    bridge.cut()
    lost = time.time()
    check("the line breaks", reporter.ends())
    reporter = Reporter()
    reporter.hello()
    print(f"        a new line after {time.time() - lost:.0f} s")

    # A line that is damaged, and another address of the same server
    before = bridge.lines
    bridge.damage = bridge.away = True
    reporter.say("computer " + json.dumps({"v": 1, "computer": "x-server"}))
    check("a damaged line ends", reporter.ends())
    end = time.time() + 30
    while not (said := panel.ask("link")[0]).startswith("Nobody answers.") and time.time() < end:
        time.sleep(0.5)
    check("it knows that the internet is not to blame, because the name service has answered", said.startswith("Nobody answers."), said)
    bridge.away, now = False, time.time()
    reporter = Reporter(40)  # it pauses for up to half a minute by now
    reporter.hello()
    check("as soon as the server answers again, the panel is connected", bridge.lines == before + 1, bridge.lines - before)
    print(f"        after {time.time() - now:.0f} s")
    got = json.loads(panel.post("server", there | {"local": "10.255.255.1", "local_port": 22})[1])
    check("the same server at another address needs no finger", got["asks"] is False, got)
    check("the panel hangs up", reporter.ends())
    reporter = Reporter()
    reporter.hello()
    check("and calls it there", bridge.lines == before + 2, bridge.lines - before)

    # Another reporter in its place, or none
    got = json.loads(panel.post("server", there | {"key": there["key"][:-4] + "AAAA"})[1])
    sees("a server with another key is another one", "^Shall the panel get numbers from this server\\?$[^$]*^It takes the place of test\\.$", 2)
    panel.press("No")
    reporter.hello()  # the line stays

    reporter.hello([{"account": "xb", "until": NOW + 2 * DAY}])
    sees("a login ends soon", "^home$[^$]*^sign in by Sun$", 1)
    status, state = panel.page("no server")
    check("the page takes the server away", status == 200 and state["server"] is None, status)
    check("and with it what it said about its logins", bool(panel.until(lambda rows: not any(text.startswith("sign in") for *_, text in rows), 3)))
    check("and the line ends", reporter.ends())
    bridge.open = False
    said = panel.ask("link")[0]
    check("the panel calls nobody any more", said.startswith("none"), said)
    print("        " + said)
    memory(panel)


def memory(panel):
    rows = [line for line in panel.ask("status") if line.startswith(("Memory", "Stacks"))]
    print(*("        " + row for row in rows), sep="\n")
    left = int(re.search(r"(\d+) for DMA", rows[0])[1])
    panel.check("enough memory is left for Wi-Fi and the display", left >= 25 and "DENIED" not in rows[0], left)


def soak(panel, minutes):
    """One connection after the other. The panel turns at once to a server that has changed its place"""
    panel.begin(NOW)
    panel.wait("^home$")
    server, start, count, longest = prepare(panel), time.time(), 0, 0
    panel.post("server", server.whereabouts())
    panel.wait("^Yes, use it$")
    time.sleep(OPENING / 1000)  # a screen that has just opened takes no taps
    panel.press("Yes, use it")
    bridge = Bridge(panel.address)
    first = None
    while time.time() - start < minutes * 60:
        began = time.time()
        reporter = Reporter()
        longest = max(longest, time.time() - began)
        for _ in range(5):
            if reporter.report("xb", 26, THU_22, "claude", email="xb@example.com") != 204:
                panel.check("a report", False)
        count += 1
        if count % 25 == 3:
            now = "; ".join(panel.ask("memory")[:2])
            first = first or now
            print(f"        {time.time() - start:4.0f} s, {count} lines: {now}", flush=True)
            panel.ask(f"sandbox {NOW}")  # or it would end after ten minutes
        panel.post("server", server.whereabouts(local="10.255.255.1", local_port=count % 60000 + 1))
    bridge.open = False
    panel.check(f"{count} lines in {minutes} minutes, the slowest after {longest:.1f} s", count > minutes * 10)
    print("        at first: " + first)
    print("        " + panel.ask("link")[0])
    memory(panel)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=PORT)
    p.add_argument("--shots")
    p.add_argument("--soak", type=float)
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    panel = Panel(a.port)

    def picture(name):
        if a.shots:
            a.file = f"{a.shots}/server-{name}.png"
            shot(panel.board, a)

    try:
        soak(panel, a.soak) if a.soak else test(panel, picture)
    finally:
        panel.finish()
        wsl("sh", "-c", f"kill $(cat /var/tmp/tokentanks-ssh/8.9/{SSHD}/pid) || true")
    print("All right" if not panel.failed else f"{panel.failed} FAILED")
    return panel.failed != 0


if __name__ == "__main__":
    sys.exit(main())
