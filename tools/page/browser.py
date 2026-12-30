"""Drives a headless Edge or Chrome over its DevTools port, with real key presses, clicks and taps.

The browser belongs to a job that Windows ends together with this program, whatever happens to it. So no browser stays behind.
"""
import base64
import ctypes
import json
import os
import pathlib
import shutil
import socket
import struct
import subprocess
import threading
import time
from ctypes import wintypes

EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
ROOT = pathlib.Path(__file__).resolve().parents[2]
WORK = ROOT / "firmware" / "build" / "page"  # for files that only a test needs
WORK.mkdir(parents=True, exist_ok=True)
KEYS = {"Enter": (13, "\r"), "Tab": (9, ""), "Escape": (27, ""), "Backspace": (8, ""), "Delete": (46, ""), " ": (32, " "), "ArrowLeft": (37, ""), "ArrowUp": (38, ""),
        "ArrowRight": (39, ""), "ArrowDown": (40, ""), "Home": (36, ""), "End": (35, "")}


def job():
    """A job object whose programs end when this one does"""
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = wintypes.HANDLE
    k.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    k.TerminateJobObject.argtypes = [wintypes.HANDLE, wintypes.UINT]
    k.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = k.CreateJobObjectW(None, None)
    limits = (ctypes.c_byte * 144)()                  # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
    struct.pack_into("<I", limits, 16, 0x2000)        # LimitFlags = KILL_ON_JOB_CLOSE
    if not k.SetInformationJobObject(handle, 9, limits, 144):
        raise ctypes.WinError(ctypes.get_last_error())
    return k, handle


class Socket:
    """As much of a WebSocket as DevTools needs"""
    def __init__(self, port, path):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=20)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                       "Sec-WebSocket-Version: 13\r\n\r\n".encode())
        self.buffer = b""
        while b"\r\n\r\n" not in self.buffer:
            self.buffer += self.s.recv(4096)
        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise OSError(head.decode())

    def send(self, text):
        data, mask = text.encode(), os.urandom(4)
        size = len(data)
        head = struct.pack("!BB", 0x81, 0x80 | size) if size < 126 else struct.pack("!BBH", 0x81, 0xFE, size) if size < 65536 else struct.pack("!BBQ", 0x81, 0xFF, size)
        repeated = (mask * (size // 4 + 1))[:size]
        self.s.sendall(head + mask + (int.from_bytes(data, "big") ^ int.from_bytes(repeated, "big")).to_bytes(size, "big"))

    def take(self, count):
        while len(self.buffer) < count:
            got = self.s.recv(1 << 20)
            if not got:
                raise OSError("the browser has closed the connection")
            self.buffer += got
        data, self.buffer = self.buffer[:count], self.buffer[count:]
        return data

    def receive(self, timeout):
        self.s.settimeout(timeout)
        whole = b""
        while True:
            first, size = self.take(2)
            size &= 0x7F
            if size > 125:
                size = struct.unpack("!H" if size == 126 else "!Q", self.take(2 if size == 126 else 8))[0]
            whole += self.take(size)
            if first & 0x80:
                return json.loads(whole) if first & 0x0F in (0, 1) else {}


class Browser:
    def __init__(self, exe=EDGE, *flags, limit=165):
        self.limit = threading.Timer(limit, os._exit, [3])  # whatever happens: then the job ends the browser
        self.limit.daemon = True
        self.limit.start()
        self.folder = WORK / f"browser-{os.getpid()}-{time.time_ns() % 1000000}"
        self.kernel, self.job = job()
        self.process = subprocess.Popen(
            [exe, "--headless=new", "--remote-debugging-port=0", f"--user-data-dir={self.folder}", "--no-first-run", "--no-default-browser-check", "--disable-extensions",
             "--disable-sync", "--disable-background-networking", "--disable-component-update", "--disable-default-apps", "--mute-audio", "--force-color-profile=srgb",
             "--window-size=1400,1000", *flags, "about:blank"], cwd=WORK, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if not self.kernel.AssignProcessToJobObject(self.job, int(self.process._handle)):
            self.process.kill()
            raise ctypes.WinError(ctypes.get_last_error())
        file = self.folder / "DevToolsActivePort"
        end = time.time() + 30
        while not file.exists() or len(file.read_text().split()) < 2:
            if time.time() > end or self.process.poll() is not None:
                self.close()
                raise OSError("the browser did not start")
            time.sleep(0.05)
        port, path = file.read_text().split()
        self.socket, self.number, self.events = Socket(int(port), path), 0, []

    def call(self, method, params=None, session=None, timeout=20):
        self.number += 1
        number = self.number
        self.socket.send(json.dumps({"id": number, "method": method, "params": params or {}, **({"sessionId": session} if session else {})}))
        end = time.time() + timeout
        while True:
            m = self.socket.receive(max(0.01, end - time.time()))
            if m.get("id") == number:
                if "error" in m:
                    raise RuntimeError(f"{method}: {m['error']}")
                return m["result"]
            if "method" in m:
                self.events.append(m)

    def page(self, **more):
        return Page(self, **more)

    def close(self):
        try:
            self.call("Browser.close", timeout=5)
        except (OSError, AttributeError, RuntimeError):
            pass
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            pass
        self.limit.cancel()
        self.kernel.TerminateJobObject(self.job, 1)
        self.kernel.CloseHandle(self.job)
        try:
            self.process.wait(100)  # it does nothing any more, but Windows may need a minute to clear it away
        except subprocess.TimeoutExpired:
            print("the browser is ended, but not cleared away yet:", self.process.pid)
        for _ in range(100):  # Windows lets go of the files a little later
            shutil.rmtree(self.folder, ignore_errors=True)
            if not self.folder.exists():
                break
            time.sleep(0.2)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


class Page:
    def __init__(self, browser, width=390, height=844, scale=2, mobile=True, zone=None, context=None):
        self.b, self.mobile, self.last = browser, mobile, (0, 0, 0)
        self.context = context or browser.call("Target.createBrowserContext")["browserContextId"]  # with a storage of its own
        self.target = browser.call("Target.createTarget", {"url": "about:blank", "browserContextId": self.context})["targetId"]
        self.session = browser.call("Target.attachToTarget", {"targetId": self.target, "flatten": True})["sessionId"]
        for domain in "Page", "Runtime", "Log", "Network", "DOM", "Accessibility":
            self.call(domain + ".enable")
        self.size(width, height, scale, mobile)
        if zone:
            self.call("Emulation.setTimezoneOverride", {"timezoneId": zone})

    def call(self, method, params=None, **more):
        return self.b.call(method, params, self.session, **more)

    def size(self, width, height, scale=2, mobile=True):
        self.width, self.height = width, height
        self.call("Emulation.setDeviceMetricsOverride", {"width": width, "height": height, "deviceScaleFactor": scale, "mobile": mobile})
        self.call("Emulation.setTouchEmulationEnabled", {"enabled": mobile})

    def before(self, script):
        """Runs in every new document before the page's own script"""
        self.call("Page.addScriptToEvaluateOnNewDocument", {"source": script})

    def platform(self, name):
        self.call("Emulation.setUserAgentOverride", {"userAgent": self.js("navigator.userAgent"), "platform": name})

    def insert(self, text):
        self.call("Input.insertText", {"text": text})

    def close(self):
        self.b.call("Target.closeTarget", {"targetId": self.target})

    def open(self, url):
        self.call("Page.navigate", {"url": url})
        self.until("document.readyState === 'complete'")

    def reload(self):
        self.js("window.isOld = true")
        self.call("Page.reload")
        self.until("!window.isOld && document.readyState === 'complete'")

    def js(self, code, timeout=20):
        r = self.call("Runtime.evaluate", {"expression": code, "returnByValue": True, "awaitPromise": True, "userGesture": False}, timeout=timeout)
        if "exceptionDetails" in r:
            raise RuntimeError(r["exceptionDetails"].get("exception", {}).get("description", str(r)) + "\n" + code[:300])
        return r["result"].get("value")

    def until(self, code, seconds=8):
        """Waits for something to be true. Returns whether it is"""
        end = time.time() + seconds
        while True:
            try:
                if self.js(code):
                    return True
            except RuntimeError as e:
                if "navigat" not in str(e) and "context" not in str(e):
                    raise
            if time.time() > end:
                return False
            time.sleep(0.03)

    # ---- What a person does ----

    def place(self, find):
        """The middle of an element that a piece of JavaScript finds, after scrolling to it"""
        r = self.js(f"""(() => {{
            const e = {find};
            if (!e) return null;
            let r = e.getBoundingClientRect();
            if (r.top < 60 || r.bottom > innerHeight - 10) e.scrollIntoView({{block: 'center', behavior: 'instant'}}), r = e.getBoundingClientRect();
            const x = r.x + r.width / 2, y = r.y + r.height / 2, hit = document.elementFromPoint(x, y);
            return [x, y, r.width > 0 && (e === hit || e.contains(hit)), hit?.outerHTML.slice(0, 80)];
        }})()""")
        if not r or not r[2]:
            raise AssertionError(f"cannot be pressed: {find} {r}")
        return r[:2]

    def rest(self):
        """The page takes two presses within half a second for one, unless they are at different places"""
        time.sleep(max(0, self.last[2] + 0.55 - time.time()))

    def press(self, find, times=1, pause=0):
        """A tap on a phone, a click on a computer. A pause lets the panel answer in the middle of a double click"""
        x, y = self.place(find)
        if abs(x - self.last[0]) + abs(y - self.last[1]) < 45:
            self.rest()
        for i in range(times):
            if i:
                time.sleep(pause)
            if self.mobile:
                self.call("Input.dispatchTouchEvent", {"type": "touchStart", "touchPoints": [{"x": x, "y": y}]})
                self.call("Input.dispatchTouchEvent", {"type": "touchEnd", "touchPoints": []})
            else:
                self.call("Input.dispatchMouseEvent", {"type": "mouseMoved", "x": x, "y": y})
                self.call("Input.dispatchMouseEvent", {"type": "mousePressed", "x": x, "y": y, "button": "left", "clickCount": i + 1})
                self.call("Input.dispatchMouseEvent", {"type": "mouseReleased", "x": x, "y": y, "button": "left", "clickCount": i + 1})
        self.last = x, y, time.time()

    def key(self, name, times=1, shift=False, pause=0, held=0):
        """held: for so many seconds, and then Windows repeats it"""
        code, text = KEYS.get(name, (ord(name[0].upper()), name))
        if name in ("Enter", " "):
            self.rest()
        for i in range(times):
            if i:
                time.sleep(pause)
            common = {"key": name, "code": {" ": "Space"}.get(name, name), "windowsVirtualKeyCode": code, "modifiers": 8 if shift else 0}
            down = {"type": "keyDown" if text else "rawKeyDown", **common, **({"text": text} if text else {})}
            self.call("Input.dispatchKeyEvent", down)
            end = time.time() + held
            while time.time() < end:
                time.sleep(0.5 if end - time.time() > held - 0.1 else 0.033)
                self.call("Input.dispatchKeyEvent", {**down, "autoRepeat": True})
            self.call("Input.dispatchKeyEvent", {"type": "keyUp", **common})
        if name in ("Enter", " "):
            self.last = 0, 0, time.time()

    def type(self, text):
        for c in text:
            if c.isascii():
                self.call("Input.dispatchKeyEvent", {"type": "keyDown", "key": c, "text": c, "windowsVirtualKeyCode": ord(c.upper())})
                self.call("Input.dispatchKeyEvent", {"type": "keyUp", "key": c, "windowsVirtualKeyCode": ord(c.upper())})
            else:
                self.call("Input.insertText", {"text": c})

    # ---- What a person sees ----

    def shot(self, path, whole=True):
        area = {}
        if whole:
            height = self.js("Math.ceil(document.documentElement.getBoundingClientRect().height)")
            area = {"clip": {"x": 0, "y": 0, "width": self.width, "height": max(height, 200), "scale": 1}, "captureBeyondViewport": True}
        data = self.call("Page.captureScreenshot", {"format": "png", **area})["data"]
        pathlib.Path(path).write_bytes(base64.b64decode(data))

    def tree(self):
        """What a screen reader gets: (role, name, more) of everything that is not ignored"""
        out = []
        for n in self.call("Accessibility.getFullAXTree")["nodes"]:
            if not n.get("ignored"):
                more = {p["name"]: p["value"].get("value") for p in n.get("properties", [])}
                out.append((n["role"]["value"], n.get("name", {}).get("value", ""), n.get("description", {}).get("value", ""), more))
        return out
