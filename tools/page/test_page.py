"""Tries every function of the settings page (firmware/main/page.html) in Edge, against a stand-in for the panel.

    test_page.py [chrome] [part of a test's name ...]

No window opens. The tests run in several browsers at the same time.
"""
import json
import subprocess
import sys
import time
import traceback

from browser import CHROME, EDGE, WORK, Browser
from panel import DAY, Server, sample

TESTS, results = [], []
SILENT = "The panel does not answer. Trying again."


def test(f):
    TESTS.append(f)
    return f


def check(what, good, more=""):
    results.append(bool(good))
    print(("   ok    " if good else "   WRONG ") + what + ("" if good else f"   {more}"), flush=True)


class Case:
    """A panel and a page"""
    def __init__(self, b, path="/#123456", wait=True, init="", platform=None, **more):
        self.p = sample()
        self.server = Server("127.0.0.1", 0, self.p)
        self.url = f"http://127.0.0.1:{self.server.port}"
        self.page = b.page(**{"width": 390, "height": 800, "scale": 1, "mobile": True, **more})
        self.js, self.until, self.press, self.type, self.key = self.page.js, self.page.until, self.page.press, self.page.type, self.page.key
        self.page.before("window.wrong = []; addEventListener('securitypolicyviolation', e => wrong.push(e.violatedDirective + e.blockedURI));"
                       "addEventListener('error', e => wrong.push(e.message)); addEventListener('unhandledrejection', e => wrong.push('' + e.reason));"
                       "window.running = window.most = 0; const f = fetch; window.fetch = (...a) => { most = Math.max(most, ++running); return f(...a).finally(() => --running) };" + init)
        if platform:
            self.page.platform(platform)
        self.page.open(self.url + path)
        if wait:
            assert self.until("!document.getElementById('settings').hidden"), "the settings do not appear"

    def close(self):
        self.p.silent.clear()
        try:
            wrong = self.js("window.wrong")
            if wrong:
                check("no errors in the page", False, wrong)
        except RuntimeError as e:
            check("the page can be asked at the end", False, e)
        self.server.stop()
        self.page.close()

    def text(self, find):
        return self.js(f"document.querySelector({find!r})?.textContent")

    def card(self, label):
        return f"[...document.querySelectorAll('.card')].find(e => e.querySelector('.label').textContent === {label!r})"

    def button(self, text, where="document"):
        return f"[...({where}).querySelectorAll('button')].find(b => b.textContent === {text!r} && b.offsetParent)"

    def labels(self, where="#cards"):
        return self.js(f"[...document.querySelectorAll('{where} .label')].map(e => e.textContent)")

    def changes(self):
        return [json.loads(l["body"]) for l in self.p.log if l["method"] == "POST"]

    def asked(self):
        return [l for l in self.p.log if l["path"] == "/api/v1/settings"]

    def focused(self):
        return self.js("(e => e.closest('.card') ? e.closest('.card').querySelector('.label').textContent + ': ' + (e.ariaLabel || e.textContent || e.tagName) : e.id || e.tagName)(document.activeElement)")


# ---- PIN ----

@test
def pin_from_the_code(b):
    c = Case(b)
    check("the PIN comes from the address", c.p.log[1]["pin"] == "123456", c.p.log)
    check("it is gone from the address bar", c.js("location.href") == c.url + "/", c.js("location.href"))
    check("the browser keeps it", c.js("localStorage.pin") == "123456")
    check("the page is one request, and the state another", [(l["method"], l["path"]) for l in c.p.log] == [("GET", "/"), ("GET", "/api/v1/settings")], c.p.log)
    c.page.reload()
    check("after loading again, it does not ask", c.until("!document.getElementById('settings').hidden") and c.js("document.getElementById('ask').hidden"))
    c.p.pin = "654321"
    check("with a new PIN on the panel, it asks", c.until("!document.getElementById('ask').hidden"))
    check("and says why", c.text("#ask .problem") == "That is not the PIN on the panel.", c.text("#ask .problem"))
    check("the old one is forgotten", c.js("localStorage.pin === undefined"))
    c.js("location.hash = '#654321'")
    check("another code in the same tab is taken", c.until("!document.getElementById('settings').hidden") and c.js("location.href") == c.url + "/")
    c.close()


@test
def pin_by_hand(b):
    c = Case(b, "/", wait=False)
    check("without a PIN, it asks", c.until("!document.getElementById('ask').hidden") and c.js("document.getElementById('settings').hidden"))
    check("nothing was sent", not c.asked())
    check("the field has the focus", c.focused() == "pin", c.focused())
    check("nothing is wrong yet", c.text("#ask .problem") == "")
    c.type("12a 3-4")
    check("only digits stay", c.js("document.getElementById('pin').value") == "1234")
    time.sleep(0.3)
    check("nothing is sent before the sixth", not c.asked())
    c.type("57")
    check("a wrong one: the panel's words", c.until("document.querySelector('#ask .problem').textContent === 'That is not the PIN on the panel.'"))
    check("it was sent once", [l["pin"] for l in c.asked()] == ["123457"], c.asked())
    check("the field is empty and has the focus", c.js("document.getElementById('pin').value") == "" and c.focused() == "pin")
    time.sleep(3.3)
    check("it does not go on asking with it", len(c.asked()) == 1)
    c.type("1")
    check("the words go when typing begins", c.text("#ask .problem") == "")
    c.type("23456")
    check("the right one opens the settings", c.until("!document.getElementById('settings').hidden"))
    check("and stays in the browser", c.js("localStorage.pin") == "123456")
    c.close()


@test
def pin_too_often(b):
    c = Case(b, "/", wait=False)
    c.until("!document.getElementById('ask').hidden")
    for i in range(5):
        c.type("11111" + str(i))
        c.until("document.getElementById('pin').value === '' && document.querySelector('#ask .problem').textContent")
    check("five wrong ones", len(c.asked()) == 5 and c.asked()[-1]["status"] == 401, len(c.asked()))
    c.type("123456")
    check("then not even the right one", c.until("document.querySelector('#ask .problem').textContent === 'Too many wrong PINs. Try again in a minute.'"), c.text("#ask .problem"))
    check("it may be kept, but it is asked for again", c.js("document.getElementById('pin').value") == "" and c.js("document.getElementById('settings').hidden"))
    c.p.wrong_at -= 61
    c.type("123456")
    check("after a minute it works", c.until("!document.getElementById('settings').hidden"))
    c.p.wrong, c.p.wrong_at = 5, time.monotonic()
    check("others who guess: the open page asks as well", c.until("!document.getElementById('ask').hidden") and "Too many" in c.text("#ask .problem"))
    c.p.wrong = 0
    c.page.reload()
    check("and after loading again it is back", c.until("!document.getElementById('settings').hidden"))
    c.close()


@test
def pin_odd_address(b):
    c = Case(b, "/#12345", wait=False)
    check("five digits are no PIN", c.until("!document.getElementById('ask').hidden") and not c.asked() and c.js("location.href") == c.url + "/")
    c.page.insert(" 123 456\n")
    check("a pasted PIN with spaces works", c.until("!document.getElementById('settings').hidden"))
    c.close()


@test
def pin_and_a_slow_panel(b):
    """The answer to the old PIN comes when there is a newer one already"""
    c = Case(b, "/", wait=False, width=1280, height=900, mobile=False)
    c.until("!document.getElementById('ask').hidden")
    c.p.delay = 1
    c.type("123455")
    time.sleep(0.3)
    c.key("Backspace")
    c.type("6")
    check("a wrong PIN that is corrected at once", c.until("!document.getElementById('settings').hidden", 4), c.text("#ask .problem"))
    c.p.pin = "654321"
    c.until("busy !== null")
    c.js("location.hash = '#654321'")
    time.sleep(3)
    check("a new code from the panel, while the page still asks with the old PIN", c.js("[document.getElementById('settings').hidden, localStorage.pin]") == [False, "654321"], c.text("#ask .problem"))
    c.press(c.button("Edit", c.card("home")))
    c.press(c.card("home") + ".querySelector('input')")
    c.type("Stu")
    c.p.pin = "777777"
    c.until("!document.getElementById('ask').hidden")
    c.type("77")
    time.sleep(2.5)
    check("a name is being typed when the PIN is asked for: what is typed next stays, and nothing is sent without a PIN", c.js("document.getElementById('pin').value") == "77" and all(l["pin"] for l in c.asked()), [l["pin"] for l in c.asked()])
    c.p.delay = 0
    c.type("7777")
    check("after the PIN, the name is saved", c.until("state.accounts[1].name === 'Stu'") and c.p.accounts[1].name == "Stu", c.labels())
    c.close()


# ---- An update ----

def give_file(c, size, begin="TokTank1"):
    """Puts a made-up file into the page's field, as if somebody had chosen it"""
    c.js(f"""(() => {{
        window.given = new Uint8Array({size}).map((_, i) => i * 7 % 251);
        if (given.length) given.set(new TextEncoder().encode({begin!r}));
        const chosen = new DataTransfer(), field = document.getElementById('file');
        chosen.items.add(new File([given], 'made-up.tokentanks'));
        field.files = chosen.files;
        field.dispatchEvent(new Event('change', {{bubbles: true}}));
    }})()""")


def made_up_bytes(size, begin=b"TokTank1"):
    return begin + bytes(i * 7 % 251 for i in range(len(begin), size))


SAYS = "document.getElementById('update').textContent"
PROBLEM = "document.getElementById('pick').closest('.part').querySelector('.problem').textContent"


@test
def update(b):
    c = Case(b)
    check("it says what an update does not renew", "keep their reporter" in c.js("document.getElementById('pick').closest('.part').textContent"))
    check("nothing is said without an update", c.js(SAYS) == "" and c.js(PROBLEM) == "" and c.js("document.getElementById('done').hidden && !document.getElementById('pick').disabled"))
    c.p.delay = 0.1
    give_file(c, 100_000)
    check("it says that the page has to stay open", c.until(SAYS + ".startsWith('Sending the update. Keep this page open')"))
    check("and shows how far it is", c.until("(e => !e.hidden && e.value > 20)(document.getElementById('done'))"))
    check("meanwhile, there is no second file", c.js("document.getElementById('pick').disabled"))
    check("all of it arrives", c.until(SAYS + ".includes('is installing version 2026-12-29.0001-aaaaaaa')") and c.p.file == made_up_bytes(100_000), len(c.p.file))
    pieces = [l for l in c.p.log if l["path"].startswith("/api/v1/update?")]
    check("in pieces of 16 kB, one after the other", len(pieces) == 7 and all(l["pin"] == "123456" for l in pieces), len(pieces))
    c.p.delay = 0
    c.p.update["percent"] = 45
    check("the panel says how far it is", c.until("Number(document.getElementById('done').value) === 45 && !document.getElementById('done').hidden"))
    c.p.silent.set()  # the panel starts again
    time.sleep(9)
    check("then nobody needs to know that it is silent", c.text("#silent") == "")
    c.p.software, c.p.update = "2026-12-29.0001-aaaaaaa", {"step": "trying", "percent": 100, "version": "", "problem": ""}
    c.js("window.old = true")
    c.p.silent.clear()
    check("the trial", c.until(SAYS + ".startsWith('The panel is trying the new version.')", 15))
    key, wait = c.text("#command"), "[...document.querySelectorAll('.problem')].some(p => p.textContent === 'The panel is trying a new version. Change this in a few minutes.')"
    c.press(c.button("Replace the key"))
    c.press(c.button("Replace? Press again"))
    check("a new key has to wait until then, and the page says so", c.until(wait) and c.text("#command") == key and c.p.key in key and c.text("#replaced") == "")
    check("this page stays until it is over", c.js("window.old") and c.js("document.getElementById('pick').disabled && document.getElementById('done').hidden"))
    c.p.update = {"step": "done", "percent": 0, "version": "", "problem": ""}
    check("then it loads the new page", c.until("!window.old && window.state === undefined && " + SAYS + " === 'The update is installed.'", 15), c.js(SAYS))
    check("which knows the PIN", c.js("document.getElementById('ask').hidden") and c.text("#version").startswith("TokenTanks 2026-12-29.0001-aaaaaaa"))
    c.close()


@test
def update_over_bad_wifi(b):
    c = Case(b)
    c.p.lose, c.p.delay = 2, 0.05
    give_file(c, 100_000)
    check("answers that get lost cost nothing", c.until("sent > 30", 12))
    c.p.file = b""  # the plug was pulled for a moment
    check("after a new start of the panel, the page begins again", c.until(SAYS + ".includes('is installing')", 15) and c.p.file == made_up_bytes(100_000), len(c.p.file))
    c.p.update = {"step": "", "percent": 0, "version": "", "problem": "The update to 2026-12-29.0001-aaaaaaa did not work: its screen did not work. The panel goes on with the version before."}
    check("the panel's words when it did not work", c.until(PROBLEM + ".startsWith('The update to 2026-12-29.0001-aaaaaaa did not work: its screen')"), c.js(PROBLEM))
    check("another try is possible", c.js("!document.getElementById('pick').disabled") and c.js(SAYS) == "")
    c.p.lose_last = True  # by then, the panel is installing
    give_file(c, 20_000)
    check("a lost answer to the last piece is no problem", c.until(SAYS + ".includes('is installing')", 12) and c.js(PROBLEM) == "", c.js(PROBLEM))
    c.close()


@test
def two_updates_at_once(b):
    c = Case(b)
    other = b.page(width=1280, height=900, scale=1, mobile=False)
    other.open(c.url + "/#123456")
    assert other.until("!document.getElementById('settings').hidden"), "the settings do not appear"
    c.p.delay = 0.05
    give_file(c, 400_000)
    give_file(other, 500_000)
    words, end = ["", ""], time.monotonic() + 20
    while not any(words) and time.monotonic() < end:
        words = [p.js(PROBLEM) for p in (c, other)]
    check("two devices send different files: one gives way and says why", sorted(words) == ["", "The panel had to begin again three times. If another page is sending an update, too, close it. Then choose the file again."], words)
    check("and the file of the other one arrives", all(p.until(SAYS + ".includes('is installing')", 20) for p in (c, other)) and len(c.p.file) in (400_000, 500_000), len(c.p.file))
    c.p.update = {"step": "", "percent": 0, "version": "", "problem": "The update to 2026-12-29.0001-aaaaaaa did not work: its screen did not work. The panel goes on with the version before."}
    check("if it does not work, both say why", all(p.until(PROBLEM + ".startsWith('The update to 2026-12-29')") for p in (c, other)), [p.js(PROBLEM) for p in (c, other)])
    other.close()
    c.close()


@test
def change_during_a_trial(b):
    c = Case(b)
    c.p.update = {"step": "trying", "percent": 100, "version": "", "problem": ""}
    c.until(SAYS + ".startsWith('The panel is trying the new version.')")
    words = "[...document.querySelectorAll('.problem')].filter(p => p.textContent === 'The panel is trying a new version. Change this in a few minutes.').length"
    c.js("(e => { e.value = 3; e.dispatchEvent(new Event('input')) })(document.getElementById('light'))")
    c.until(words + " === 1")  # it moves the button below
    c.press(c.button("Replace the key"))
    c.press(c.button("Replace? Press again"))
    check("on trial, the light and the key have to wait", c.until(words + " === 2") and c.p.night["light"] == 6 and c.js("document.getElementById('light').value") == "6", c.js(words))
    c.p.update = {"step": "done", "percent": 0, "version": "", "problem": ""}
    check("afterwards, nothing says so any more", c.until(SAYS + " === 'The update is installed.'") and c.js(words) == 0, c.js(words))
    c.close()


WAIT = "The panel is trying a new version. Change this in a few minutes."
PROBLEMS = "[...document.querySelectorAll('.problem')].map(p => p.textContent).filter(t => t)"  # all the red words
ON_CARD = "[...document.querySelectorAll('#cards .label')].some(e => e.textContent === 'Studio')"


def type_name(c, silent=False):
    c.press(c.button("Edit", c.card("home")))
    if silent:
        c.p.silent.set()
    c.press(c.card("home") + ".querySelector('input')")
    c.type("Studio")
    c.key("Enter")


@test
def name_during_a_trial(b):
    c = Case(b)
    c.p.update = {"step": "trying", "percent": 100, "version": "", "problem": ""}
    c.until("state.update.step === 'trying'")
    type_name(c)
    check("on trial, a name has to wait, and the page says so", c.until(f"{PROBLEMS}.join() === {WAIT!r}"), c.js(PROBLEMS))
    c.p.update = {"step": "done", "percent": 0, "version": "", "problem": ""}
    check("afterwards it is saved by itself", c.until(ON_CARD), c.labels())
    check("and nothing says that it has to wait", c.until(PROBLEMS + ".length === 0", 2), c.js(PROBLEMS))
    c.close()


@test
def name_while_the_panel_starts(b):
    c = Case(b)
    c.p.update = {"step": "installing", "percent": 100, "version": "2026-12-29.0001-aaaaaaa", "problem": ""}
    c.until("state.update.step === 'installing'")
    type_name(c, silent=True)
    check("the panel starts the new version, so a name has to wait", c.until(f"{PROBLEMS}.join() === {SILENT!r}", 16) and c.text("#silent") == "", c.js(PROBLEMS))
    c.p.software, c.p.update = "2026-12-29.0001-aaaaaaa", {"step": "trying", "percent": 100, "version": "", "problem": ""}
    c.p.silent.clear()
    check("then the panel answers, and the page tells how long", c.until(f"{PROBLEMS}.join() === {WAIT!r}", 12), (c.js(PROBLEMS), c.changes()))
    c.p.software, c.p.update = "0.5.0", {"step": "", "percent": 0, "version": "", "problem": "The update to 2026-12-29.0001-aaaaaaa did not work: it stopped."}
    check("the version before comes back: now it has the name", c.until(ON_CARD), c.labels())
    c.close()


@test
def another_update_meanwhile(b):
    c = Case(b)
    c.p.file, c.p.size, c.p.update = made_up_bytes(20_000), 20_000, {"step": "installing", "percent": 9, "version": "2026-12-29.0001-aaaaaaa", "problem": ""}
    give_file(c, 20_000)  # another version can have the same size
    check("the panel does not take it for the one that it is installing", c.until("sent === null") and [l["status"] for l in c.p.log if l["path"].startswith("/api/v1/update?")] == [409])
    c.p.update = {"step": "", "percent": 0, "version": "", "problem": "The update to 2026-12-29.0001-aaaaaaa did not work: its screen did not work. The panel goes on with the version before."}
    check("the page shows the panel's reason, and not that it was busy", c.until(PROBLEM + ".startsWith('The update to 2026-12-29')"), c.js(PROBLEM))
    c.close()


@test
def pin_while_it_is_tried(b):
    c = Case(b)
    c.p.pin, c.p.software = "777777", "2026-12-29.0001-aaaaaaa"  # the new version could not read the saved one
    c.p.update = {"step": "trying", "percent": 100, "version": "", "problem": ""}
    check("the page asks for the PIN", c.until("!document.getElementById('ask').hidden"))
    c.type("777777")
    check("and then shows the trial", c.until("document.getElementById('ask').hidden && " + SAYS + ".startsWith('The panel is trying the new version.')"), c.js("document.getElementById('ask').hidden"))
    c.close()


@test
def back_to_the_page(b):
    c = Case(b)
    pages = lambda: len([l for l in c.p.log if l["path"] == "/"])
    first = pages()
    c.js("void (location.href = 'about:blank')")
    c.until("location.href === 'about:blank'")
    c.js("void history.back()")
    check("the browser asks the panel for the page again, because it can have a new one", c.until("typeof state === 'object' && !document.getElementById('settings').hidden") and pages() == first + 1, pages() - first)
    c.close()


@test
def update_with_a_wrong_file(b):
    c = Case(b)
    give_file(c, 50_000, "%PDF-1.7")
    check("the panel's words", c.until(PROBLEM + ".startsWith('This is no update for the panel.')"), c.js(PROBLEM))
    check("nothing more was sent", len([l for l in c.p.log if l["path"].startswith("/api/v1/update?")]) == 1)
    time.sleep(4)
    check("they stay", c.js(PROBLEM + ".startsWith('This is no update for the panel.')") and c.js(SAYS) == "" and c.js("document.getElementById('file').value") == "")
    give_file(c, 0)
    check("an empty file is none either", c.until("sent === null") and c.js(PROBLEM + ".startsWith('This is no update for the panel.')"))
    c.js("void (File.prototype.arrayBuffer = () => Promise.reject(new Error('it is in a cloud')))")
    give_file(c, 9000)
    check("a file that cannot be read", c.until(PROBLEM + ".startsWith('This device cannot read the file.')"), c.js(PROBLEM))
    c.js("delete File.prototype.arrayBuffer")
    give_file(c, 9000)
    check("the next one is taken, and the words go", c.until(SAYS + ".includes('is installing')") and c.js(PROBLEM) == "")
    c.close()


# ---- Asking every 3 seconds ----

@test
def polling(b):
    c = Case(b)
    time.sleep(10)
    at = [l["at"] for l in c.asked()]
    gaps = [round(b - a, 2) for a, b in zip(at, at[1:])]
    check(f"every 3 seconds {gaps}", 3 <= len(gaps) <= 4 and all(2.7 < g < 3.4 for g in gaps[1:]), gaps)
    c.p.delay = 3.6  # slower than the page asks
    time.sleep(9)
    c.press(c.card("work") + ".querySelector('.down')")
    c.until("document.querySelector('#cards .label').textContent === 'home'", 15)
    check("a slow panel is never asked twice at once", c.p.together == 1 and c.js("most") == 1, (c.p.together, c.js("most")))
    check("and does not count as silent", c.text("#silent") == "")
    c.p.delay = 0
    c.js("Object.defineProperty(document, 'hidden', {value: true, configurable: true}); document.dispatchEvent(new Event('visibilitychange'))")
    time.sleep(4)
    n = len(c.asked())
    time.sleep(6.5)
    check("a page that nobody sees does not ask", len(c.asked()) == n, len(c.asked()) - n)
    t = time.monotonic()
    c.js("delete document.hidden; document.dispatchEvent(new Event('visibilitychange'))")
    time.sleep(0.4)
    check("and asks at once when it is seen again", len(c.asked()) > n and c.asked()[n]["at"] - t < 0.15, [l["at"] - t for l in c.asked()[n:]])
    c.close()


@test
def silent(b):
    c = Case(b)
    c.press(c.button("Edit", c.card("home")))
    c.p.silent.set()
    t = time.time()
    check("a line at the top", c.until(f"document.getElementById('silent').textContent === '{SILENT}'", 12), c.text("#silent"))
    check(f"after 5 seconds ({time.time() - t:.1f} with the wait for the next question)", 4.9 < time.time() - t < 8.6)
    check("it is on the screen", c.js("(r => r.top === 0 && r.width === innerWidth && r.height >= 44)(document.getElementById('silent').getBoundingClientRect())"))
    check("everything stays", c.labels() == ["work", "home", "studio.two", "OpenAI"] and c.js(f"!{c.card('home')}.querySelector('.open').hidden"))
    check("(while a question is running)", c.until("busy !== null", 4))
    c.press(c.card("work") + ".querySelector('.down')")
    check("a button says the same at once", c.js(f"{c.card('work')}.querySelector('.problem').textContent") == SILENT)
    c.press(c.button("Edit", c.card("OpenAI")))
    c.press(c.card("OpenAI") + ".querySelector('input')")
    t = time.time()
    c.press(c.button("Done", c.card("OpenAI")))
    check("Done without a change closes at once, and says nothing", c.until(f"{c.card('OpenAI')}.querySelector('.open').hidden", 1) and c.js(f"{c.card('OpenAI')}.querySelector('.problem').textContent") == "", time.time() - t)
    c.press(c.button("Clear this week", c.card("home")))
    time.sleep(0.6)
    c.press(c.button("Clear? Press again", c.card("home")))
    check("the next one too", c.js(f"[{c.card('home')}, {c.card('work')}].map(e => e.querySelector('.problem').textContent)") == [SILENT, SILENT])
    c.until("busy !== null", 4)
    c.js("document.getElementById('zone').focus(); document.getElementById('zone').value = 'Europe/Berlin'; document.getElementById('zone').dispatchEvent(new Event('change'))")
    check("the zone says it at once as well", c.js("document.getElementById('zone').closest('.part').querySelector('.problem').textContent") == SILENT)
    check("a zone goes back", c.until("document.getElementById('zone').value === 'Asia/Bangkok'", 25), c.js("document.getElementById('zone').value"))
    check("with the same words", c.js("document.getElementById('zone').closest('.part').querySelector('.problem').textContent") == SILENT)
    c.press(c.card("home") + ".querySelector('input')")
    c.type("Studio")
    c.until("busy !== null", 4)
    c.key("Enter")
    check("a name says it at once as well", c.js(f"{c.card('home')}.querySelector('.problem').textContent") == SILENT)
    check("a name that cannot be saved stays in its field", c.js(f"{c.card('home')}.querySelector('input').value") == "Studio")
    c.press(c.button("Done", c.card("home")))
    check("no change has reached the panel", all(l["status"] == 0 for l in c.p.log if l["method"] == "POST"))
    c.p.silent.clear()
    check("when it answers again, the line goes", c.until("document.getElementById('silent').textContent === ''", 15))
    check("the name is saved by itself", c.until("[...document.querySelectorAll('#cards .label')].some(e => e.textContent === 'Studio')", 15), c.labels())
    check("no problem is left", c.until("[...document.querySelectorAll('.problem')].every(e => !e.textContent)"))
    check("never two questions at once", c.js("most") == 1, c.js("most"))
    c.p.odd = (200, "text/html", "<html>a router</html>")
    check("an answer that is not the panel's counts as none", c.until(f"document.getElementById('silent').textContent === '{SILENT}'"))
    c.p.odd = (503, "application/json", "")
    time.sleep(3.2)
    check("so does an empty one", c.text("#silent") == SILENT)
    c.p.odd = None
    c.until("document.getElementById('silent').textContent === ''")
    c.close()


@test
def silent_from_the_start(b):
    c = Case(b, "/", wait=False)
    c.until("!document.getElementById('ask').hidden")
    c.p.silent.set()
    c.type("123456")
    check("the line comes while the PIN is asked for", c.until(f"document.getElementById('silent').textContent === '{SILENT}'", 12))
    c.p.silent.clear()
    check("and the typed PIN works as soon as the panel answers", c.until("!document.getElementById('settings').hidden", 14))
    c.close()


# ---- Accounts ----

@test
def names(b):
    c = Case(b)
    edit = c.card("home") + ".querySelector('.main')"
    c.press(edit)
    check("Edit opens the card and becomes Done", c.js(f"[!{c.card('home')}.querySelector('.open').hidden, {edit}.textContent, {edit}.ariaExpanded]") == [True, "Done", "true"])
    field = "document.querySelector('#cards > .card:nth-of-type(2) input')"
    check("the field is empty and shows the address", c.js(f"[{field}.value, {field}.placeholder]") == ["", "home@example.org"])
    c.press(field)
    c.type("Studio 2")
    c.key("Enter")
    check("Enter saves", c.until("document.querySelectorAll('#cards .label')[1].textContent === 'Studio 2'"), c.changes())
    check("as this", c.changes() == [{"v": 1, "do": "rename", "name": "Studio 2", "provider": "claude", "account": "5e0a1c"}], c.changes())
    check("the preview shows it too", c.labels("#preview")[1] == "Studio 2")
    check("the card stays open", c.js("!document.querySelectorAll('.open')[1].hidden"))
    c.press(field)
    c.key("End")
    c.key("Backspace", 2)
    c.press("document.getElementById('full')")
    c.js("document.activeElement.blur()") if c.page.mobile else None  # a tap on nothing leaves a field only on a real phone
    check("leaving the field saves", c.until("document.querySelectorAll('#cards .label')[1].textContent === 'Studio'"), c.labels())
    c.press(field)
    c.key("End")
    c.type(" three four five")
    check("12 characters fit", c.js(f"{field}.value") == "Studio three", c.js(f"{field}.value"))
    c.press(edit.replace("'home'", "'Studio'"))
    check("Done saves and closes", c.until("document.querySelectorAll('.open')[1].hidden && document.querySelectorAll('#cards .label')[1].textContent === 'Studio three'"), c.labels())
    n = len(c.changes())
    c.press(c.button("Edit", c.card("Studio three")))
    c.press(c.button("Done", c.card("Studio three")))
    check("without a change, nothing is sent", c.until("document.querySelectorAll('.open')[1].hidden") and len(c.changes()) == n)
    c.press(c.button("Edit", c.card("Studio three")))
    c.press(field)
    c.js(f"{field}.select()")
    c.page.insert("Kaffee \u2615")
    c.key("Enter")
    check("the panel's words about an emoji", c.until("document.querySelectorAll('#cards .problem')[1].textContent.includes('no emoji')"), c.js("[...document.querySelectorAll('.problem')].map(e => e.textContent)"))
    c.press(c.card("work") + ".querySelector('.down')")
    c.until("document.querySelector('#cards .label').textContent !== 'work'")
    c.press(c.card("work") + ".querySelector('.up')")
    c.until("document.querySelector('#cards .label').textContent === 'work'")
    check("they stay while other things are changed", c.js("document.querySelectorAll('#cards .problem')[1].textContent.includes('no emoji')"))
    c.press(c.button("Done", c.card("Studio three")))
    time.sleep(0.4)
    check("the card stays open, with the text", c.js(f"[document.querySelectorAll('.open')[1].hidden, {field}.value]") == [False, "Kaffee \u2615"])
    c.press(field)
    c.js(f"{field}.select()")
    c.type("Studio three")
    c.key("Enter")
    check("the old name again: the words go", c.until("document.querySelectorAll('#cards .problem')[1].textContent === ''"))
    c.js(f"{field}.select()")
    c.page.insert("Ne\u0301le")
    c.key("Enter")
    check("a letter and its accent become one letter", c.until("document.querySelectorAll('#cards .label')[1].textContent === 'N\u00e9le'") and c.changes()[-1]["name"] == "N\u00e9le", c.changes()[-1])
    c.press(field)
    c.js(f"{field}.select()")
    c.key("Delete")
    c.press(c.button("Done", c.card("N\u00e9le")))
    check("an empty name: back to the address", c.until("document.querySelectorAll('#cards .label')[1].textContent === 'home'") and c.changes()[-1]["name"] == "", c.labels())
    c.close()


@test
def another_window(b):
    c = Case(b, width=1280, height=900, mobile=False)
    c.press(c.button("Edit", c.card("home")))
    field = "document.querySelectorAll('#cards input')[1]"
    c.press(field)
    c.type("Stu")
    c.js(f"{field}.dispatchEvent(new FocusEvent('blur'))")   # what happens when a person goes to another window: the field stays the active element
    check("the half name is saved", c.until("state.accounts[1].name === 'Stu'") and c.focused() != "BODY", c.changes())
    c.key("Backspace", 3)
    c.key("Enter")
    check("back to the old name: that is sent as well", c.until("state.accounts[1].name === ''"), c.changes())
    c.press(field)
    c.p.accounts[1].name = "Elsewhere"
    c.until("state.accounts[1].name === 'Elsewhere'")
    n = len(c.changes())
    c.key("Tab")
    check("a name from another device is not overwritten by a field that nobody has changed", c.until(f"{field}.value === 'Elsewhere'") and len(c.changes()) == n and c.p.accounts[1].name == "Elsewhere", c.changes()[n:])
    c.close()


@test
def texts_stay_texts(b):
    c = Case(b)
    evil = "<img src=x onerror=wrong.push('evil')>"
    c.p.accounts[0].email = evil + "\u2028@<b>x</b>"
    c.p.accounts[1].name = "<b>bold</b>"
    c.p.accounts[2].plan = c.p.accounts[2].computer = evil
    c.p.accounts[3].provider, c.p.accounts[3].email = "claude", ""
    c.p.see(evil)
    c.p.see("\u202egnirts &amp; \u0e01\u0e32\u0e41\u0e1f")
    c.p.server = {"name": evil, "open": False, "text": evil}
    c.until("document.querySelectorAll('#computers > li').length === 5")
    foreign = "document.querySelectorAll('#settings img, #settings b:not(#room > p > b, #far)').length + document.querySelector('#far').children.length"  # the page has three <b> of its own
    check("the words about a server are there", c.until("document.querySelector('#far').textContent.includes('<img')"))
    check("names, addresses, plans and computers are only text", c.js(foreign) == 0 and c.js("wrong.length") == 0, c.js(foreign))
    check("(the count would see one)", c.js("(() => { const e = document.querySelector('#cards .label'), old = e.textContent; e.innerHTML = '<b>x</b>'; const n = " + foreign + "; e.textContent = old; return n; })()") == 1)
    check("the whole address is there", c.js(f"document.querySelector('#cards .address').textContent") == evil + "\u2028@<b>x</b>", c.js("document.querySelector('#cards .address').textContent"))
    c.p.accounts[1].name = ""
    check("and drawing goes on", c.until("document.querySelectorAll('#cards .label')[1].textContent === 'home'"))
    check("an account without an address", c.js("document.querySelectorAll('#cards .card')[3].querySelector('.small').textContent.trim()") == "Pro 200", c.js("document.querySelectorAll('#cards .card')[3].querySelector('.small').textContent"))
    c.close()


@test
def typing_is_not_disturbed(b):
    c = Case(b, width=390, height=600)
    c.press(c.button("Edit", c.card("home")))
    field = c.card("home") + ".querySelector('input')"
    c.press(field)
    c.type("Stdio")
    c.key("ArrowLeft", 3)
    c.js(f"window.field = {field}")
    before = c.js("[scrollY, field.getBoundingClientRect().top]")
    p, now = c.p, c.p.now()
    p.accounts[0].name = "Changed"          # somebody else uses another device
    p.place(p.accounts[2], 0)
    p.accounts[3].used = 9900
    c.until("document.querySelector('#cards .label').textContent === 'studio.two'")
    check("the text, the cursor and the focus stay", c.js("[field.value, field.selectionStart, document.activeElement === field]") == ["Stdio", 2, True])
    after = c.js("[scrollY, field.getBoundingClientRect().top]")
    check(f"the field stays where it is {before[1]:.0f}, {after[1]:.0f}", abs(before[1] - after[1]) < 1)
    c.type("u")
    check("typing goes on", c.js("field.value") == "Studio")
    p.accounts[2].name = "Elsewhere"        # this very account gets a name on another device
    c.until("[...document.querySelectorAll('#cards .label')].some(e => e.textContent === 'Elsewhere')")
    check("also when this account changes", c.js("[field.value, field.selectionStart, document.activeElement === field]") == ["Studio", 3, True])
    c.key("Enter")
    check("and the typed name wins", c.until("[...document.querySelectorAll('#cards .label')].some(e => e.textContent === 'Studio')"), c.labels())
    check("the card is still open", c.js("!field.closest('.open').hidden"))
    c.close()


@test
def scroll_place_stays(b):
    for mobile in True, False:
        c = Case(b, width=390 if mobile else 1280, height=700, mobile=mobile)
        c.p.place(c.p.accounts[0], 4)
        c.until("document.querySelectorAll('#cards > .card').length === 3")
        for y in 300, 700, 1100, 1500, 99999:
            c.js(f"scrollTo({{top: {y}, behavior: 'instant'}})")
            time.sleep(0.1)
            seen = c.js("(e => { window.seen = e; return [e.outerHTML.slice(0, 40), e.getBoundingClientRect().top] })(document.elementFromPoint(innerWidth / 2, innerHeight / 2 + 2))")
            low = c.js("scrollY + innerHeight >= document.documentElement.scrollHeight - 1")
            a = c.p.add("claude", f"fff{y}", "new@example.com", "Ultra", 5, c.p.now() + DAY, "laptop", c.p.now())
            c.p.place(a, 0)
            c.until("document.querySelectorAll('#cards > .card').length === 4")
            after = c.js("seen.isConnected && seen.getBoundingClientRect().top")
            good = after is not False and abs(after - seen[1]) < 1.5
            check(f"{'phone' if mobile else 'computer'}, scrolled to {y}: a new card above does not move the page", good or "main" in seen[0] or "body" in seen[0], (seen, after, low))
            c.p.accounts.remove(a)
            c.p.count -= 1
            c.until("document.querySelectorAll('#cards > .card').length === 3")
        c.close()


@test
def order(b):
    c = Case(b, width=1280, height=900, mobile=False)
    arrows = "[...document.querySelectorAll('#cards .arrow')].map(b => b.disabled)"
    check("the arrows at the ends are off", c.js(arrows) == [True] + [False] * 6 + [True], c.js(arrows))
    c.press(c.card("home") + ".querySelector('.up')")
    check("up", c.until("document.querySelector('#cards .label').textContent === 'home'") and c.labels("#preview") == ["home", "work", "studio.two", "OpenAI"], c.labels("#preview"))
    check("as this", c.changes() == [{"v": 1, "do": "place", "place": 0, "provider": "claude", "account": "5e0a1c"}], c.changes())
    check("the focus stays with the account", c.focused() == "home: Edit", c.focused())
    c.js(c.card("home") + ".querySelector('.down').focus()")
    c.key("Enter")
    c.until("document.querySelectorAll('#cards .label')[1].textContent === 'home'")
    check("with the keyboard, the focus stays on the arrow", c.focused() == "home: Move down", c.focused())
    c.key(" ")
    c.until("document.querySelectorAll('#cards .label')[2].textContent === 'home'")
    c.key("Enter")
    c.until("document.querySelectorAll('#cards .label')[3].textContent === 'home'")
    check("at the end, it goes to Edit", c.labels() == ["work", "studio.two", "OpenAI", "home"] and c.focused() == "home: Edit", (c.labels(), c.focused()))
    c.p.delay = 0.3
    c.js(c.card("work") + ".querySelector('.down').focus()")
    c.key("Enter", 3)
    check("three quick presses of a key are three places", c.until("document.querySelectorAll('#cards .label')[3].textContent === 'work'"), c.labels())
    check("the panel has the same order", c.labels() == [a.whose()[0] for a in c.p.accounts] == ["studio.two", "OpenAI", "home", "work"], c.labels())
    c.close()


@test
def double_presses(b):
    """After the first press, another button can stand under the finger"""
    for mobile in True, False:
        c = Case(b, mobile=mobile, width=390 if mobile else 1280)
        twice = lambda find: (c.press(find, times=2, pause=0.2), time.sleep(0.4))
        what = "a double tap" if mobile else "a double click"
        for name in "work", "home":
            twice(c.button("Edit", c.card(name)))
        check(f"{what} on Edit opens the card", c.js("[...document.querySelectorAll('#cards .open')].map(e => e.hidden)") == [False, False, True, True])
        twice(c.button("Remove", c.card("work")))
        check(f"{what} on Remove removes one account", c.p.count == 3 and c.labels("#removed") == ["work"], (c.labels(), c.labels("#removed")))
        c.press(c.button("Remove", c.card("home")))
        c.until("document.querySelectorAll('#removed > .card').length === 2")
        twice(c.button("Add back", c.card("home")))
        check(f"{what} on Add back adds one", c.p.count == 3 and c.labels() == ["studio.two", "OpenAI", "home"], (c.labels(), c.labels("#removed")))
        twice(c.card("OpenAI") + ".querySelector('.up')")
        check(f"{what} on an arrow is one place", c.labels() == ["OpenAI", "studio.two", "home"], c.labels())
        for i in 1, 2, 1, 2, 0:
            c.press(f"document.querySelectorAll('#tabs button')[{i}]")
        check("quick presses on several tabs all count", c.js("document.querySelector('[aria-selected=true]').textContent") == "Windows")
        c.close()


@test
def double_keys(b):
    c = Case(b, width=1280, height=900, mobile=False)

    def on(text, **how):
        c.js(c.button(text, c.card("work") if text != "Replace the key" else "document") + ".focus()")
        c.key("Enter", **how)
        time.sleep(0.4)
    on("Edit", times=2, pause=0.2)
    check("a double Enter on Edit opens the card", not c.js(f"{c.card('work')}.querySelector('.open').hidden"))
    on("Clear this week", held=1.5)
    on("Replace the key", held=1.5)
    time.sleep(5)                                  # until the buttons have their usual texts again
    on("Clear this week", times=2, pause=0.2)
    on("Replace the key", times=2, pause=0.2)
    check("Enter twice, or held down, neither clears nor replaces", not c.changes(), c.changes())
    on("Remove", times=2, pause=0.2)
    check("on Remove, it does not undo itself", c.labels("#removed") == ["work"], (c.labels(), c.labels("#removed")))
    c.close()


@test
def clear(b):
    for mobile in True, False:
        c = Case(b, mobile=mobile, width=390 if mobile else 1280)
        c.press(c.button("Edit", c.card("work")))
        c.press(c.button("Clear this week", c.card("work")))
        check("the first press asks", c.js(f"!!{c.button('Clear? Press again', c.card('work'))}"))
        time.sleep(3.2)
        check("it still asks after another drawing", c.js(f"!!{c.button('Clear? Press again', c.card('work'))}"))
        time.sleep(2.2)
        check("and goes back after a few seconds", c.js(f"!!{c.button('Clear this week', c.card('work'))}") and not c.changes())
        c.press(c.button("Clear this week", c.card("work")), times=2)
        time.sleep(0.3)
        check("a double click does not clear", not c.changes() and c.js(f"!!{c.button('Clear? Press again', c.card('work'))}"))
        time.sleep(0.4)
        c.press(c.button("Clear? Press again", c.card("work")))
        check("the second press clears", c.until("document.querySelector('#preview .number').textContent === '\u2013'") and c.changes() == [{"v": 1, "do": "clear", "provider": "claude", "account": "a81f36"}], c.changes())
        check("the tank is an outline without a line", c.js("(e => [e.className, e.querySelector('.line').hidden, getComputedStyle(e.querySelector('.tank')).borderStyle])(document.querySelector('#preview li'))") == ["outline", True, "dashed"])
        check("the note says so", c.js(f"{c.card('work')}.querySelector('.note').textContent") == "Waiting for the next report")
        check("the button is as before", c.js(f"!!{c.button('Clear this week', c.card('work'))}"))
        c.close()


@test
def remove_and_add_back(b):
    c = Case(b, width=1280, height=900, mobile=False)
    check("nothing is removed at first", c.js("document.getElementById('gone').hidden && document.getElementById('room').hidden && !document.getElementById('full').hidden"))
    c.press(c.button("Edit", c.card("home")))
    c.press(c.button("Remove", c.card("home")))
    check("Remove", c.until("document.querySelectorAll('#removed > .card').length === 1") and c.labels() == ["work", "studio.two", "OpenAI"], c.labels())
    check("as this", c.changes() == [{"v": 1, "do": "place", "place": None, "provider": "claude", "account": "5e0a1c"}], c.changes())
    check("the preview has a free place", c.labels("#preview") == ["work", "studio.two", "OpenAI", "Free"])
    check("the text about adding has changed", c.js("!document.getElementById('room').hidden && document.getElementById('full').hidden && !document.getElementById('gone').hidden"))
    check("the focus is on Add back", c.focused() == "home: Add back", c.focused())
    a = c.p.add("claude", "ffffff", "fifth@example.com", "Ultra", 5, c.p.now() + 5 * DAY, "laptop", c.p.now(), added_at=c.p.now())
    check("a new account appears by itself, marked as new", c.until("document.querySelectorAll('#cards > .card').length === 4") and c.js(f"!{c.card('fifth')}.querySelector('.new').hidden"))
    c.press(c.button("Add back"))
    check("the panel is full: its words stand beside the button", c.until("document.querySelector('#removed .problem').textContent === 'The panel is full. Remove an account first.'"))
    c.press(c.button("Edit", c.card("work")))
    c.press(c.button("Remove", c.card("work")))
    c.until("document.querySelectorAll('#removed > .card').length === 2")
    check("those words are gone after the next change", c.js("[...document.querySelectorAll('.problem')].every(e => !e.textContent)"))
    c.press(c.button("Add back", c.card("home")))
    check("Add back puts it at the last place", c.until("document.querySelectorAll('#removed > .card').length === 1") and c.labels() == ["studio.two", "OpenAI", "fifth", "home"], c.labels())
    check("its card is closed", c.js(f"{c.card('home')}.querySelector('.open').hidden"))
    c.p.accounts.remove(c.p.accounts[-1])
    c.press(c.button("Add back", c.card("work")))
    check("an account that the panel has forgotten", c.until("document.querySelectorAll('#removed > .card').length === 0 || document.querySelector('#removed .problem').textContent.includes('does not know this account')"))
    c.close()


# ---- Setting up a computer ----

@test
def tabs(b):
    for platform, tab in ("Win32", "Windows"), ("MacIntel", "Mac"), ("Linux x86_64", "Linux"), ("iPhone", "Windows"), ("Linux armv81", "Windows"):
        c = Case(b, platform=platform)
        check(f"{platform}: {tab} is open", c.js("document.querySelector('[aria-selected=true]').textContent") == tab, c.js("[navigator.platform, document.querySelector('[aria-selected=true]').textContent]"))
        c.close()
    c = Case(b, width=1280, height=900, mobile=False)
    c.js("document.querySelector('#tabs button').focus()")
    c.key("ArrowRight")
    check("the arrow keys go through the tabs", c.js("[document.activeElement.textContent, document.querySelector('[aria-selected=true]').textContent]") == ["Mac", "Mac"])
    c.key("ArrowRight", 5)
    check("up to the last", c.js("document.activeElement.textContent") == "Always-on server")
    c.key("ArrowLeft")
    check("only the open one can be reached with Tab", c.js("[...document.querySelectorAll('#tabs button')].map(e => e.tabIndex)") == [-1, -1, -1, 0, -1])
    c.key("Tab")
    check("then comes the name of the workstation", c.focused() == "station", c.focused())
    undo = lambda: " ".join(c.js("document.getElementById('there').parentElement.textContent").split()).split("sign in. ")[1]
    check("it says where to undo it", undo() == "To undo that, type on the workstation: ~/.tokentanks/tokentanks-reporter remove", undo())
    check("without a name, the button is off", c.js("document.getElementById('copy').disabled") and c.text("#command").endswith(" NAME") and c.text("#odd") == "")
    for name, good in ("workstation-1", True), ("me@192.168.1.7", True), ("Host_2.example", True), ("me@[fe80::1]", False), ("two words", False), ("a;b", False), ("-oProxy", False), ("b\u00fcro", False), ("$(x)", False), ("me@host:22 ", True):
        c.js("document.getElementById('station').value = ''")
        c.page.insert(name)
        now = c.js("[document.getElementById('copy').disabled, document.getElementById('command').textContent, document.getElementById('odd').textContent !== '']")
        check(f"{name!r}: {'good' if good else 'not good, and it says so'}", now == [not good, "~/.tokentanks/tokentanks-reporter workstation " + (name.strip() if good else "NAME"), not good], now)
    c.js("document.getElementById('station').value = ''")
    c.press("document.getElementById('station')")
    c.type("ws1")
    c.key("Tab")
    check("then comes the name on the panel", c.focused() == "called", c.focused())
    for name, good in ("Big one", True), ("laptop-2_b.c", True), ("\u0e17\u0e35\u0e48\u0e17\u0e33\u0e07\u0e32\u0e19", True), ("B\u00fcro ", True), ("a;b", False), ("-x", False), ("$(x)", False), ("it's", False), ('"', False), ("`x`", False), (" ", True):
        c.js("document.getElementById('called').value = ''")
        c.page.insert(name)
        now = c.js("[document.getElementById('copy').disabled, document.getElementById('command').textContent, document.getElementById('odd').textContent !== '']")
        check(f"called {name!r}: {'good' if good else 'not good, and it says so'}", now == [not good, "~/.tokentanks/tokentanks-reporter workstation ws1" + (" " + name.strip() if good and name.strip() else ""), not good], now)
    c.js("document.getElementById('called').value = 'Big one'")
    for i, end in enumerate((c.p.key + " Big one } else { 'The", c.p.key + ' Big one; echo "The', c.p.key + " Big one' | sh -c ")):
        c.press(f"document.querySelectorAll('#tabs button')[{i}]")
        check("the name stands in the command", end in c.text("#command"), c.text("#command"))
    check("a computer undoes it itself", undo() == "To undo that: ~/.tokentanks/tokentanks-reporter remove", undo())
    c.press(c.button("Always-on server"))
    check("a server takes the same two names", c.text("#command") == "~/.tokentanks/tokentanks-reporter server ws1 Big one" and c.text("#which") == "Name of the server", c.text("#command"))
    check("it says that a finger is needed", 'Then touch "Yes, use it" on the panel:' in c.text("#how"), c.text("#how"))
    small = " ".join(c.js("document.getElementById('there').parentElement.textContent").split())
    check("what it does there, and where to undo it", "starts it whenever the server runs. The panel gets a key there that can start only the reporter. "
          "To undo that, type on the server: ~/.tokentanks/tokentanks-reporter remove" in small, small)
    c.close()


@test
def the_server(b):
    c = Case(b)
    check("without a server, nothing is said about it", c.js("document.getElementById('server').hidden"))
    c.p.server = {"name": "me@ws1.example.net", "open": False, "text": "Nobody answers. It is off, or this network blocks the way."}
    check("the panel's words", c.until("!document.getElementById('server').hidden") and (c.text("#far"), c.text("#reached")) == ("me@ws1.example.net", "Nobody answers. It is off, or this network blocks the way."), c.text("#reached"))
    c.p.server = {**c.p.server, "open": True, "text": "connected"}
    check("connected", c.until("document.getElementById('reached').textContent === 'It is connected.'"))
    c.press(c.button("Do not use it any more"))
    time.sleep(0.6)
    check("the first press only asks", not c.changes() and c.js(f"!!{c.button('Stop? Press again')}"))
    c.press(c.button("Stop? Press again"))
    check("the second ends it", c.until("document.getElementById('server').hidden") and c.changes() == [{"v": 1, "do": "no server"}], c.changes())
    c.close()


@test
def programs(b):
    c = Case(b)
    whole = dict(c.p.programs)
    check("the command has the panel's address, key and checksum", all(x in c.text("#command") for x in ("http://192.168.1.20:81/windows-amd64", "setup http://192.168.1.20 " + c.p.key, c.p.listed()["systems"][0]["sha256"])))
    old = c.text("#command")
    c.press(c.button("Replace the key"))
    check("the key: the first press asks", c.js(f"!!{c.button('Replace? Press again')}") and not c.changes())
    time.sleep(0.6)
    c.press(c.button("Replace? Press again"))
    check("the second replaces it", c.until("document.getElementById('replaced').textContent") and c.changes() == [{"v": 1, "do": "new key"}], c.changes())
    check("the command has the new key", c.p.key in c.text("#command") and c.text("#command") != old)
    print("        ", c.text("#replaced"))
    del c.p.programs["darwin-amd64"]
    c.press(c.button("Mac"))
    check("one of the two for Mac is missing", c.until("document.getElementById('missing').textContent.includes('Mac') && document.getElementById('ready').hidden"), c.text("#missing"))
    c.press(c.button("Linux"))
    check("Linux is still there", c.js("!document.getElementById('ready').hidden") and c.text("#missing") == "")
    del c.p.programs["linux-amd64"]
    c.press(c.button("Workstation over SSH"))
    check("without Linux, no workstation", c.until("document.getElementById('missing').textContent.includes('Linux') && document.getElementById('ready').hidden"))
    c.p.programs = None
    c.press(c.button("Windows"))
    check("no programs at all", c.until("document.getElementById('missing').textContent.includes('Windows') && document.getElementById('ready').hidden"), c.text("#missing"))
    c.p.programs = whole
    check("they come back", c.until("!document.getElementById('ready').hidden && document.getElementById('missing').textContent === ''"))
    real = c.p.settings

    def late(method, pin, body):
        answer = real(method, pin, body)
        time.sleep(5.6 if method == "POST" else 0)
        return answer
    c.js("document.getElementById('replaced').textContent = ''")
    old, c.p.settings = c.p.key, late
    c.press(c.button("Replace the key"))
    c.press(c.button("Replace? Press again"))
    c.until("document.getElementById('silent').textContent", 9)
    c.until("!document.getElementById('silent').textContent", 14)
    c.p.settings = real
    check("a new key whose answer was lost: the page says it nevertheless", c.p.key != old and c.p.key in c.text("#command") and "every computer" in c.text("#replaced") and "not the panel's server" in c.text("#replaced"), c.text("#replaced"))
    check("the computers are listed", c.js("[...document.querySelectorAll('#computers > li')].map(e => e.textContent.trim())") == ["laptop 3 min ago", "MacBook Pro 4 min ago", "workstation-1 9 min ago"], c.js("[...document.querySelectorAll('#computers > li')].map(e => e.textContent)"))
    c.p.see("new one")
    check("a new computer appears by itself, at the top", c.until("document.querySelector('#computers .name').textContent === 'new one'"))
    c.p.computers = []
    check("none yet", c.until("!document.getElementById('none').hidden && document.querySelectorAll('#computers > li').length === 0"))
    c.close()


@test
def not_copied(b):
    c = Case(b, init="document.execCommand = () => false;")
    c.press(c.button("Copy the command"))
    check("if copying fails, it says so and selects the command", c.js(f"!!{c.button('Not copied')}") and c.js("getSelection().toString()") == c.text("#command"), c.js("getSelection().toString()"))
    time.sleep(3.1)
    check("then the button is as before", c.js(f"!!{c.button('Copy the command')}"))
    check("no field is left behind", c.js("document.querySelectorAll('textarea').length") == 0)
    c.close()


@test
def copied(b):
    c = Case(b, init="document.execCommand = () => true;", width=1280, height=900, mobile=False)
    for what, do in (("another tab", lambda: c.press(c.button("Linux"))), ("a new key", lambda: setattr(c.p, "key", "f" * 32)), ("a name", lambda: (c.press("document.getElementById('called')"), c.type("x")))):
        c.press("document.getElementById('copy')")
        check("Copied", c.text("#copy") == "Copied", c.text("#copy"))
        old = c.text("#command")
        do()
        check(f"after {what}, it does not say that this command is copied", c.until(f"document.getElementById('command').textContent !== {json.dumps(old)}") and c.text("#copy") == "Copy the command", c.text("#copy"))
    c.close()


# ---- Time zone ----

@test
def zones(b):
    c = Case(b, width=1280, height=900, mobile=False, zone="Europe/Berlin")
    check("all zones, with the panel's one chosen", c.js("[document.getElementById('zone').options.length, document.getElementById('zone').value]") == [419, "Asia/Bangkok"])
    check("the panel's clock", c.text("#clock") == "The panel shows Monday, 09:12.", c.text("#clock"))
    check("this device has another one", c.text("#own") == "Use Europe/Berlin, as on this device" and c.js("!document.getElementById('own').hidden"))
    c.p.delay = 0.5
    c.until(f"busy !== null")                # exactly while the page asks for the state
    c.press("document.getElementById('own')")
    check("one press takes it, also during a question", c.until("document.getElementById('own').hidden") and c.changes() == [{"v": 1, "do": "zone", "zone": "Europe/Berlin", "rule": "CET-1CEST,M3.5.0,M10.5.0/3"}], c.changes())
    c.p.delay = 0
    check("the list and the clock follow", c.until("document.getElementById('zone').value === 'Europe/Berlin' && document.getElementById('clock').textContent === 'The panel shows Monday, 03:12.'"), c.text("#clock"))
    c.js("document.getElementById('zone').focus()")
    c.key("ArrowDown")
    check("with the keyboard", c.until("document.getElementById('clock').textContent") and c.until("state.zone !== 'Europe/Berlin'") and c.changes()[-1]["zone"] == "Europe/Bratislava", c.changes()[-1])
    c.p.delay, n = 0.4, len(c.changes())
    c.key("ArrowDown", 12)
    last = c.js("document.getElementById('zone').value")
    c.until(f"state.zone === '{last}'", 10)
    time.sleep(1)
    check(f"twelve quick steps end at the last one, {last}, with few messages ({len(c.changes()) - n})", c.p.zone == last and len(c.changes()) - n <= 4, (c.p.zone, last))
    c.p.delay = 0
    c.p.zone = "Asia/Tokyo"
    time.sleep(3.3)
    check("the list is left alone while it has the focus", c.js("document.getElementById('zone').value") == last)
    c.js("document.activeElement.blur()")
    check("and follows afterwards", c.until("document.getElementById('zone').value === 'Asia/Tokyo'"))
    c.js("document.getElementById('own').focus()")
    c.key("Enter")
    check("when the button for this device's zone has gone, the list has the focus", c.until("document.getElementById('own').hidden") and c.focused() == "zone", c.focused())
    c.p.start = 0
    check("without the time", c.until("document.getElementById('clock').textContent === 'The panel does not know the time yet.'"))
    check("the ages are gone from the notes", c.js("document.querySelector('.note').textContent") == "Last report from laptop", c.js("document.querySelector('.note').textContent"))
    c.close()
    for zone in "Asia/Kolkata", "Asia/Ho_Chi_Minh", "Europe/Kyiv", "America/New_York", "Etc/UTC", "America/Argentina/Buenos_Aires", "Asia/Kathmandu", "Asia/Yangon":
        c = Case(b, zone=zone)
        check(f"a browser in {zone} gets the button", c.js("own") == zone and c.js("!document.getElementById('own').hidden"), c.js("own"))
        c.close()


@test
def light_at_night(b):
    c = Case(b, width=1280, height=900, mobile=False)
    values = "['from', 'until', 'light'].map(id => document.getElementById(id).value).join()"
    times = "['from', 'until'].map(id => document.getElementById(id).selectedOptions[0].textContent).join()"
    check("the hours and the light of the panel", c.js(values) == "46,14,6" and c.js(times) == "23:00,07:00", c.js(values) + c.js(times))
    c.p.delay = 0.4
    c.js("document.getElementById('light').focus()")
    c.key("ArrowLeft", 4)
    check("four quick steps: the last one counts, with few messages", c.until("state.night.light === 2") and len(c.changes()) <= 3
          and c.changes()[-1] == {"v": 1, "do": "night", "light": 2}, c.changes())
    c.p.delay = 0
    c.p.night = {"from": 44, "until": 12, "light": 8}  # meanwhile on the panel itself
    check("the slider follows the panel, also with the focus", c.until(f"{values} === '44,12,8'"), c.js(values))
    c.js("document.getElementById('from').focus()")
    c.p.night = {"from": 40, "until": 13, "light": 9}
    check("a list with the focus is left alone, because it may be open", c.until(f"{values} === '44,13,9'"), c.js(values))
    c.key("ArrowDown")
    check("another time, and the rest stays as the panel has it", c.until("state.night.from === 45") and c.p.night == {"from": 45, "until": 13, "light": 9}, c.p.night)
    c.js("document.activeElement.blur()")
    c.p.silent.set()
    c.js("(e => { e.value = 3; e.dispatchEvent(new Event('input')) })(document.getElementById('light'))")
    problem = "document.getElementById('light').closest('.part').querySelector('.problem').textContent"
    check("without an answer, it goes back and says why", c.until(f"{problem} === {SILENT!r}", 25) and c.until(f"document.getElementById('light').value !== '3'"), c.js(values))
    c.close()


@test
def thumb_on_the_slider(b):
    c = Case(b)
    slider = "document.getElementById('light')"
    c.js(slider + ".scrollIntoView({block: 'center', behavior: 'instant'})")
    x, y, wide, top = c.js(f"(r => [r.x, r.y + r.height / 2, r.width, scrollY])({slider}.getBoundingClientRect())")
    touch = lambda kind, *points: c.page.call("Input.dispatchTouchEvent", {"type": kind, "touchPoints": [{"x": x, "y": y} for x, y in points]})
    for rests in 0, 0.7:
        c.js(slider + ".scrollIntoView({block: 'center', behavior: 'instant'})")
        y = c.js(f"(r => r.y + r.height / 2)({slider}.getBoundingClientRect())")
        touch("touchStart", (x + wide * 0.9, y))
        time.sleep(rests)
        for i in range(1, 13):
            time.sleep(0.012)
            touch("touchMove", (x + wide * 0.9, y - 20 * i))
        touch("touchEnd")
        check(f"a thumb that lands on the slider, rests for {rests} s and then scrolls the page", c.until(f"scrollY > {top + 100}"), c.js("scrollY"))
        time.sleep(0.5)
        check("changes no light, not even for a moment", c.until("busy === null") and not c.changes() and c.js(slider + ".value") == "6", (c.p.night, c.changes()))
    c.js(slider + ".scrollIntoView({block: 'center', behavior: 'instant'})")
    y = c.js(f"(r => r.y + r.height / 2)({slider}.getBoundingClientRect())")
    touch("touchStart", (x + wide * 0.55, y))
    for i in range(1, 13):
        time.sleep(0.012)
        touch("touchMove", (x + wide * (0.55 - 0.035 * i), y + i % 3))
    touch("touchEnd")
    check("one that slides it does", c.until("busy === null && state.night.light <= 2") and c.p.night["light"] == int(c.js(slider + ".value")), (c.p.night, c.changes()))
    check("and the panel shows it on the way", len(c.changes()) > 1, c.changes())
    touch("touchStart", (x + wide * 0.9, y))
    time.sleep(0.1)
    touch("touchEnd")
    check("a tap counts, too", c.until("busy === null && state.night.light === 9") and c.p.night["light"] == 9, (c.p.night, c.changes()))
    before = len(c.changes())
    touch("touchStart", (x + wide * 0.86, y))  # on the thumb of the slider, so it does not move
    c.p.night = {**c.p.night, "light": 3}  # meanwhile on the panel itself
    c.until("state.night.light === 3")
    for i in range(1, 13):
        time.sleep(0.012)
        touch("touchMove", (x + wide * 0.86, y - 20 * i))
    touch("touchEnd")
    time.sleep(0.5)
    check("what was changed on the panel meanwhile stays", c.p.night["light"] == 3 and len(c.changes()) == before and c.js(slider + ".value") == "3", (c.p.night, c.changes()[before:]))
    c.close()


@test
def mouse_on_the_slider(b):
    c = Case(b, width=1280, height=900, mobile=False)
    slider = "document.getElementById('light')"
    c.js(slider + ".scrollIntoView({block: 'center', behavior: 'instant'})")
    x, y, wide = c.js(f"(r => [r.x, r.y + r.height / 2, r.width])({slider}.getBoundingClientRect())")
    mouse = lambda kind, at: c.page.call("Input.dispatchMouseEvent", {"type": kind, "x": x + wide * at, "y": y, "button": "left", "buttons": 1, "clickCount": 1})
    mouse("mousePressed", 0.95), mouse("mouseReleased", 0.95)
    check("a click beside its thumb", c.until("busy === null && state.night.light === 10") and c.p.night["light"] == 10 and len(c.changes()) == 1, (c.p.night, c.changes()))
    mouse("mousePressed", 0.95)
    for i in range(1, 16):
        mouse("mouseMoved", 0.95 - 0.05 * i)
        time.sleep(0.02)
    check("while the mouse pulls it, the panel shows each step", c.until("state.night.light <= 3") and len(c.changes()) > 2, (c.p.night, c.changes()))
    mouse("mouseReleased", 0.2)
    check("and keeps the last one", c.until("busy === null") and c.p.night["light"] == int(c.js(slider + ".value")) <= 3, (c.p.night, c.changes()))
    c.close()


# So many changes do not reach the panel (lost), or its answer does not come back (unheard)
LOSING = ("window.lost = window.unheard = 0; const g = window.fetch; window.fetch = (...a) => a[1].method !== 'POST' ? g(...a)"
          " : lost-- > 0 ? new Promise((_, no) => setTimeout(() => no(new TypeError('lost')), 900))"
          " : unheard-- > 0 ? g(...a).then(() => { throw new TypeError('unheard') }) : g(...a);")


@test
def night_from_both_sides(b):
    c = Case(b, width=1280, height=900, mobile=False, init=LOSING)
    values = "['from', 'until', 'light'].map(id => document.getElementById(id).value).join()"
    c.p.night = {"from": 44, "until": 12, "light": 6}  # on the panel itself, a moment before
    c.js("(e => { e.value = 4; e.dispatchEvent(new Event('input')) })(document.getElementById('light'))")
    check("a step from here leaves the hours alone that were just chosen on the panel", c.until("state.night.light === 4") and c.p.night == {"from": 44, "until": 12, "light": 4}, c.p.night)
    c.js("document.getElementById('from').focus(); unheard = 1")
    c.key("ArrowUp")
    check("the panel has the new hour, but its answer got lost: at last the list shows it", c.until(f"!busy && unheard <= 0 && {values} === '43,12,4'", 15) and c.p.night["from"] == 43, (c.js(values), c.p.night))
    c.js("lost = 2; document.getElementById('from').focus()")
    c.key("ArrowUp")
    c.js("(e => { e.value = 9; e.dispatchEvent(new Event('input')) })(document.getElementById('light'))")
    check("two changes that got lost: both go back", c.until(f"!busy && lost <= 0 && {values} === '43,12,4'", 15) and c.p.night == {"from": 43, "until": 12, "light": 4}, (c.js(values), c.p.night))
    c.js("document.getElementById('light').focus(); lost = 1")
    c.key("ArrowRight")
    c.until(f"!busy && lost <= 0 && {values} === '43,12,4'", 15)
    c.key("ArrowRight", 2)
    check("after a lost step, the keys go on with the slider", c.until("state.night.light === 6") and c.focused() == "light", (c.js(values), c.focused()))
    c.close()


@test
def lost_zone(b):
    c = Case(b, width=1280, height=900, mobile=False, init=LOSING)
    c.js("document.getElementById('zone').focus(); lost = 1")
    c.key("ArrowDown")                     # this message gets lost
    c.until("busy !== null && lost === 0")
    c.key("ArrowDown")                     # and this one waits meanwhile
    shown = "document.getElementById('zone').value"
    check("the choice after a lost one is saved", c.until("state.zone === 'Asia/Beirut'"), c.changes())
    check("and the list shows it, although it has the focus", c.js(shown) == "Asia/Beirut" and c.focused() == "zone", c.js(shown))
    c.js("lost = 1")
    c.key("ArrowDown")
    check("if the last one is lost, the list shows the panel's zone", c.until(f"{shown} === 'Asia/Beirut' && lost <= 0 && !busy") and c.p.zone == "Asia/Beirut", c.js(shown))
    c.js("document.getElementById('zone').focus(); unheard = 1")
    c.key("ArrowDown")
    check("if only the answer is lost, too", c.until(f"!busy && unheard <= 0 && {shown} !== 'Asia/Beirut'", 15) and c.js(shown) == c.p.zone, (c.js(shown), c.p.zone))
    c.close()


@test
def storage_forbidden(b):
    no = "Object.defineProperty(window, 'localStorage', {configurable: true, get() { throw new DOMException('forbidden', 'SecurityError'); }});"
    c = Case(b, init=no, wait=False)
    check("with the code from the panel, the page works", c.until("!document.getElementById('settings').hidden"), c.js("wrong"))
    c.close()
    c = Case(b, "/", init=no, wait=False)
    check("without it, it asks for the PIN", c.until("!document.getElementById('ask').hidden"), c.js("wrong"))
    if c.js("!document.getElementById('ask').hidden"):
        c.type("111111")
        check("a wrong one: the panel's words", c.until("document.querySelector('#ask .problem').textContent === 'That is not the PIN on the panel.'"))
        c.type("123456")
        check("the right one works", c.until("!document.getElementById('settings').hidden"))
    c.close()
    for what, init in (("is null", "Object.defineProperty(window, 'localStorage', {value: null});"),
                       ("is full", "try { localStorage.x = 'x'.repeat(5242880 - 1); } catch { } for (let i = 0; i < 20; i++) try { localStorage['y' + i] = ''; } catch { }")):
        c = Case(b, init=init, wait=False)
        check(f"if the storage {what}, the page works, and the PIN leaves the address", c.until("!document.getElementById('settings').hidden", 3) and c.js("location.hash") == "", c.js("wrong"))
        c.js("window.wrong = []; localStorage?.clear()")
        c.close()
    c = Case(b, init="Intl.DateTimeFormat.prototype.resolvedOptions = () => ({});", wait=False)
    check("a browser that does not tell its time zone", c.until("!document.getElementById('settings').hidden", 3) and c.js("document.getElementById('own').hidden"), c.js("wrong"))
    c.close()


@test
def open_list(b):
    for mobile in False, True:
        c = Case(b, width=390 if mobile else 1280, height=800, mobile=mobile)
        who = "phone" if mobile else "computer"
        is_open = lambda: [n[3].get("expanded") for n in c.page.tree() if n[0] == "combobox"][:1]  # the zones are the first list
        c.js("document.getElementById('zone').scrollIntoView({block: 'center'})")
        c.press("document.getElementById('zone')")
        time.sleep(0.4)
        check(f"{who}: the list is open", is_open() == [True], is_open())
        n = len(c.asked())
        c.p.accounts[0].used = 9000
        c.p.see("another computer")
        time.sleep(6.3)
        check(f"{who}: after two more drawings it is still open", len(c.asked()) >= n + 2 and c.js("document.querySelector('#preview .number').textContent") == "10%" and is_open() == [True], is_open())
        c.p.place(c.p.accounts[0], 4)
        time.sleep(3.3)
        print(f"         {who}: after a card above has gone, it is", "open" if is_open() == [True] else "closed", "- the zone is", c.js("document.getElementById('zone').value"))
        if is_open() == [True] and not mobile:
            c.key("ArrowDown", 2)
            check("nothing is sent while a person looks through the list", not c.changes(), c.changes())
            c.key("Enter")
            # Not always the second one below: Chrome marks another entry when a line has appeared above the open list
            check("Enter takes a zone", c.until("state.zone !== 'Asia/Bangkok'") and c.changes()[-1]["zone"] == c.p.zone == c.js("document.getElementById('zone').value"), c.changes())
        c.close()


@test
def only_keys(b):
    c = Case(b, width=1280, height=900, mobile=False)
    c.p.place(c.p.accounts[3], 4)
    c.p.zone = "Europe/Berlin"
    c.until("!document.getElementById('gone').hidden && !document.getElementById('own').hidden")
    way = []
    for _ in range(40):
        c.key("Tab")
        way.append(c.focused())
        if way[-1] == "BODY":
            break
        shown = c.js("(e => { const r = e.getBoundingClientRect(), s = getComputedStyle(e); return r.top >= 0 && r.bottom <= innerHeight && s.outlineStyle === 'solid' && s.outlineWidth === '2px' })(document.activeElement)")
        if not shown:
            check(f"{way[-1]} can be seen, with a ring", False)
    print("         the way:", way)
    check("every control can be reached", way[:-1] == ["work: Move down", "work: Edit", "home: Move up", "home: Move down", "home: Edit", "studio.two: Move up", "studio.two: Edit", "OpenAI: Add back", "A", "BUTTON", "called", "copy", "zone", "own", "from", "until", "light", "BUTTON", "pick"], way)
    c.close()                                      # after the last Tab, the browser's own bar has the focus
    c = Case(b, width=1280, height=900, mobile=False)
    c.p.place(c.p.accounts[3], 4)
    c.until("!document.getElementById('gone').hidden")
    c.js("document.querySelectorAll('.main')[1].focus()")
    c.key("Enter")
    c.key("Tab")
    check("in an open card the name comes next", c.js("document.activeElement.tagName") == "INPUT")
    c.type("Keys")
    c.key("Tab")
    check("leaving the field with Tab saves", c.until("[...document.querySelectorAll('#cards .label')].some(e => e.textContent === 'Keys')"))
    check("and the focus is on the next button", c.focused() == "Keys: Clear this week", c.focused())
    c.key(" ")
    time.sleep(0.6)
    c.key(" ")
    check("two presses on the space bar clear", c.until("document.querySelectorAll('#preview .number')[1].textContent === '\u2013'"))
    c.key("Tab")
    c.key("Enter")
    check("Remove, and then Add back has the focus", c.until("document.querySelectorAll('#removed > .card').length === 2") and c.focused() == "Keys: Add back", c.focused())
    c.key("Enter")
    check("Add back, and then Edit has the focus", c.until("document.querySelectorAll('#removed > .card').length === 1") and c.focused() == "Keys: Edit", c.focused())
    c.page.shot(WORK / "keys.png", whole=False)
    c.close()


# ---- Looks that can be measured ----

@test
def measures(b):
    c = Case(b)
    c.p.place(c.p.accounts[2], 4)
    c.p.zone = "Europe/Berlin"
    c.until("!document.getElementById('gone').hidden && !document.getElementById('own').hidden")
    for name in "work", "home", "OpenAI":
        c.press(c.button("Edit", c.card(name)))
    c.press(c.button("Always-on server"))
    c.p.server = {"name": "a-long-user-name@a-very-long-name-of-a-server-somewhere.example.net", "open": False, "text": "Another computer answers in its place, or its key is new."}
    c.until("!document.getElementById('server').hidden")
    for width in 320, 360, 390, 430, 768, 1280:
        c.page.size(width, 800, 1, width < 700)
        time.sleep(0.15)
        small = c.js("""[...document.querySelectorAll('button, input, select')].filter(e => e.offsetParent).map(e => [e.textContent.slice(0, 20) || e.id || e.tagName, e.getBoundingClientRect()])
            .filter(([, r]) => r.width < 44 || r.height < 44).map(([t, r]) => [t, r.width, r.height])""")
        letters = c.js("""[...document.querySelectorAll('body *')].filter(e => e.offsetParent && [...e.childNodes].some(n => n.nodeType === 3 && n.data.trim()))
            .map(e => [e.closest('#preview .label') ? 'preview' : e.textContent.slice(0, 30), parseFloat(getComputedStyle(e).fontSize)]).filter(([t, s]) => s < (t === 'preview' ? 13 : 14))""")
        wide = c.js("""[...document.querySelectorAll('body *')].filter(e => e.offsetParent && !e.closest('#preview') && (e.getBoundingClientRect().right > document.documentElement.clientWidth - 15.5 && !e.closest('#silent') && innerWidth < 552 || e.getBoundingClientRect().left < -.5)).map(e => e.outerHTML.slice(0, 60))""")
        check(f"{width} px: nothing too small, nothing beside the window", not small and not letters and not wide and c.js("document.documentElement.scrollWidth === document.documentElement.clientWidth"), (small, letters, wide, c.js("document.documentElement.scrollWidth")))
    print("        ", c.js("[getComputedStyle(document.querySelector('#preview .tank')).width, getComputedStyle(document.querySelector('#preview .tank')).height, document.querySelector('.arrow').offsetWidth, document.querySelector('.arrow').offsetHeight, document.querySelector('main:not([hidden])').offsetWidth]"))
    c.close()


@test
def screen_reader(b):
    c = Case(b)
    c.p.place(c.p.accounts[2], 4)
    c.until("!document.getElementById('gone').hidden")
    c.press(c.button("Edit", c.card("work")))
    c.press(c.button("Workstation over SSH"))
    c.p.server = {"name": "me@ws1.example.net", "open": True, "text": "connected"}
    c.until("!document.getElementById('server').hidden")
    tree = c.page.tree()
    nameless = [n for n in tree if n[0] in ("button", "textbox", "combobox", "tab", "tablist", "tabpanel", "group", "image") and not n[1]]
    check("every control has a name", not nameless, nameless)
    shown = {}
    for role, name, description, more in tree:
        if role in ("button", "textbox", "combobox", "tab", "tablist", "tabpanel", "group", "image", "heading", "alert", "status"):
            shown.setdefault(role, []).append(name + (" (off)" if more.get("disabled") else "") + (f" (expanded: {more['expanded']})" if "expanded" in more else ""))
    for role, all_ in shown.items():
        print(f"         {role}: {all_}")
    c.close()


@test
def contrast_themes(b):
    c = Case(b)
    c.page.call("Emulation.setEmulatedMedia", {"features": [{"name": "forced-colors", "value": "active"}]})
    colors = c.js("[...document.querySelectorAll('#preview .tank, #preview .line')].map(e => getComputedStyle(e).backgroundColor + getComputedStyle(e).backgroundImage)")
    check("the tanks keep their colors in the contrast themes of Windows", c.js("matchMedia('(forced-colors: active)').matches") and len(set(colors)) > 3, colors)
    c.close()


PARTS = 7
# So many seconds take the long ones, the others about 4. Each goes to the part that has the least to do so far
LONG = {"scroll_place_stays": 67, "silent": 42, "polling": 37, "programs": 24, "update": 22, "open_list": 21, "zones": 18, "clear": 13,
        "pin_and_a_slow_panel": 12, "name_while_the_panel_starts": 12, "double_keys": 12, "light_at_night": 11, "only_keys": 9, "two_updates_at_once": 7}


def tests_of(part):
    seconds, parts = [0] * PARTS, [[] for _ in range(PARTS)]
    for f in sorted(TESTS, key=lambda f: -LONG.get(f.__name__, 4)):
        least = seconds.index(min(seconds))
        parts[least].append(f)
        seconds[least] += LONG.get(f.__name__, 4)
    return parts[part]


def main():
    names = [a for a in sys.argv[1:] if a != "chrome" and not a.startswith("part=")]
    part = next((int(a[5:]) for a in sys.argv if a.startswith("part=")), None)
    if part is None and not names:
        running = [subprocess.Popen([sys.executable, "-X", "utf8", *sys.argv, f"part={i}"], stdout=subprocess.PIPE, text=True, encoding="utf-8") for i in range(PARTS)]
        said = [p.communicate()[0] for p in running]
        print("".join(said))
        bad = "".join(said).count("   WRONG ") + sum(p.returncode != 0 for p in running)
        print("All right" if not bad else f"{bad} FAILED")
        return bad != 0
    with Browser(CHROME if "chrome" in sys.argv else EDGE, limit=570) as b:
        for f in TESTS if part is None else tests_of(part):
            if names and not any(n in f.__name__ for n in names):
                continue
            start = time.time()
            print(f.__name__.replace("_", " "), flush=True)
            try:
                f(b)
            except Exception:
                results.append(False)
                traceback.print_exc(limit=4, file=sys.stdout)
            print(f"         ({time.time() - start:.0f} s)")
    print(f"{sum(results)} of {len(results)} are right")
    return not all(results)


if __name__ == "__main__":
    sys.exit(main())
