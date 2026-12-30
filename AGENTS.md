# TokenTanks

Desk panel that shows how much is left on each AI account. `README.md` says how to build and use it. Requirements are in
`docs/development/PRD.md`, and the code refers to them by number, such as "PRD 6.2" or "U-13". Facts about the board are in
`docs/development/BOARD.md`.

## Rules

- Never write eFuses. They are permanent and can ruin the board. Keep secure boot, flash encryption and NVS encryption off. In
  Claude Code, a hook (`.claude/settings.json`) blocks shell commands with that word, and also with words that contain its letters,
  such as "refuse". Read such text with a tool that only reads files, and never work around the hook.
- Ask the owner before you update the software of the ESP32-C6 or erase the flash of a panel in use: it holds their Wi-Fi,
  accounts and readings.
- Never commit or print the Wi-Fi password, the device key, the PIN, the key for updates, raw status line data or a login. Private
  files go in `local/`, which Git ignores. `~/.tokentanks/claude` holds logins: never open, list or search it.
- No sign-in in this project. Users sign in with Claude Code and Codex themselves. Anthropic does not permit other programs to
  offer its sign-in (PRD 4.6).
- Run ESP-IDF in PowerShell. It does not support Git Bash.

## Commands

In ESP-IDF's own PowerShell, where `python` is ESP-IDF's Python. Say once where the board is: `$env:ESPPORT = 'COM5'`.

| Task | Command |
|---|---|
| Build the firmware | `tools\idf.ps1 build`, or `tools\idf.ps1 -Release build` |
| Flash it | `tools\idf.ps1 flash`, or `tools\idf.ps1 -Release flash` |
| Test the reporter, also on Linux in WSL, and build it for all systems | `tools\build_reporter.ps1` |
| Give the panel the programs for the computers (restarts it). Only after a flash: an update brings its own | `python tools\board.py programs` |
| Make an update for the settings page, after the commit | `tools\make_update.ps1` |
| Read the log (restarts the board) | `python tools\board.py log`, or `log --no-reset --seconds 60` |
| Ask the board | `python tools\board.py cmd status` |
| Save a screenshot | `python tools\board.py shot local\panel.png` |
| Back up the flash (about 6 minutes) | `python tools\backup_flash.py COM5 backup\flash.bin` |

Tests without a board. Those with a star need gcc in the `PATH` (tried: MinGW-w64 15.2):

| What | Command |
|---|---|
| The firmware's rules * | `tools\test_firmware.ps1` |
| The reporter | in `reporter`: `go test ./...` |
| The settings page, in Edge or Chrome | `python -X utf8 tools\page\test_page.py [chrome]` |
| The commands that the page gives, in real shells, also in Ubuntu in WSL * | `python -X utf8 tools\page\test_commands.py` |
| The panel's side of the way to the server, with real SSH servers in WSL (Ubuntu 24.04). After a first build of the firmware * | `python -X utf8 tools\test_line.py` |
| The guard against permanent bits | `tools\test_permanent_bits.ps1` |

Tests on the board. They need a debug build with its programs, and the panel's device key in `local\reporter\config.json`, as
`{"key": "..."}`. The settings page shows it in its commands. Made-up accounts take the place of the real ones meanwhile, except
in the test of updates, and nobody may touch the panel:

| What | Command |
|---|---|
| Reports over Wi-Fi, up to the tanks on the screen | `python tools\test_reports.py` |
| The Wi-Fi screen | `python tools\test_wifi_screen.py` |
| The free place, and taps on the home screen | `python tools\test_free_place.py` |
| The account details | `python tools\test_details.py` |
| The light at night | `python tools\test_light.py` |
| The settings page, the programs and wild taps | `python tools\test_settings.py` |
| The way to the server, with a real SSH server in WSL (Ubuntu 22.04 or 24.04) | `python tools\test_server.py` |
| Updates (about an hour, `--quick` half an hour) | `tools\make_update.ps1 -Debug`, flash that build, then `python tools\test_update.py` |

- An update from the settings page is a release build. Of `board.py`, only `log` and `programs` work with it. All else that asks
  the board, and the tests on it, need the debug build.
- Before a release, run `test_update.py --quick` on the same commit: an update's trial cannot see whether the new version takes
  the next update.
- While the panel says "Installing an update" or "Trying the new version", a restart ends the update. So read the log only with
  `--no-reset`.
- Whoever changes the rules (D-2 to D-5, D-8, 6.2) adds the case to `firmware/test/test_rules.c`, and for the readings (D-7) to
  `test_history.c`.

## Versions that work

ESP-IDF 5.5.5, board package 3.0.1, `esp_lvgl_adapter` 0.6.4, LVGL 9.5.0, `esp_hosted` 1.4.7, `esp_wifi_remote` 1.2.5, `littlefs`
1.23.4, `mdns` 1.16.1, `libssh` 0.12.2, minimum chip revision v3.1. BOARD.md has the reasons. Please don't raise them without a
test on the board.
