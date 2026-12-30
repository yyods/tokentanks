"""Tries the commands that the settings page shows, in real shells: in Windows PowerShell, and in bash and dash in WSL, which
also stand in for a Mac. The panel and the program that it hands out are made up, and so are the home folders.

    test_commands.py
"""
import json
import pathlib
import shutil
import socket
import subprocess
import sys
import threading
import time

from panel import Server, sample

HERE = pathlib.Path(__file__).resolve()
WORK = HERE.parents[2] / "firmware" / "build" / "page"
HOMES = WORK / "homes"
SYSTEMS = ("Windows", "Mac", "Linux")
FAILED = "The download did not work"
KEY = sample().key
PROGRAM = f"""#!/bin/sh
echo "called with: $*"
[ "$2" = - ] && {{ read -r line; echo "through the pipe: $line"; }}
for f in /proc/[0-9]*/cmdline; do case "$( (tr '\\0' ' ' <$f) 2>/dev/null)" in *{KEY}*) echo "the key can be seen";; esac; done
exit ${{RESULT:-0}}
"""
bad = 0


def check(what, good, more=""):
    global bad
    bad += not good
    print(("ok      " if good else "FAILED  ") + what + ("" if good else f"\n        {more}"), flush=True)


def texts():
    """The commands exactly as the page shows them, for a computer that is called Kitchen PC 2"""
    from browser import Browser
    out = {}
    with Browser() as b:
        for system in SYSTEMS:
            p = sample(address="127.0.0.1" if system == "Windows" else "192.168.1.20")
            p.programs = {name: (WORK / "words.exe").read_bytes() if name.startswith("windows") else PROGRAM.encode() for name in p.programs}
            server, page = Server("127.0.0.1", 0, p), b.page(width=1280, height=900, mobile=False)
            page.open(f"http://127.0.0.1:{server.port}/#123456")
            assert page.until("!document.getElementById('settings').hidden")
            page.press(f"document.querySelectorAll('#tabs button')[{SYSTEMS.index(system)}]")
            page.press("document.getElementById('called')")
            page.type("Kitchen PC 2")
            out[system] = page.js("document.getElementById('command').textContent")
            page.close()
            server.stop()
    return out


def silent(address):
    """A panel that goes silent in the middle of the program"""
    s, kept = socket.create_server((address, 82)), []

    def serve():
        while True:
            kept.append(s.accept()[0])
            kept[-1].recv(4096)
            kept[-1].sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n" + b"x" * 500)
    threading.Thread(target=serve, daemon=True).start()


def to_silent(text):
    """The command, but it goes to that panel and gives up after 2 seconds"""
    assert ":81/" in text and "y30" in text
    return text.replace(":81/", ":82/").replace("y30", "y2").replace("T9", "T2")


def windows(text):
    p = sample(address="127.0.0.1")
    good = p.programs = {"windows-amd64": (WORK / "words.exe").read_bytes()}
    server = Server("127.0.0.1", 81, p, programs=True)
    silent("127.0.0.1")
    shell = [r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe", "-NoProfile", "-NoLogo"]

    def run(home, before="", text=text, file=False):
        (HOMES / home).mkdir(exist_ok=True)
        assert text.count("$HOME") == 1  # it cannot be set from outside
        text = before + text.replace("$HOME", str(HOMES / home)) + "\n(Get-Location).Path\n"
        if file:  # the only way for letters that the console does not have
            (HOMES / "it.ps1").write_text(text, encoding="utf-8-sig")
        r = subprocess.run([*shell, *(["-ExecutionPolicy", "Bypass", "-File", str(HOMES / "it.ps1")] if file else ["-ExecutionPolicy", "Restricted", "-Command", "-"])],
                           input=None if file else text, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="cp437", timeout=60,
                           cwd=HERE.parent, creationflags=subprocess.CREATE_NO_WINDOW)
        return r.stdout
    words = ["[setup]", "[http://127.0.0.1]", f"[{KEY}]", "[Kitchen]", "[PC]", "[2]"]
    for before in "", "Set-StrictMode -Version Latest\n":
        said = run("a home with spaces", before)
        check(f"Windows: works{', also in strict mode' if before else ''}, and ends in the folder where it began", said.split("\n")[:7] == [*words, str(HERE.parent)], said)
    said = run("\u0e2a\u0e21\u0e0a\u0e32\u0e22 o'x", file=True)
    check("Windows: works in a home with Thai letters and a quote", said.split("\n")[:6] == words, said)
    said = run("silent", text=to_silent(text))
    check("Windows: when the panel goes silent, it ends by itself and says why", FAILED in said and "[setup]" not in said, said)
    p.programs = {"windows-amd64": good["windows-amd64"] + b"changed"}
    said = run("wrong")
    check("Windows: a program with another checksum does not run", FAILED in said and "[setup]" not in said, said)
    p.programs = {}
    said = run("none")
    check("Windows: when the panel has none, it says so", FAILED in said and "[setup]" not in said, said)
    said = subprocess.run([*shell, "-Command", "-"], input=text.replace("$HOME", "Q:\\home") + "\n", stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                          encoding="cp437", timeout=60, cwd=HOMES, creationflags=subprocess.CREATE_NO_WINDOW).stdout
    check("Windows: where it can make no folder, it does nothing", "[setup]" not in said and not (HOMES / "new.exe").exists() and "Q" in said, said)
    server.stop()


def unix(system, text):
    p = sample(address="192.168.1.20")
    good = p.programs = {name: PROGRAM.encode() for name in p.programs}
    server = Server("192.168.1.20", 81, p, programs=True)
    if system == "Linux":
        silent("192.168.1.20")
    tools = HOMES / f"tools for {system}"
    tools.mkdir()
    for tool in "sh bash dash cat chmod mkdir rm tr curl wget sha256sum shasum perl env".split():
        (tools / tool).symlink_to(shutil.which(tool))
    if system == "Mac":  # a new one, whose Terminal runs under Rosetta
        (tools / "sysctl").write_text("#!/bin/sh\necho 1\n")
        (tools / "sysctl").chmod(0o755)

    def run(home, shell="bash", text=text, **more):
        (HOMES / home).mkdir(exist_ok=True)
        start = time.time()
        r = subprocess.run([shell], input=text + "\n", env={"HOME": str(HOMES / home), "PATH": str(tools), **more}, cwd="/", stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=60)
        return r.returncode, r.stdout, time.time() - start
    words = f"http://192.168.1.20 {KEY} Kitchen PC 2"
    wanted = f"called with: setup -\nthrough the pipe: {words}\n" if system == "Linux" else f"called with: setup {words}\nthe key can be seen\n"
    for shell in "bash", "dash":
        r = run(f"a home for {system}", shell)
        check(f"{system}: works in {shell}", r[:2] == (0, wanted), r)
    r = run(f"{system}1", RESULT="3")
    check(f"{system}: the program's own trouble is not taken for the network's", r[:2] == (3, wanted), r)
    p.programs = {name: data + b"# changed\n" for name, data in good.items()}
    r = run(f"{system}2")
    check(f"{system}: a program with another checksum does not run", FAILED in r[1] and "called" not in r[1], r)
    p.programs = good
    r = run(f"{system}3", text=text.replace("192.168.1.20", "192.168.7.20"))
    check(f"{system}: in another network, it ends by itself and says why ({r[2]:.0f} s)", FAILED in r[1] and r[2] < 25, r)
    r = run(f"{system}4", text=to_silent(text))
    check(f"{system}: when the panel goes silent, it ends by itself and says why", FAILED in r[1] and "called" not in r[1], r)
    if system == "Linux":
        (tools / "curl").unlink()
        r = run("Linux5")
        check("Linux: works without curl", r[0] == 0 and r[1].endswith(wanted), r)
    server.stop()


def inside():
    """In WSL, in a network and a home folder of its own, which vanish with it"""
    for line in ("link set lo up", "addr add 192.168.1.20/32 dev lo", "link add dummy0 type dummy", "addr add 192.168.7.1/24 dev dummy0", "link set dummy0 up"):
        subprocess.run(["ip", *line.split()], check=True)  # dummy0 takes everything and never answers
    subprocess.run(["mount", "-t", "tmpfs", "tmpfs", str(HOMES)], check=True)
    commands = json.loads((WORK / "commands.json").read_text(encoding="utf-8"))
    unix("Linux", commands["Linux"])
    unix("Mac", commands["Mac"])


def main():
    if "inside" in sys.argv:
        inside()
        return bad != 0
    shutil.rmtree(HOMES, ignore_errors=True)
    HOMES.mkdir(parents=True)
    (WORK / "words.c").write_text('#include <stdio.h>\nint main(int n, char **word) { for (int i = 1; i < n; ++i) printf("[%s]\\n", word[i]); }\n')
    subprocess.run(["gcc", "-o", str(WORK / "words.exe"), str(WORK / "words.c")], check=True)
    commands = texts()
    (WORK / "commands.json").write_text(json.dumps(commands), encoding="utf-8")
    there = "/mnt/" + HERE.drive[0].lower() + HERE.as_posix()[2:]
    linux = subprocess.Popen(["wsl.exe", "-e", "unshare", "-rnm", "python3", there, "inside"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                             encoding="utf-8")
    windows(commands["Windows"])
    said = linux.communicate(timeout=150)[0]
    print(said, end="")
    good = not bad and not linux.returncode and "ok      Mac: in another network" in said
    print("All right" if good else "FAILED")
    return not good


if __name__ == "__main__":
    sys.exit(main())
