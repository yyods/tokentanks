"""Puts the firmware and the programs for the computers into one signed file for the panel's settings page (firmware/main/update.h).

    make_update.py release    update/TokenTanks-<time of the commit, in UTC>.tokentanks
    make_update.py debug      update/debug.tokentanks, from the debug build, for tools/test_update.py
    make_update.py key        makes your key, before the first build. tools/idf.ps1 does that by itself
    make_update.py example    a small signed file for firmware/test, made with a key that nobody keeps

tools/make_update.ps1 builds first and then calls this. The key is local/update/key.pem: never commit or send it, and keep a copy in a
safe place. Its public half goes into the firmware. If it is lost: make a new one, and flash the panel over USB. The cable needs no key.
This needs the package cryptography, which ESP-IDF's Python has.
"""
import hashlib
import json
import pathlib
import re
import struct
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa

ROOT = pathlib.Path(__file__).resolve().parent.parent
PRIVATE, PUBLIC = ROOT / "local/update/key.pem", ROOT / "firmware/main/update_key.der"
BLOCK, MOST_FIRMWARE, MOST_PROGRAMS = 4096, 3 << 20, 8 << 20


def public(key):
    return key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)


def make_key():
    """Or only its public half again, for a new copy of this project"""
    if PRIVATE.exists():
        key = serialization.load_pem_private_key(PRIVATE.read_bytes(), None)
    else:
        key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
        PRIVATE.parent.mkdir(parents=True, exist_ok=True)
        PRIVATE.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        print(f"Made your own key for updates, {PRIVATE}. Never commit or send it, and keep a copy in a safe place.\n"
              "The panel takes only updates that are signed with it. After a loss, a new one needs the USB cable once.")
    PUBLIC.write_bytes(public(key))


def filled(part):
    return part + b"\xff" * (-len(part) % BLOCK)


def update(key, version, firmware, programs):
    parts = filled(firmware) + filled(programs)
    head = struct.pack("<8s32sII32s48x", b"TokTank1", version.encode(), len(filled(firmware)), len(filled(programs)), hashlib.sha256(parts).digest())
    return head + key.sign(head, padding.PSS(padding.MGF1(hashes.SHA256()), 32), hashes.SHA256()) + parts


def version_of(image):
    """What the firmware calls itself: ESP-IDF's description begins at byte 32, and the version 16 bytes later"""
    return image[48:80].split(b"\0")[0].decode()


def problem_of(firmware, programs, key, debug):
    """Whatever would leave the panel with a version that it cannot start, or that takes no more updates"""
    if firmware[0] != 0xE9 or firmware[32:36] != bytes.fromhex("3254cdab") or int.from_bytes(firmware[12:14], "little") != 18:
        return "This is no program for the ESP32-P4."
    if firmware[23] != 1 or hashlib.sha256(firmware[:-32]).digest() != firmware[-32:]:
        return "The program is damaged. Build it again."
    if public(key) not in firmware:
        return "This program knows another key, so it would take no more updates from here. Run make_update.py key and build again."
    if not re.fullmatch(r"\d{4}-\d\d-\d\d\.\d{4}-[0-9a-f]{7,10}" + ("(-dirty)?" if debug else ""), version_of(firmware)):
        return f"The version is {version_of(firmware)}. Commit first and build again."
    for name, part, most in ("firmware", firmware, MOST_FIRMWARE), ("programs", programs, MOST_PROGRAMS):
        if len(part) > most:
            return f"The {name} are too large: {len(part)} bytes, and at most {most} fit."
    if len(json.loads(programs[:BLOCK].rstrip(b"\0"))["systems"]) != 4:
        return "Some programs for the computers are missing. Run tools/build_reporter.ps1."


def make_example():
    """Two versions of nothing: the firmware is three blocks, and the programs are two"""
    key, to = rsa.generate_private_key(public_exponent=65537, key_size=3072), ROOT / "firmware/test/stub"
    parts = [bytes(range(1, 252)) * 45, bytes(range(3, 253)) * 32]
    (to / "update_example.der").write_bytes(public(key))
    (to / "update_example.tokentanks").write_bytes(update(key, "2026-12-29.0001-aaaaaaa", *parts))


def main(what):
    if what == "key":
        return make_key()
    if what == "example":
        return make_example()
    if not PRIVATE.exists():
        sys.exit(f"No key: {PRIVATE}. Copy it from the computer that has it.")
    key, debug = serialization.load_pem_private_key(PRIVATE.read_bytes(), None), what == "debug"
    firmware = (ROOT / "firmware/build" / what / "tokentanks.bin").read_bytes()
    programs = (ROOT / "reporter/dist/programs.bin").read_bytes()
    problem = problem_of(firmware, programs, key, debug)
    if problem:
        sys.exit(problem)
    file = ROOT / "update" / ("debug.tokentanks" if debug else f"TokenTanks-{version_of(firmware)[:15]}.tokentanks")
    file.parent.mkdir(exist_ok=True)
    file.write_bytes(update(key, version_of(firmware), firmware, programs))
    print(f"Made {file} ({file.stat().st_size / 1e6:.1f} MB){'' if debug else '. The time in its name is UTC'}. Open the panel's settings page and choose this file there.")


if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.argv[1] not in ("release", "debug", "key", "example"):
        sys.exit(__doc__)
    main(sys.argv[1])
