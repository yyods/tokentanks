"""Writes the table of time zones into the settings page (firmware/main/page.html).

    make_zones.py

The panel's C library knows no names of zones. It needs a rule such as CET-1CEST,M3.5.0,M10.5.0/3, which is the last line of
each zone file. The result is in Git, so this is needed only when a country changes its clocks. The zone files are those of the
system: run it on Linux or a Mac, or on Windows with "wsl python3 tools/make_zones.py".
"""
import pathlib
import re

PAGE = pathlib.Path(__file__).resolve().parent.parent / "firmware" / "main" / "page.html"
ZONES = pathlib.Path("/usr/share/zoneinfo")
BEGIN, END = "// <zones>\n", "// </zones>\n"  # the marks in the page


def main():
    lines = (ZONES / "zone.tab").read_text(encoding="utf-8").splitlines()
    names = sorted([line.split("\t")[2] for line in lines if not line.startswith("#")] + ["Etc/UTC"])
    table = {}
    for name in names:
        rule = (ZONES / name).read_bytes().splitlines()[-1].decode("ascii", "replace")
        if not re.fullmatch(r"[-+<>,./:0-9A-Za-z]{4,64}", rule):  # as read_zone() in report.c wants it
            raise SystemExit(f"The panel would not take the rule of {name}: {rule}")
        # The panel's library cannot read an hour below 0. Greenland has -1, which is 23:00 on the day before: with 0, the panel
        # follows an hour later. With -1, it would show summer time from January on
        rule = re.sub(r"/-[0-9:]+", "/0", rule)
        table.setdefault(rule, []).append(name)
    text = "".join(f"'{rule}': '{' '.join(zones)}',\n" for rule, zones in table.items())
    page = PAGE.read_text(encoding="utf-8")
    before, after = page[:page.index(BEGIN) + len(BEGIN)], page[page.index(END):]
    PAGE.write_text(before + text + after, encoding="utf-8", newline="\n")
    print(f"{len(names)} zones with {len(table)} rules")


if __name__ == "__main__":
    main()
