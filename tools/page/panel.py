"""A stand-in for the panel, to try the settings page without it. It answers like server.c, report.c, rules.c, page.c and
programs.c in firmware/main.

    panel.py

Then open http://127.0.0.1:8080/#123456 in a browser. It listens only on this computer, and ends by itself after 10 minutes.
"""
import hashlib
import http.server
import json
import pathlib
import re
import secrets
import threading
import time

PAGE = pathlib.Path(__file__).resolve().parents[2] / "firmware" / "main" / "page.html"
MINUTE, HOUR, DAY, WEEK = 60, 3600, 86400, 604800
PLACES, NAME_LETTERS, SEEN = 4, 12, 12
MONDAY = 1798423920  # Monday 28 December 2026, 09:12 in Bangkok
POLICY = ("default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src data:; base-uri 'none'; "
          "form-action 'none'; frame-ancestors 'none'")


def tell_age(minutes):
    hours, days = minutes // 60, minutes // 1440
    return ("1 day" if days == 1 else f"{days} days") if days else f"{hours} h" if hours else f"{minutes} min"


def tell_ago(at, now):
    minutes = now // MINUTE - at // MINUTE
    return tell_age(minutes) + " ago" if minutes > 0 else "just now"


def copy_text(text, size):
    """Whole characters without control characters, as many as fit into so many bytes with a zero at the end"""
    out = b""
    for c in text if isinstance(text, str) else "":
        if ord(c) >= 0x20 and not 0x7F <= ord(c) < 0xA0:
            if len(out) + len(c.encode()) >= size:
                break
            out += c.encode()
    return out.decode()


def has_letter(c):
    return (0x20 <= c <= 0x7E or 0xA0 <= c <= 0xFF or 0x0E01 <= c <= 0x0E3A or 0x0E3F <= c <= 0x0E5B
            or c in (0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026))


class Account:
    def __init__(self, provider, code, email, plan, used, resets_at, computer, reported_at, added_at=0, name="", not_started=False):
        self.provider, self.code, self.email, self.plan, self.name = provider, code, email, plan, name
        self.used, self.resets_at, self.computer, self.reported_at = round(used * 100), resets_at, computer, reported_at  # used: hundredths
        self.added_at, self.not_started, self.letter = added_at, not_started, "A"

    def whose(self):
        name, at, rest = self.email.rpartition("@")
        if self.name or self.provider == "openai":
            return self.name or ("OpenAI" if self.letter == "A" else f"OpenAI {self.letter}"), name
        return (name, at + rest) if name else (f"Claude {self.letter}", "")

    def tank(self, now):
        """number, look, level, line"""
        if not self.resets_at or now and now >= self.resets_at and not self.not_started:
            return "–", "outline", 0, -1
        level = 100 - (self.used + 50) // 100
        line = 10000 if self.not_started else min((self.resets_at - now) * 10000 // WEEK, 10000) if now else -1
        look = ("gray" if not now or now - self.reported_at >= HOUR else "red" if level <= 10
                else "amber" if line - level * 100 > 1000 else "blue")
        return str(level), look, level, line


class Panel:
    def __init__(self, address="192.168.1.20", pin="123456"):
        self.address, self.software, self.pin, self.key = address, "0.5.0", pin, "0123456789abcdef0123456789abcdef"
        self.zone, self.rule = "Asia/Bangkok", "<+07>-7"
        self.night = {"from": 46, "until": 14, "light": 6}  # half hours after midnight, and a step
        self.started = time.time()
        self.start = MONDAY          # 0: the time is not known yet
        self.accounts, self.count = [], 0
        self.computers = []          # (name, at), the latest first
        self.programs = None         # {"windows-amd64": bytes}
        self.wrong, self.wrong_at = 0, 0.0
        self.update = {"step": "", "percent": 0, "version": "", "problem": ""}
        self.server = None           # {"name": "me@ws1", "open": True, "text": "connected"}
        self.file, self.size = b"", 0  # what has arrived of an update, and how large it will be
        # For the tests
        self.log = []                # one for each question
        self.together = 0            # so many questions at the same time
        self.silent = threading.Event()
        self.delay = 0.0
        self.task = threading.Lock() # the server has one
        self.running = 0
        self.odd = None              # an answer that is not the panel's: (status, type, text)
        self.lose = 0                # so many answers to pieces of an update get lost
        self.lose_last = False       # the answer to the last piece gets lost

    def now(self):
        return int(self.start + time.time() - self.started) if self.start else 0

    # ---- rules.c ----

    def add(self, *args, on=True, **more):
        a = Account(*args, **more)
        while any(o.provider == a.provider and o.letter == a.letter for o in self.accounts):
            a.letter = chr(ord(a.letter) + 1)
        self.accounts.insert(self.count if on else len(self.accounts), a)
        self.count += on
        return a

    def see(self, name):
        self.computers = [(name, self.now())] + [c for c in self.computers if c[0] != name][:SEEN - 1]

    def rename(self, a, name):
        if len(name) > NAME_LETTERS or not all(has_letter(ord(c)) for c in name):
            return False
        a.name = name.strip(" ")
        return True

    def place(self, a, place):
        at, stays = self.accounts.index(a), place < PLACES
        was = at < self.count
        if stays and not was and self.count == PLACES:
            return False
        self.count += stays - was
        self.accounts.insert(self.count if not stays else min(place, self.count - 1), self.accounts.pop(at))
        return True

    # ---- page.c ----

    def state(self):
        now, accounts = self.now(), []
        for i, a in enumerate(self.accounts):
            number, look, level, line = a.tank(now)
            label, more = a.whose()
            note = ("Waiting for the next report" if not a.resets_at else f"Last report from {a.computer}"
                    + (f", {tell_ago(a.reported_at, now)}" if now else ""))
            accounts.append({"provider": a.provider, "account": a.code, "on_panel": i < self.count,
                             "new": bool(now and a.added_at and now - a.added_at < DAY and not a.name), "name": a.name, "label": label, "more": more,
                             "email": a.email, "plan": a.plan, "note": note, "number": number, "look": look, "level": level,
                             "line": -1 if line < 0 else line // 100})
        return {"address": self.address, "software": self.software, "clock": self.clock(now), "zone": self.zone, "night": self.night, "key": self.key,
                "places": PLACES,
                "accounts": accounts, "computers": [{"name": name, "ago": tell_ago(at, now)} for name, at in self.computers], "server": self.server, "update": self.update, "programs": self.listed()}

    def clock(self, now):
        if not now:
            return ""
        # Winter time in the north. That is enough here
        sign, hours, minutes = re.match(r"(?:<[^>]+>|[A-Za-z]+)([-+]?)(\d+)(?::(\d+))?", self.rule).groups()
        return time.strftime("%A, %H:%M", time.gmtime(now + (1 if sign == "-" else -1) * (int(hours) * 3600 + int(minutes or 0) * 60)))

    def listed(self):
        if self.programs is None:
            return None
        at, systems = 4096, []
        for system, data in self.programs.items():
            systems.append({"system": system, "at": at, "packed": len(data), "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
            at += len(data)
        return {"version": self.software, "systems": systems}

    # ---- report.c and accounts.c ----

    def change(self, body):
        """None: it cannot be read. Otherwise the problem, or nothing"""
        try:
            c = json.loads(body)
        except ValueError:
            return None
        if body.count(b"{") + body.count(b"[") > 20 or not isinstance(c, dict) or c.get("v") != 1 or isinstance(c["v"], bool):
            return None
        what = c.get("do")
        if what == "new key":
            self.key = secrets.token_hex(16)
            return ""
        if what == "no server":
            self.server = None
            return ""
        if what == "zone":
            zone, rule = copy_text(c.get("zone"), 65), c.get("rule")
            if not zone or not isinstance(rule, str) or not re.fullmatch(r"[<>+\-,./:0-9A-Za-z]{4,64}", rule):
                return None
            self.zone, self.rule = zone, rule
            return ""
        if what == "night":
            night = {k: c[k] for k in self.night if k in c}  # the rest stays
            if not night or not all(isinstance(n, (int, float)) and not isinstance(n, bool) and 0 <= n < 48 for n in night.values()) or not 1 <= night.get("light", 1) < 11:
                return None
            self.night = {**self.night, **{k: int(n) for k, n in night.items()}}
            return ""
        provider, code, place, name = c.get("provider"), c.get("account"), PLACES, c.get("name")
        if provider not in ("claude", "openai") or not isinstance(code, str) or not re.fullmatch("[0-9a-z]{1,16}", code):
            return None
        if what not in ("clear", "rename", "place") or what == "rename" and not isinstance(name, str):
            return None
        if what == "place":
            if "place" not in c or isinstance(c["place"], (bool, str, list, dict)) or c["place"] is not None and not 0 <= c["place"] < PLACES:
                return None
            place = PLACES if c["place"] is None else int(c["place"])
        a = next((a for a in self.accounts if (a.provider, a.code) == (provider, code)), None)
        if not a:
            return "The panel does not know this account any more."
        if what == "rename" and not self.rename(a, copy_text(name, 65)):
            return "A name has up to 12 letters, digits or signs. The panel has no emoji."
        if what == "place" and not self.place(a, place):
            return "The panel is full. Remove an account first."
        if what == "clear":
            a.resets_at = 0
        return ""

    # ---- update.c ----

    def piece(self, path, pin, data):
        """A piece of an update. Returns the status and the JSON"""
        status, answer = self.settings("GET", pin, b"")
        if status != 200:
            return status, answer
        at, size = map(int, re.fullmatch(r"/api/v1/update\?at=(\d+)&of=(\d+)", path).groups())
        busy = self.update["step"] in ("installing", "trying")
        if busy and (self.update["step"] == "trying" or size != self.size or not at):
            return 409, {"problem": "The panel is busy with an update. Try again in a few minutes."}
        if not at and not busy:
            self.file, self.size = b"", size
            if not data.startswith(b"TokTank1"):
                return 409, {"problem": "This is no update for the panel. The name of an update ends with .tokentanks."}
        if at == len(self.file) and size == self.size and not busy:
            self.file += data
            if len(self.file) == size:
                self.update = {"step": "installing", "percent": 0, "version": "2026-12-29.0001-aaaaaaa", "problem": ""}
        return 200, {"at": len(self.file) if size == self.size else 0}

    # ---- server.c ----

    def settings(self, method, pin, body):
        """Returns the status and the JSON"""
        problem = lambda status, text: (status, {"problem": text})
        if self.wrong >= 5 and time.monotonic() - self.wrong_at < 60:
            return problem(429, "Too many wrong PINs. Try again in a minute.")
        if pin != self.pin:
            if pin:
                self.wrong, self.wrong_at = self.wrong + 1, time.monotonic()
            return problem(401, "That is not the PIN on the panel.")
        self.wrong = 0
        if method == "GET":
            return 200, self.state()
        if self.update["step"] == "trying":
            return problem(409, "The panel is trying a new version. Change this in a few minutes.")
        found = self.change(body)
        if found is None:
            return problem(400, "The panel does not understand this page. Load it again.")
        return problem(409, found) if found else (200, self.state())


REASONS = {200: "OK", 400: "Bad Request", 401: "Unauthorized", 404: "Not Found", 405: "Method Not Allowed", 409: "Conflict", 429: "Too Many Requests",
           503: "Service Unavailable"}


def handler(panel, programs):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *args):
            pass

        def send(self, status, kind, data, headers=()):
            self.send_response(status, REASONS[status])
            for name, value in (("Content-Type", kind), ("Content-Length", str(len(data))), *headers):
                self.send_header(name, value)
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            self.answer("GET", b"")

        def do_POST(self):
            length, most = int(self.headers.get("Content-Length", 0)), 16384 if self.path.startswith("/api/v1/update?") else 1024
            self.close_connection = length > most
            self.answer("POST", self.rfile.read(length) if length <= most else b"")

        def answer(self, method, body):
            if programs:
                data = (panel.programs or {}).get(self.path[1:])
                if self.path == "/" and panel.programs is not None:
                    self.send(200, "application/json", json.dumps(panel.listed()).encode())
                elif data is None:
                    self.send(404, "text/html", b"Nothing matches the given URI")
                else:
                    self.send(200, "application/octet-stream", data)
                return
            entry = {"at": time.monotonic(), "method": method, "path": self.path, "pin": self.headers.get("X-Pin"), "body": body.decode("utf-8", "replace"), "status": 0}
            panel.log.append(entry)
            piece = self.path.startswith("/api/v1/update?") and method == "POST"
            if self.path == "/api/v1/settings" or piece:
                panel.running += 1
                panel.together = max(panel.together, panel.running)
                try:
                    if panel.delay:
                        time.sleep(panel.delay)
                    if panel.silent.is_set():
                        time.sleep(8)  # the page gives up after 5 seconds
                        self.close_connection = True
                        return
                    if panel.odd:
                        entry["status"] = panel.odd[0]
                        return self.send(panel.odd[0], panel.odd[1], panel.odd[2].encode())
                    with panel.task:
                        ask, first = (panel.piece, self.path) if piece else (panel.settings, method)
                        status, answer = ask(first, self.headers.get("X-Pin", "")[:15], body)
                    entry["status"] = status
                    if piece and (panel.lose or panel.lose_last and panel.update["step"] == "installing"):
                        panel.lose, panel.lose_last, self.close_connection = max(panel.lose - 1, 0), False, True
                        return
                finally:
                    panel.running -= 1
                self.send(status, "application/json", json.dumps(answer, ensure_ascii=False, separators=(",", ":")).encode(),
                          [("Cache-Control", "no-store")] if status == 200 else [])
            elif self.path == "/" and method == "GET":
                entry["status"] = 200
                self.send(200, "text/html; charset=utf-8", PAGE.read_bytes(), [("Cache-Control", "no-store"), ("Content-Security-Policy", POLICY)])
            else:
                entry["status"] = 404
                self.send(404, "text/html", b"Nothing matches the given URI")

        def handle(self):
            try:
                super().handle()
            except OSError:
                pass  # the browser has gone

    return Handler


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = False
    request_queue_size = 16

    def __init__(self, listen, port, panel, programs=False):
        super().__init__((listen, port), handler(panel, programs))
        self.port = self.server_address[1]
        threading.Thread(target=self.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True).start()

    def stop(self):
        self.shutdown()
        self.server_close()

    def handle_error(self, request, address):
        pass


def made_up(names=("windows-amd64", "darwin-arm64", "darwin-amd64", "linux-amd64")):
    return {name: b"not a real program for " + name.encode() for name in names}


def sample(**more):
    """A panel with four accounts, as in the pictures of the PRD"""
    p = Panel(**more)
    now = p.now()
    p.add("claude", "a81f36", "work@example.com", "Ultra", 45, now + int(0.775 * WEEK), "laptop", now - 125)
    p.add("claude", "5e0a1c", "home@example.org", "Ultra", 28, now + int(0.402 * WEEK), "workstation-1", now - 9 * MINUTE)
    p.add("claude", "c47d92", "studio.two@example.com", "Ultra", 94, now + int(0.181 * WEEK), "MacBook Pro", now - 40, added_at=now - 3 * HOUR)
    p.add("openai", "70b2e9", "work@example.com", "Pro 200", 37, now + int(0.303 * WEEK), "laptop", now - 125)
    p.computers = [("laptop", now - 125), ("MacBook Pro", now - 40 - 3 * MINUTE), ("workstation-1", now - 9 * MINUTE)]
    p.programs = made_up()
    return p


if __name__ == "__main__":
    server = Server("127.0.0.1", 8080, sample())
    print("ready", flush=True)
    time.sleep(600)
