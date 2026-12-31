# TokenTanks

A desk panel that shows how much is left on each of your Claude and ChatGPT accounts, and whether it will last until it
resets. You make it yourself: this software goes onto a ready-made board with a 7-inch touchscreen.

I work on several computers, and all of them use up the same weekly limits. To see how much was left, I had to stop and
look it up. Now one look at my desk is enough.

![A 7-inch touchscreen on a small white stand. It shows four tanks side by side, each with a name, a large number and a reset time. Two are blue, one is amber, one is red.](docs/images/panel-on-desk.jpg)

*My panel on my desk. The real screen shows private data, so I put
[one of the panel's own screenshots](docs/images/home.png) into this photo. The accounts, the date and the time in it are made
up. The screens of the two laptops are painted over. Nothing has to be wired: the breadboard belongs to another project.*

Each account is a tank:

- **The level and the large number** say how much of the week's limit is left. If a Claude plan also has a 5-hour limit, and
  less of that is left, they show that one, and the tank says so.
- **The white line** says how much of the week itself is left, or of the 5 hours if the tank shows that limit. If the level
  is above the line, there is room to spare. If it is below, the account is being used too fast.
- **The color** sums it up. Red has 10% or less left. Amber is more than 10 points below the line, and will probably run
  out early. Blue is on pace or better, or only a little below the line.
- **Gray** means that the number cannot be trusted now: it is more than an hour old, or the panel has had no Wi-Fi for
  10 minutes. After about 20 minutes without news, the tank already shows the time of its last number. An empty outline marked
  "Reset" means that the week is over, and that no new number has come yet.

Tap a tank to see when it will run out at your pace, how the week has gone so far, and, for Claude, roughly which computer
used how much. The accounts and computers in this picture are made up, too:

![The details of one account: "Runs out Monday 11:30", a chart of the week with a dashed forecast, and bars for three computers.](docs/images/details.png)

Some Claude plans have a separate weekly limit for Fable. Only the details show it, so Fable can be used up while the tank
still shows room.

The panel shows up to four accounts: Claude with a subscription, and ChatGPT with Codex.

## What is special about it

There are many small displays for these limits. [Clawdmeter](https://github.com/HermannBjorgvin/Clawdmeter) is a
popular one. Two things are special here:

- **It can call your own Linux server over SSH,** and get the numbers there. So it works with all your other computers off,
  and no login of an account is on the panel. I found no other display that calls a server this way. It is made to do so
  away from home, too, in any 2.4 GHz Wi-Fi that lets SSH through, and that wants no user name and no sign-in on a web
  page. If you have no server, your computers send the numbers over Wi-Fi while they are awake.
- **Many of its automatic tests run on the real board:** the screens with simulated fingers, the way to the server with
  broken connections, and the updates with damaged files. Others test the rules, the settings page and the connection
  without a board.

## How it works

A small program, the *reporter*, runs on your computers, on your server, or on both. Every 10 minutes it asks the
Claude Code and the Codex that are installed there for the limits, and sends them to the panel.

![Diagram: in the home network, the computers with Claude Code, Codex and the reporter send numbers to the panel over Wi-Fi. The panel also calls a Linux server over SSH and gets the numbers from there. One of the two ways is enough.](docs/images/how-it-works.png)

**Your logins stay where they are.** You sign in to Claude Code and Codex yourself, as always. The reporter only asks
these programs for your numbers, and whose they are: Claude Code through its
[status line](https://code.claude.com/docs/en/statusline), `claude auth status` and its `/usage` command, and Codex
through its [app server](https://learn.chatgpt.com/docs/app-server). It never signs in or out, never reads the password
or the login token of an account, and uses none of your limit.

**What the panel gets:** the percentages, the reset times, the number of banked resets, the plan's name, the account's email
address (the label of the tank) with a short code made from its ID, and the computer's name. About your server, it also
gets the address, your user name there, its public key, and until when each Claude login lasts. None of this goes to me or
to any other service. Apart from your server, the panel asks the internet only for the time.

## What you need

- **The board:** [Waveshare ESP32-P4-WIFI6-Touch-LCD-7B](https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-7B), with a
  7-inch touchscreen, 32 MB of flash and 32 MB of PSRAM. Its chip has to be revision v3.1 or newer. Mine is v3.2. This
  firmware does not run on an older one, such as v1.3. [Espressif sells v3.2](https://documentation.espressif.com/pcn202600801.pdf)
  as ESP32-P4NRW32X, with an X at the end. On 30 December 2026,
  [Waveshare's shop](https://www.waveshare.com/esp32-p4-wifi6-touch-lcd-7b.htm) named that chip. If another shop does not
  name it, ask before you buy. If you have the board already, the backup below names its revision.
- **A small stand.** The one in the photo does not come with the board.
- **Wi-Fi with 2.4 GHz.** The board has no 5 GHz.
- **To build it, a Windows computer** with Git, [ESP-IDF 5.5.5](https://github.com/espressif/idf-installer/releases/tag/offline-5.5.5)
  (exactly this version), and [Go](https://go.dev/dl/) 1.27 or newer. The code should also build on Linux and macOS, but the
  scripts here are for Windows, and nobody has tried.
- **Where your accounts are signed in:** Claude Code 2.1.352 or newer, Codex CLI 0.154.0 or newer, or both. That can be a
  computer with Windows or Linux on an Intel or AMD chip, a Mac, or a server with Linux on an Intel or AMD chip. The server
  needs systemd, which most have. A Linux computer without it reports only Claude, and only after each reply. For Linux on
  ARM, such as a Raspberry Pi, there is no program.

## Build it and put it on the board

Connect the board through its connector "USB TO UART". The Device Manager shows its port, here COM5. If it shows none,
install the [driver for the CH343](https://www.wch-ic.com/downloads/CH343SER_EXE.html). Then open ESP-IDF's own PowerShell
with the icon that its installer has put on the desktop, but not as administrator. Run these commands one by one, and go on
only when the one before has worked. The backup also names the revision of the chip. If that is below v3.1, stop there.

```powershell
git clone https://github.com/yyods/tokentanks C:\tokentanks
cd C:\tokentanks
$env:ESPPORT = 'COM5'

python tools\backup_flash.py COM5 backup\factory.bin   # saves what is on the board now
tools\build_reporter.ps1                               # the programs for your computers
tools\idf.ps1 -Release build                           # the firmware
tools\idf.ps1 -Release erase-flash flash               # erases the board, then flashes it
python tools\board.py programs                         # gives the programs to the panel
```

- If you choose another folder, keep its path short, because Windows limits the length.
- The backup takes about 6 minutes, and the first build about a quarter of an hour. That build fetches the packages that it
  needs, and makes your own key for updates, `local\update\key.pem`. Keep a copy of that file, and never publish it.
- Keep the backup private, because it can hold Wi-Fi details.
  [BOARD.md](docs/development/BOARD.md#backup) says how it goes back onto the board.
- If PowerShell does not run scripts: `Set-ExecutionPolicy -Scope Process Bypass`.
- `tools\build_reporter.ps1` also tests the programs. If a test fails only because of something on your computer, add `-NoTests`.
  Please tell me about it in an issue.
- If the screen stays dark or something else does not work, `python tools\board.py log` restarts the panel and shows its log
  for 15 seconds.
- Clone it with Git, and don't download the ZIP: the firmware takes its version from the last commit.

**Later versions** need no cable, unless they change the bootloader, the partition table or the software of the Wi-Fi chip.
Get one with `git pull`, or change something yourself and commit it. Then run `tools\make_update.ps1`, with `-NoTests` if you
needed that above. It puts a file into the folder `update`. Choose that file on the panel's settings page, under "Update".
That takes about five minutes, and the panel shows how far it is. If the new version crashes, or if its screen, touch, Wi-Fi
or settings page does not work, the old one comes back by itself. The panel cannot notice every fault, so keep the cable.
Your computers keep the old reporter until you paste the command from the settings page there again.

## Set it up

1. **Wi-Fi:** The panel lists the networks nearby. Choose yours and type its password on the screen.
2. **Settings page:** Hold the home screen for three seconds. Scan the code with a phone, or open the address in any
   browser in the same network and enter the PIN that the panel shows. Under "Time zone", press the button with your own
   zone, or choose it in the list.
3. **Your computers:** Open the same page on the computer itself. Under "Set up a computer", choose the system, copy the
   command, and paste it into a terminal. The computer gets the reporter from the panel. The command puts it into the
   folder `~/.tokentanks`, adds it to the status line of Claude Code, and makes it start whenever you sign in. A status line
   of your own stays.
4. **A server, if you have one:** This is a Linux computer that is always on, and that you reach with `ssh` from a
   computer that is set up already. The panel calls it by itself, so it needs a name or an IPv4 address that works
   everywhere: not only in your home network, in a VPN such as Tailscale, or through another computer. Sign in to Claude
   Code and Codex there. Then choose "Always-on server" on the settings page, type there what you type after `ssh`, paste
   the command on your computer, and touch "Yes, use it" on the panel. The panel's key can start one command on the
   server, and nothing else: no terminal, no files, no ports.

An account appears on the panel by itself as soon as its first number arrives. On the settings page you can name,
reorder and remove accounts, and set the light at night:

<img src="docs/images/page-accounts.png" width="380" align="top" alt="The settings page at the size of a phone: a picture of the four tanks, and below it the accounts with buttons to move and edit them."> <img src="docs/images/page-computers.png" width="380" align="top" alt="Further down on the same page: a choice of systems, and the command that sets up a computer, with a button to copy it.">

On each computer, `~/.tokentanks/tokentanks-reporter check` shows the accounts that it finds, and `remove` in place of `check`
undoes the setup. Only the folder `~/.tokentanks` stays, with the reporter's settings and the logins of further accounts. If
you need none of them, delete it. On a Mac, the logins of further accounts are in the keychain instead, and `remove` says
how to find them.

### Other Linux computers

- **Always on, in your home network:** Set it up as in step 3. To let it report while nobody is signed in there, run
  `loginctl enable-linger` on it.
- **In another network, such as at work, where you connect with `ssh`:** Choose "Workstation over SSH", and paste that command
  on your own computer, which has to be set up already. The numbers then come through your SSH connection, as long as it is
  open.
- If your router gives the panel another address one day, computers with Linux do not find it again by themselves. Then paste
  the command from the settings page there again. A fixed address for the panel in your router avoids that.

### More than one Claude account

Claude Code knows one account for each configuration folder.
[Its documentation](https://code.claude.com/docs/en/authentication) recommends a folder for each account, such as one
for work and a personal one. The reporter asks for the usual account, and for that of each folder in
`~/.tokentanks/claude`. To add one called "work", give this command on a computer or server that is set up, and sign in with
that account:

```sh
CLAUDE_CONFIG_DIR=~/.tokentanks/claude/work claude auth login
```

On Windows, in PowerShell:

```powershell
$env:CLAUDE_CONFIG_DIR = "$HOME\.tokentanks\claude\work"; try { claude auth login } finally { Remove-Item Env:CLAUDE_CONFIG_DIR }
```

- Its tank appears within about 10 minutes. If the account has not been used this week, it appears after the first use.
- If the browser opens with your other account, open the address in a private window.
- Use these folders for nothing else, and each for one account only. A link to a folder elsewhere does not count.
- A Claude login ends after about four weeks. For those on your server, the panel says so three days before, and says by
  which day to sign in again. Do that there: with the command above for an account that has a folder, and with
  `claude auth login` for the usual one. `check` names the day of each login, on every computer.
- All this is for Claude only. For ChatGPT, a computer reports only the account that its Codex is signed in to.

## What nobody has tried yet

My panel went into daily use on 30 December 2026. It runs my private version, which has a few parts that only I use. The
public one has passed its automatic tests on the same board, the one for updates in its short form (`--quick`). But only one
panel exists, and so far, nobody has tried:

- to build a second one from this text. The very first start of an empty board was only simulated;
- to let it run for two weeks without a restart, which is the goal;
- whether somebody can name the account with the most left within 2 seconds, from 1.5 m away. That is the goal, too;
- to bring the factory firmware back from the backup;
- another chip revision than v3.2;
- a board whose Wi-Fi chip has newer software than mine. Waveshare's newer examples ask for that. Nothing here changes that
  software, and if it does not fit, the panel has no Wi-Fi;
- the panel in another network than the one at home, such as a phone's hotspot, or in one with WPA3 only. The connection to
  a server behind another internet connection does work;
- the reporter on a Mac. It is built for macOS, and its commands were tested in a stand-in;
- other Claude plans than Ultra, and other ChatGPT plans than Pro. The 5-hour limit of other Claude plans was only tested
  with made-up numbers. That of other ChatGPT plans is not shown at all: their tank has only the week;
- to sign in to another account by hand as above. The folders themselves are tested;
- the settings page in Safari. It was tested in Edge and Chrome, also at the size of a phone;
- to pull the plug during an update. The tests reset the board at such moments instead.

If you try one of these, please tell me in an issue how it went.

## Security

- The panel stores no login of an account. If it is lost, your accounts are safe. But whoever has it can read its flash,
  with the accounts' email addresses, the Wi-Fi password and its key for your server. `remove` on the server takes that key
  away.
- The settings page asks for the PIN from the panel's screen. In your own network, the reports and this page are not
  encrypted. So set up computers, and open the settings page, only in a network that you trust. The way to the server is
  encrypted.
- The panel takes only updates that are signed with your own key.
- Nothing here writes to the chip's permanent bits (eFuses): the build stops if a setting or a linked function could.
  Secure boot and flash encryption stay off, so you can always put other firmware on the board over USB.

[Section 8 of the design](docs/development/PRD.md#8-security) has the details.

## What Anthropic and OpenAI allow

You sign in to the unmodified Claude Code and Codex, on their makers' own pages. The reporter runs them on your own
computers and asks for your own numbers, through interfaces that both companies document. As I read their rules, that is
fine for your own use, but I am not a lawyer, and a company that sees it differently can suspend your account. These rules
can change, so please check them yourself:

- **Anthropic:** Its [terms](https://www.anthropic.com/legal/consumer-terms) allow access by a script only where Anthropic
  explicitly permits it. Its documentation describes [`claude -p`](https://code.claude.com/docs/en/headless) for scripts,
  [also with the login of a Claude plan](https://support.claude.com/en/articles/15036540-use-the-claude-agent-sdk-with-your-claude-plan),
  and [what `/usage` answers there](https://code.claude.com/docs/en/agent-sdk/typescript#sdkusagereport), in a form that may
  still change. It also says that a later version of `claude -p` will not use that login by default. Then the reporter needs
  a new version. Its [rules for Claude Code](https://code.claude.com/docs/en/legal-and-compliance) do not permit other
  developers to offer its sign-in, to collect or store its logins, or to send requests with a plan's login for their users.
  So there is no sign-in here, and the reporter never reads a login: it only asks your own Claude Code.
- **OpenAI:** Its [terms](https://openai.com/policies/terms-of-use/) do not allow you to extract data with a program. But its
  [page on the app server](https://learn.chatgpt.com/docs/app-server) describes how a program asks Codex for the limits, and
  lets local and open-source programs go on using the sign-in of Codex. It recommends a newer way, "Sign in with ChatGPT",
  which [cannot read the limits yet](https://github.com/openai/sign-in-with-chatgpt-devkit/issues/3#issuecomment-5936080960).
  It has never permitted the sign-in of Codex for commercial or hosted services.

The panel shows limits. It does not help to get around them.

## Working on it

| Folder | What is in it |
|---|---|
| `firmware/` | The panel: C with ESP-IDF and LVGL. `main/page.html` is the settings page, and `test/` has the tests that need no board |
| `reporter/` | The program for the computers: Go, without other packages |
| `tools/` | Build, flash, updates, and the tests on the board |
| `docs/development/PRD.md` | What the panel does and why: rules, screens, messages, security |
| `docs/development/BOARD.md` | What I learned about this board: versions that work, known faults, measurements |

[AGENTS.md](AGENTS.md) has all commands, for people and for coding agents. If you only have this board and another idea
for it, BOARD.md may save you some days.

## How it was made

I wrote down what I wanted and made the decisions. [Claude Code](https://code.claude.com) wrote the code and tested it on the
real board. It also wrote the tests and most of these texts. This repository is made from my private one, without my
settings, notes and history, and without parts that only I use.

## License

[MIT](LICENSE), except for the photo. The fonts and the packages that the build needs have their own licenses: see [NOTICE.md](NOTICE.md).

This is an independent project. It is not affiliated with or endorsed by Anthropic, OpenAI, Waveshare or Espressif, and
their names belong to them.
