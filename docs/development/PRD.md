# TokenTanks: requirements and design

> **Look and see.**
> An always-on desk panel that shows how much is left on every AI account, and whether it will last until it resets.

| | |
|---|---|
| Status | Built, and in daily use since December 2026. This text was corrected while the panel was built, so it describes what is there |
| Hardware | Waveshare ESP32-P4-WIFI6-Touch-LCD-7B |
| Accounts | Up to four: Claude with a subscription, and ChatGPT with Codex |
| Computers | Windows, macOS and Linux. One Linux computer that is always on can feed the panel alone: the **server** |

**Why "TokenTanks":** each account is a tank. It empties as you work, and is full again on a schedule.

The code refers to this text by its numbers, such as "PRD 6.2" or "U-13".

---

## 1. Problem

Work is often spread over several computers, and over more than one AI account, such as one for work and a personal one. Usage on any computer counts against the same account limits, so what is left on an account is never obvious from the screen in front of you. Checking means picking up the phone or switching to another virtual screen, which makes it easy to run out in the middle of work.

The panel answers two questions at a glance: **how much is left on each account, and will it last until it resets?**

## 2. Goals

1. **Look and see.** One look is enough. No phone, no touch, no switching screens.
2. Stay right whichever computer is in use.
3. Warn early when an account is being used too fast.
4. Need nothing but power and Wi-Fi, in nearly any network (4.5). The numbers come from the owner's server, which is always on. In the same network as the panel, any other computer is enough, too.
5. Keep account logins off the panel.
6. Never show old data as if it were current.

### Look-and-see rules

These settle any design argument.

- The panel always shows the same view. No menus, page rotation or screensaver.
- From 1.5 m away, the user can say which account has the most left within 2 seconds.
- Touch adds detail. It is never needed for the two main questions.
- Anything that does not help answer those questions stays off the home screen. The one exception is a small bar at the top, like the one on a phone (U-11). Other technical status appears only when something is wrong.

### Non-goals for v1

- Token counts per project, session or prompt
- Switching accounts, signing in or controlling any AI tool from the panel. It only shows numbers
- Viewing the panel from another network. The panel itself can be elsewhere (4.5)
- Cloud sync or a phone app
- Other AI providers (the design should allow adding them later)

## 3. User and computers

One person who owns all the accounts and is comfortable flashing a development board.

| Computer | How it reaches the panel |
|---|---|
| Any Windows, Mac or Linux computer | Directly, when on the same network as the panel |
| The server, a Linux computer that is always on | The panel calls it over SSH, from nearly any network (4.5) |
| A Linux workstation in another network, to which the user connects over SSH | Back through that SSH connection (4.4) |

| As the user, I want to | So that |
|---|---|
| look up and see how much is left on each account | I know it before a long task begins, not in the middle of it |
| see that I am using an account too fast | I can slow down before it runs out for days |
| trust the panel after moving to another computer | I don't have to check each one |
| take the panel along to another place | it shows the right numbers there, without any of my computers |
| set up a new computer with one command | not every computer is a project of its own |
| see a new account by itself once I have signed in to it | I type nothing about it on the panel |
| name, reorder and remove accounts from my phone | nothing about my accounts is hard-coded |

## 4. How the data gets to the panel

### 4.1 What is measured

| Account | Limit shown | Where the number comes from |
|---|---|---|
| Claude Ultra | Weekly limit across all models. A verified Ultra account has no 5-hour limit [1]. | Claude Code's status line [2] and its `/usage` command |
| ChatGPT Pro 200 | Weekly allowance shared by ChatGPT and Codex. There is no 5-hour limit [3]. | Codex's app server [4] |

Both work the same way: one weekly limit and one reset time. Running out can mean waiting days rather than hours, so the panel warns early (6.2).

**OpenAI's week starts at its first use, not at the reset.** Until then, Codex reports 0% used and a reset time that is always 7 days from now, so it moves with the clock. The panel shows this as a week that has not started (6.2).

**Claude's week ends at a fixed time.** Anthropic assigns each account its own day and time of the week [14]. The reporter also uses this to tell the Claude accounts apart (7.4).

Where Claude Code also reports a 5-hour limit, as on other plans, the panel handles it (6.2). That was only tried with made-up numbers. An Ultra account that is not verified yet has such a temporary limit, too: **Settings > Usage** shows a "Current session" bar on it [1].

### 4.2 The reporter

A small program, the **reporter**, runs on each computer and sends the numbers to the panel. The limits belong to the account, not the computer, so a report from any one computer is enough.

- **Claude, after each reply:** Claude Code runs the reporter as its status line. It hands over how much of the weekly limit is used and when it resets [2]. This works in every terminal, also in the one inside VS Code.
- **Claude, every 10 minutes:** the reporter asks Claude Code's own `/usage` command, which gives the account's current numbers wherever Claude was used. It does this for every account that is signed in on the computer: the usual one, and those with a folder of their own (7.6). So one awake computer can keep all tanks up to date.
- **OpenAI:** every 10 minutes, the reporter asks the Codex CLI on the same computer for the account's current limits, using a documented request [4]. One awake computer with Codex signed in is enough.

```
 Your computers ───── same network ──────────────▶ ┌───────────┐
        ▲                                          │   panel   │
        │ SSH connection you already have open     └───────────┘
        │                                                │
 Linux workstation                                       │ SSH connection that the panel opens,
                                                         ▼ from nearly any network
                                             Linux server, always on
```

No login, password or key for any account leaves a computer or is stored on the panel. Neither method costs tokens.

### 4.3 What this approach cannot do

- **Claude use outside a terminal shows up later.** VS Code's Claude panel, the desktop app, claude.ai and the phone do not run status lines [5]. Such use appears with the next `/usage` reading, within about 10 minutes, while a computer signed in to that account is awake.
- **`/usage` is marked experimental.** If its output changes, the status line still delivers the numbers from terminals.
- **Fable's own weekly limit comes only from `/usage`**, because it is not in the status line [6]. Ultra has a separate weekly limit for Fable [1], so Fable can stop while the tank still shows room.

### 4.4 Linux workstations over SSH

This is for a workstation that is not the server (4.5). On another network, it cannot reach the panel by itself, but the SSH connection you already open can carry the reports back. They arrive at the reporter on the computer in front of you, and that one passes them on to the panel. One command on that computer sets up a workstation (7.8). It adds this to `~/.ssh/config` there:

```
Host workstation-1
    RemoteForward 127.0.0.1:18787 127.0.0.1:18788
```

The first port is on the workstation: its reporter sends to `http://127.0.0.1:18787`. The second one is on the computer in front of you, where the reporter listens.

- **Why not straight to the panel:** SSH would write a line into your terminal whenever the panel is off, and everybody with an account on the workstation could open the panel's settings page. The reporter in between always answers, and passes on nothing but the riddles and reports of 7.3 and the hellos of 7.6.
- **Why two numbers:** VS Code can open a port of the workstation on your own computer under the same number. With one number for both ends, that would make a circle. Both begin with a 1, because 8787 is the port of RStudio Server and other programs.
- When no reporter runs on your computer, SSH does write such a line at each try. So the workstation then tries once after each reply, and otherwise only every 10 minutes.
- Reports get through only while an SSH connection is open from a computer on the panel's network. In practice, days can pass without one. So a workstation of this kind does not keep a tank right by itself. The server does.
- Only the first of several connections to a workstation carries reports. SSH prints a warning for the others and carries on. After a connection has died, for example with a laptop that fell asleep, the workstation can hold the port for a long time. Then close all connections and connect again.
- The workstation's SSH server must allow port forwarding, which is OpenSSH's default. If it does not, the setup says so. `ExitOnForwardFailure` must be off, which is the default too.

### 4.5 The server

One Linux computer that is always on, and that SSH reaches from the internet, keeps all tanks right by itself: day and night, and wherever the panel is. Without one, the panel depends on the other computers being awake.

- **The panel calls the server.** The other way round, nobody could reach a panel behind a hotel's or a phone's network. The panel opens an SSH connection with a key of its own and keeps it open. On the server, this key can start one command and nothing else: no terminal, no files, no ports.
- Through this connection, the reporter there sends the same reports as every other computer (7.3).
- The accounts are signed in on the server itself, with Claude Code and Codex (7.6).
- The server's router needs no new open port, because SSH is open already. There is no certificate, no web server and no domain to look after.
- Other computers can report as well. In the panel's network they do so directly, so the panel still gets numbers when the server is off.

**Where it does not work:** in a network that wants a sign-in on a web page first, as in many hotels and airports, because the panel has no browser. And in one that does not let SSH through. A phone's hotspot helps in both cases. An iPhone may need "Maximize Compatibility" for that (Settings > Personal Hotspot), because its hotspot can otherwise be a 5 GHz one [22]. The panel remembers one network, so in a new place somebody chooses the Wi-Fi on its screen. It cannot join networks that have only 5 GHz, or that ask for a user name (WPA2-Enterprise).

### 4.6 Alternative for Claude: the panel asks Anthropic directly

This would keep Claude numbers fresh wherever Claude is used, without a computer. It is **not done**, for four reasons:

| Issue | Detail |
|---|---|
| Terms | Anthropic does not permit other developers to offer the Claude sign-in in their own programs, nor to collect or store such logins [9], and it can suspend an account when it believes that its terms were broken [16]. So the user signs in to the unmodified Claude Code, on Anthropic's own page, and the reporter only asks that program for its numbers |
| Undocumented | The usage endpoint is not a public API. It can change at any time and is heavily rate-limited |
| Token conflicts | Refresh tokens are reported to be single-use [10]. If the panel and Claude Code share one login, each refresh can sign the other out |
| Long-lived token does not help | The one-year token from `claude setup-token` cannot read the usage endpoint. It is rejected with a 403 error [11] |

In December 2026, neither company had an official way for a device to read these limits: "Sign in with Claude" has no permission for it [17], and OpenAI says that its sign-in does not support it at the moment [18]. The documented readers are Claude Code and Codex, so they have to run somewhere. Revisit this if Anthropic releases a usage API.

## 5. Functional requirements

**P0** = required for v1. **P1** = should have. **P2** = later.

### Data

| ID | Pri | Requirement |
|---|---|---|
| D-1 | P0 | The panel accepts reports at `POST /api/v1/usage`, authenticated with a device key, and through its connection to the server (7.10). Both follow the same rules. |
| D-2 | P0 | Claude reports from all computers are merged per account. Within the same week, the panel keeps the **highest** percentage used. A later week replaces the old one. Reports for an earlier or finished week are ignored. This stops an idle session on one computer from overwriting newer numbers from another. One exception: a live number (7.3) that is at least 3 points lower replaces the higher one, because the limit was then reset early. |
| D-3 | P0 | For OpenAI, the newest report wins, because each one is read live from the account. |
| D-4 | P0 | Reset times within 5 minutes of each other count as the same week. A week that has not started (6.2) has no reset time yet, so its moving time never counts as a new week. |
| D-5 | P0 | No account is built into the firmware. The first report from a new account adds a tank for it, up to four, labelled with its email address (6.1). |
| D-6 | P0 | The last known values survive a reboot and keep their original times. |
| D-7 | P0 | The panel keeps the readings of each account for at least 30 days, each with the computer that reported it: at most one every 10 minutes, and one more for each whole point used in between, because two computers can report within that time. The detail screen shows those of the present week. |
| D-8 | P0 | Each Claude account resets at its own time of the week (4.1). The panel remembers that time and ignores a Claude report with another one, because its numbers then belong to another account (7.4). It believes a new time in three cases: the account's week is over, two accounts that the panel knows have the same time (one of them was learned under a wrong name), or the user has cleared the week (6.4). A time that belongs to another account is not believed, also if that one was removed and the panel still remembers it (6.4), unless the last known week of that account ended more than 7 days ago. After "Clear this week", as for a new account, the next report counts whatever its time. |

### Reporter

| ID | Pri | Requirement |
|---|---|---|
| R-1 | P0 | One self-contained program for Windows, macOS and Linux, with nothing else to install. |
| R-2 | P0 | Each computer is set up by pasting one command. The settings page shows it ready-made for each system, and the panel itself hands out the program (7.8). A test option sends a sample report and says whether the panel received it. |
| R-3 | P0 | Sends only the provider, the plan name, a short account code, the account's email address (it labels the tank, 6.1), the percentage, the reset time and a nickname for the computer. For Claude, also Fable's own limit and, if there is one, the 5-hour limit. For OpenAI, also the number of banked resets. From the server, also until when each Claude login there lasts (U-13). When the server is set up, also its addresses, its public key and the user's name there (7.10). No prompts, file paths, session IDs or logins. What the reporter prints shows the email address only in a short form, such as `wo…@example.com`. |
| R-4 | P0 | Works out which Claude account is signed in through Claude Code's `claude auth status` command [8], for every report. Switching accounts with `/login` then updates the right tank. |
| R-5 | P0 | Never slows Claude Code. Sending happens in the background, waits at most 5 seconds for each answer (on a server 15, because the panel can be on the other side of the world), and fails silently if the panel is unreachable. |
| R-6 | P0 | Sends nothing when usage data is missing, which is normal for the first seconds of a session. |
| R-7 | P0 | Prints a normal status line, so the terminal shows the current account's limit too. |
| R-8 | P0 | Where the Codex CLI is installed and signed in with ChatGPT, reads the weekly allowance every 10 minutes. |
| R-9 | P1 | Shares the status line with one that is there already, instead of replacing it. On Windows, this needs Git for Windows. |
| R-10 | P0 | Every 10 minutes, asks Claude Code's own `/usage` command for the current limits of each account that is signed in (7.4). It uses no tokens. Should a later version of Claude Code use some for it, the reporter asks that one only every 6 hours. The tank of an idle account would then be gray most of the time (U-7). |
| R-11 | P0 | Keeps running in the background, starts again by itself, and needs no administrator rights for that. It reads the limits every 10 minutes, as long as the panel answers, and at once when the panel is back. It never signs in or out, and never changes a login (7.6). |
| R-12 | P0 | On a server (4.5), the reporter waits for the call of the panel, and also runs while nobody is signed in there. It opens no port. One command on a computer that is set up already prepares all of it (7.8). |

### Display

| ID | Pri | Requirement |
|---|---|---|
| U-1 | P0 | The home screen shows up to four accounts as tanks side by side on one scale, each with its name and reset time. No scrolling or touch. |
| U-2 | P0 | The level and the large number show what is **left** of the weekly limit, like a phone battery. |
| U-3 | P0 | A white line across each tank shows how much of the week is left. A level above the line means there is room to spare. Below it means the account is being used too fast. |
| U-4 | P0 | Blue means on pace or better. Amber means the level is more than 10 points below the line, so the account is likely to run out early. Red means 10% or less is left. The level, line and number say the same thing, so nothing depends on color alone. |
| U-5 | P0 | The large number is at least 10 mm tall. Other home-screen text is about 3 mm or larger. |
| U-6 | P0 | An idle account keeps its level and color. After 20 minutes without a report, small text shows when the last one arrived. It waits for one more minute, so that a single missed round of the reporter (R-10) does not show. |
| U-7 | P0 | A tank turns gray when its number cannot be trusted: after an hour without a report, after 10 minutes without a network, and while the panel does not know the time, as in the first seconds after a power cut. |
| U-8 | P0 | The screen stays on during set hours. At night it dims but keeps showing the tanks. A touch brings the full light back for a minute (6.5). |
| U-9 | P0 | Tapping a tank opens that account's details (6.3), with all accounts still visible beside them. Tapping another account switches to it. The × button, or 60 seconds without a touch, returns to the home screen. |
| U-10 | P2 | A chime plays when an account turns red or resets (needs a speaker on the board's header). |
| U-11 | P0 | A bar at the top of the home screen shows the time, the date, how old the newest report is, and the strength of the Wi-Fi signal. If all tanks are gray, or if the panel does not reach its server, it says why (6.1). It must not make the tanks harder to read. |
| U-12 | P0 | Tapping a free place opens the settings, which lead to the page that says how to add an account (6.4). The panel has no sign-in of its own: the user signs in with Claude Code or Codex on a computer that is set up, and the tank appears by itself. |
| U-13 | P0 | A Claude login ends after about four weeks. Three days before one on the server can end, the tank of its account says by which day to sign in again (6.2), and the account details say where (6.3). As soon as the user has signed in again there with Claude Code, the tank looks as before. |

### Setup and maintenance

| ID | Pri | Requirement |
|---|---|---|
| M-1 | P0 | On first start, the panel lists the Wi-Fi networks nearby. The user picks one and types its password on the screen. For a network without a password, the panel asks first. A network is saved only after it has worked; until then, the previous one stays. The panel never opens a network of its own. |
| M-2 | P0 | The settings page covers the time zone (at first UTC, and one press takes that of the browser) and screen hours. The hours can also be set on the panel (6.5). Wi-Fi is set on the panel itself (M-1). The accounts are on this page, too (M-7). It also shows the server, and can take it away. |
| M-3 | P0 | The settings page is at `http://tokentanks.local`, protected by a PIN shown on the screen. The IP address is also shown as a fallback. |
| M-4 | P0 | The device key can be replaced from the settings page. The Wi-Fi password is hidden while it is typed, unless the user presses "Show". After that it is never shown again. |
| M-5 | P1 | Updates are uploaded through the settings page, in one file with the firmware and the programs for the computers (7.9). A failed update goes back to the version before by itself, and the panel says why. |
| M-6 | P1 | A diagnostics screen shows Wi-Fi strength, the connection to the server, the last report from each computer, free memory and firmware version. |
| M-7 | P0 | The settings page (6.4) renames, reorders, clears, removes and adds back accounts. Changes reach the panel without a restart. |
| M-8 | P0 | The panel calls one server at most. A new one needs a tap on the panel, once (6.5). Without that, somebody who has learned the device key could make the panel take its numbers from a server of their own. |

## 6. Interface

Section 6.6 has the measurements of the screens. The README has pictures of them, with made-up accounts.

### 6.1 Home screen (1024 × 600, landscape)

```
┌────────────────────────────────────────────────────────────────────────┐
│   12:30  Sat 26 Dec                         Updated 2 min ago  Wi-Fi   │
│       work              home            studio.two         OpenAI      │
│   @example.com      @example.org      @example.com          work       │
│     55% left          72% left          6% left           63% left     │
│   ┌──────────┐      ┌──────────┐      ┌──────────┐      ┌──────────┐   │
│   │          │      │          │      │          │      │          │   │
│   ━━━━━━━━━━━━      │          │      │          │      │          │   │
│   │          │      │██████████│      │          │      │          │   │
│   │▄▄▄▄▄▄▄▄▄▄│      │██████████│      │          │      ━━━━━━━━━━━━   │
│   │██████████│      │██████████│      ━━━━━━━━━━━━      │██████████│   │
│   │██████████│      ━━━━━━━━━━━━      │          │      │██████████│   │
│   │██████████│      │██████████│      │          │      │██████████│   │
│   │██████████│      │██████████│      │▄▄▄▄▄▄▄▄▄▄│      │██████████│   │
│   └──────────┘      └──────────┘      └──────────┘      └──────────┘   │
│      resets            resets            resets            resets      │
│    Thu 22:00         Mon 09:00         Tue 14:00         Wed 08:00     │
└────────────────────────────────────────────────────────────────────────┘
       amber              blue              red               blue
```

Example, at Saturday 12:30: work@example.com still has 55% left, but 77% of its week is still to go, so it is amber. home@example.org has 72% left and resets on Monday, so there is plenty to spare.

**The label** of a Claude tank is the account's email address, because that is how the owner knows the accounts. The part before the "@" stands in large letters and the rest below it: two addresses can differ in only one of the two. An OpenAI tank says "OpenAI", and below it the part before the "@". An account with a name (6.4) shows that in large letters, and below it the part before the "@". What is too long ends with dots. An account without an address is called "Claude A", "Claude B" and so on.

A place without an account shows "Free" above an empty outline with a plus sign, and below it "tap to add" (U-12). Before the very first report, the panel says "Now set up the first computer", and below it the address of the settings page and the PIN.

**The bar at the top** has the time and the date on the left. On the right are a Wi-Fi symbol and a few words:

| When | Words |
|---|---|
| Reports arrive | "Updated 2 min ago": the age of the newest report of any account |
| **The newest report is an hour old or older** | "No report for 3 h" |
| No network for less than a minute | They stay. Only the symbol goes dark, because the panel often finds its network again within seconds |
| No network for 1 to 10 minutes | "Connecting to Wi-Fi", unless the newest report is an hour old |
| **No network for 10 minutes or longer** | "No Wi-Fi for 10 min", and the symbol is crossed out |
| After a power cut, until the time is known | "Connecting to Wi-Fi", then "Getting the time". "--:--" stands in place of the time |
| In the first two minutes after the start, while the newest report is an hour old | "Connecting to Wi-Fi", then "Getting the numbers". The panel was off, so nothing is wrong yet |
| **Still no time a minute after the start** | "No Wi-Fi for 1 min" or "No time from the internet". While the network comes and goes, the words from above |
| **No network was ever chosen, or the Wi-Fi chip is silent** | "No Wi-Fi chosen" or "Wi-Fi fault: switch off and on" |
| The panel has a network, but has not reached its server for 10 minutes or longer | "Server not reached for 23 min" |
| **The same, and the newest report is an hour old.** Then a minute is enough | The same words, and from 20 days on "Server not reached, 20 days", because there is no room for more. They come before "No report for 3 h", because they say why |
| No report has ever arrived | None. The middle of the screen says it |
| An update is being installed, or is on trial (7.9) | "Installing an update, 45%", "Trying the new version". In place of all other words |
| For an hour after an update, unless one of the bold cases counts | "The new version is installed" or "The update did not work" |

In the bold cases the words are larger and brighter. All tanks are gray then (U-7), or soon will be: what only the owner can repair is shown at once. The bar always gives ages, so that no second clock time stands beside the first.

Every hour, the whole picture moves by one pixel, against image retention (12). It goes to and fro: 2 px to each side of its place within 8 hours, and 5 px up and down within 20. Nothing gets cut off, because the texts leave 3 px free at the sides, 8 at the top and 11 at the bottom.

### 6.2 Rules for each tank

1. **Line height** = time until the reset ÷ 7 days.
2. **Color:** red at 10% left or less. Otherwise amber if the level is more than 10 points below the line. Otherwise blue.
3. **After a reset with no new report,** show an empty outline marked "Reset", and below it when that was. The account is probably full again, but nothing has confirmed it.
4. **If Claude Code also reports a 5-hour limit** (an Ultra account that is not verified yet), show whichever limit has less left, and label it.
5. **If the week has not started** (only OpenAI, see 4.1), show a full blue tank with the line at the top. "resets" and the time change to "starts" and "on first use". The panel decides this when a report arrives: 0% used, and a reset time at least 6 days, 23 hours and 55 minutes away by the panel's own clock.
6. **If the account's login on the server ends soon** (U-13), the line below the tank says by which day to sign in again: "sign in by Sun", on that day "sign in today", and from the moment at which the login can have ended "sign in again". This begins two days before the day that it names, and that is the last whole day on which the login is sure to live. The reset time moves up into the small line above, such as "resets Thu 22:00". If the number is old, "as of 09:12" stands there. After a reset it is "reset Mon 13:00", and after "Clear this week" "no number yet".

### 6.3 Account details

Tapping a tank opens that account's details. The accounts shrink to a strip on the left, so their levels stay in sight.

| Shown | What it tells you | How it is worked out |
|---|---|---|
| Headline | "Runs out Monday 11:30", or "Lasts until it resets" and how much will be left | Average use since the week started, carried forward |
| Chart | This week's level, the time-left line and a dashed forecast that ends in a ring | The panel's stored readings |
| Used, by computer (Claude) | How much of the week each computer used | Each rise in the percentage is credited to the computer that reported it |
| Used, by day (OpenAI) | How much was used each day | Codex gives only the account's total, so there is no split by computer |
| Login on your server (Claude), in place of the split by computer | "can end on Mon 18 Jan", then "can end any time". If no report has come for an hour although one could, "has probably ended": the panel must have been connected to the server for two minutes. Below it "Sign in there again." | Only when the tank says that it is time to sign in again (6.2, rule 6) |
| Resets in | Time until the reset | The reset time |
| Your pace, safe pace | Percent used per day so far, and the most per day that still lasts the week | Percentage ÷ days |
| Last report | How old the number is | Time of the last report |
| Fable limit (Claude) | How much is left of Fable's own weekly limit, and when it resets if that is not the week's own reset | `/usage`, through the reporter (R-10) |
| Banked resets (OpenAI) | One-time resets still available | Codex [4] |
| 5-hour limit | What is left of it, and until when. Only if it is lower than the week's (6.2) and the headline says something else | The last report |

- The split by computer is approximate, because each rise is credited to the computer that reports it first. Only Claude Code in a terminal reports its own use at once. What is used in VS Code, on claude.ai or on the phone goes to the computer that reads `/usage` next (4.2).
- "Not recorded" is what cannot be credited to a computer: what was used before the panel knew the account or before its readings begin, for example after "Clear this week" (6.4), and 3 points or more after 12 hours without a report. In a normal week, the first reading is credited to its computer like any other.
- OpenAI's days follow the line in the chart: what was used between two reports is spread evenly over the time between them. If the first reading is "not recorded", the days up to it share one bar. The days after the last report have none.
- After an early reset (D-2), the split, the forecast and the pace count from that moment. If 3% or more is used again when the panel notices the reset, they count from the last reading before it.
- After such a reset, an idle session can still send its old, higher number. The panel then shows that until the next live one (D-2). When the number falls again, this is no second reset. So a fall counts as a reset only if the higher number was there for 12 hours, or if less than 3% is used now and the higher number was reached in several steps or was the first one that the panel saw.
- Tapping the account that is already open closes its details, like the × button.
- Text here can be smaller than on the home screen, because it is read at touching distance.

The headline and the line below it, in this order. The first row that fits counts:

| When | Headline | Below it |
|---|---|---|
| The week was cleared (6.4) | Waiting for the next report | Its numbers were cleared. Without a network: what the bar says |
| The panel does not know the time yet | What the bar says | The numbers are from Sat 26 Dec, 12:30 |
| The reset time has passed, without a report since | Was reset today 13:00 | Probably full again. No new report since then. Without a network: "Probably full again. No Wi-Fi for 12 min." |
| No network for 10 minutes, or all tanks are gray because the panel does not reach its server | What the bar says, such as "No Wi-Fi for 12 min" or "Server not reached for 3 h" | The numbers are from 12:30 |
| In the first two minutes after the start, while all numbers are an hour old (6.1) | Getting the numbers | The numbers are from Sun 22:10 |
| No report for an hour | No report for 2 days | Is MacBook Pro awake and signed in? With nothing left: "Nothing was left. It resets on Monday at 13:00." |
| The week has not started (6.2, rule 5) | Its week has not started | It starts on first use and lasts 7 days |
| Nothing left | Nothing left | It resets on Monday at 13:00 |
| The 5-hour limit is lower (6.2) | 3% left until 23:40 | That is the 5-hour limit. The week has 55% left. |
| The first 12 hours after a reset | New week. After an early one: "Was reset early" | Too soon for a forecast. If the tank is not blue: "12% is used already. Too soon for a forecast." |
| The forecast ends before the reset | Runs out Monday 11:30. If the tank is still blue: "May run out Monday 11:30" | 3 days before it resets, if you keep this pace |
| It does not | Lasts until it resets | About 62% will be left then, if you keep this pace. With nothing used: "Almost nothing is used so far" |

- "May run out" stands beside a blue tank. An account that is only a little below the time-left line can already run out before the reset, but its tank turns amber only at 10 points below the line (6.2).
- The forecast is rounded to half an hour, because minutes would only seem exact. If it lies seven days ahead, on a day with the same name as today, it is "next Thursday".
- "Your pace" and "safe pace" are left out when nothing is left, when no week is running, and when the tank is gray (U-7), because the time without reports would count as time without use. In the first 24 hours, your pace is "3% in 5 h", and in the last 24 hours, the safe pace has the same form.
- Fable's limit is left out when nothing is left of the week, and when its number is more than an hour older than the last report: only `/usage` has it, not the status line.

### 6.4 Settings page

It is opened in a browser on a phone or computer (7.7). Only the Wi-Fi password, and the name of a hidden network, are typed on the panel itself (M-1).

Adding an account needs no form: on any computer that has been set up, sign in with Claude Code or Codex. The account then appears on the panel by itself, within about 10 minutes, and on this page marked "New", for a day or until it has a name. Give it one, or keep the email address. If that computer already has a Claude account, another one needs a folder of its own (7.6). The page says all this under "Add an account".

| Control | What it does |
|---|---|
| Panel preview | Shows the tanks in their current order, so every change is visible at once |
| Name | Up to 12 characters, which is what fits above a tank. Thai works too. An empty name goes back to the email address |
| Up and down arrows | Change the order. Top to bottom on this page is left to right on the panel |
| Clear this week | Forgets the account's readings for this week and its reset time, for example after a report with a wrong name (D-8). The tank then waits for the next report. An early reset needs this only if no computer reads `/usage` for the account (D-2), and then the forecast counts from the start of the week |
| Remove | Takes the tank off the panel. Later reports are stored but not shown |
| Add back | Returns a removed account with its readings, if a place is free |

- Each account shows its plan and its email address, also when it has a name.
- Light at night: the same three values as on the panel (6.5), two lists and a slider. While it moves, the panel shows each step. A thumb that lands on it and only scrolls the page changes nothing.
- The panel holds four accounts. A fifth appears only after one is removed.
- It remembers eight, with the removed ones. For a ninth, it forgets the removed one that has gone the longest without a report.
- Update: takes the file for an update (7.9), and says how far it is and how it ended.
- The panel's server: its name, and whether it is connected or why not. "Do not use it any more", pressed twice, takes it away.

### 6.5 Other screens

- **Settings:** press and hold the home screen for 3 seconds, or tap a free place (U-12). It shows the QR code, PIN and IP address for the settings page, and buttons to the light at night, to diagnostics and to Wi-Fi. The QR code holds the address and the PIN, so a phone needs no typing. Settings and diagnostics close by themselves 5 minutes after the last touch.
- **Wi-Fi** (M-1): opens by itself on the first start. It shows the networks nearby with their signal, and says which ones the panel cannot join. Below the list: "The panel uses 2.4 GHz networks only. iPhone hotspot: turn on "Maximize Compatibility"." A hidden network can be entered by name. The keyboard on the screen has every character that a Wi-Fi password can contain.
- **Diagnostics** (M-6): the network and its signal, the server and since when it is connected, or why not, the version, how long the panel has been running and why it started, memory, the clock, and when each computer last sent a report.
- **Light at night** (U-8, M-2): "Dim from" and "Until" in steps of half an hour (at first 23:00 and 07:00), and "Light" from 1 to 10 (at first 6), each with a - and a + button. By day it is always 10. The panel shows each chosen step for 5 seconds. It closes like the settings.

| When | Light |
|---|---|
| Within the hours | The chosen step. It gets dim within a few seconds |
| A finger touches the panel, and for a minute after the last touch | 10, at once. The touch also does what it does by day |
| Another screen than the home screen is open | 10 |
| The time is unknown | 10 for the first minute after the start, to show that the panel lives. Then as within the hours: after a power cut at night without internet, it must not glare until the morning |
| The same time twice, or the light 10 | Always 10 |

- **A new server** (M-8): opens by itself, over the home screen or the settings, when a computer has told the panel about one (7.8). "Shall the panel get numbers from this server?", then the user and the name, such as `me@server.example.net`, and "The panel then calls it from nearly any network." or which one it replaces. Below: "Say yes only if you have just given the command "tokentanks-reporter server" yourself." The buttons are "Yes, use it" and "No". After "Yes", the screen shows how far the connection is, and closes 10 seconds after it is there. The question goes away after 10 minutes.

### 6.6 Look and measurements

Font: Inter, regular and medium. Sizes are font sizes in pixels.

| Use | Color |
|---|---|
| Background | `#0F1113` |
| Detail background, selected row, cards | `#1B1F23` |
| Main text, time-left line | `#F2F2F2`. The line in the chart of the details: at 75% |
| Small text | `#A8A8A8` |
| Blue: level, empty part | `#338CED`, `#14283F` |
| Amber: level, empty part | `#FBB315`, `#3B2D0D` |
| Red: level, empty part | `#DC3C3D`, `#3D1A1B` |
| Gray, for a number that cannot be trusted: level, empty part | `#757C84`, `#2A2E33` |
| Outline for "Reset", a free place, or where the chart knows nothing | `#4A5057`, dashed, 2 px |
| Name and plus sign of a free place | `#8D949B` |
| Details: explanation, "time left" | `#CFD2D5` |
| Details: bars of the computers and days, of "not recorded", × button | `#9AA1A8`, `#4A5057`, `#2D3238` |

The display can show 65,536 colors. The firmware uses the nearest ones that keep the tint (`ui.h`).

**Home screen.** The bar takes the first 46 px, without a box or a line of its own. Below it are four equal columns, 256 px wide, everything centered. Texts stand on the given height (baseline). From top to bottom:

| Element | Size and position |
|---|---|
| Bar: time, date | 36 medium on 36 px, the time from x 40 in the main color, the date from x 174 in the small-text color. The date does not move when the time gets wider |
| Bar: words | 28 in the small-text color, on 36 px, up to x 932. In the bold cases of 6.1, 36 medium in the main color. Not amber: that is the color of an account that is used too fast |
| Bar: Wi-Fi symbol | 40 × 28 px, from y 10, up to x 984: a dot and two arcs in the small-text color, those above the signal in `#4A5057`. All are lit from -60 dBm, one arc less from -72 dBm, and only the dot below that. Within 2 dB of a limit it stays as it is, so that it does not flicker. Crossed out with a line in the main color |
| Label | 32 medium, on 80 px, and below it 28 in the small-text color, on 111 px. At most 244 px wide |
| Number | 104 medium, on 201 px. To its right, "%" (44 medium) sits above "left" (28) |
| Tank | 176 × 289 px, from 219 px, corner radius 10. The level fills from the bottom with a flat top |
| Time-left line | 200 × 6 px, so it extends 12 px past the tank on each side, with 2 px of background color above and below |
| "resets" | 28, small-text color, on 544 px |
| Reset time | 36 medium, on 582 px, such as "Thu 22:00" or "today 18:30" |

After 20 minutes without a report, "resets" changes to "as of 09:12" and the line below to "resets Thu 22:00" at 28, or to "5-hour limit, 14:00" (6.2). From another day, it is "as of Tue 09:12". "sign in by Sun" (6.2, rule 6) stands in the line below at 28, too.

"Reset" stands in the middle of its outline, like the reset time (36 medium). A dash takes the place of the number. A free place has a plus sign in the middle instead, 64 px wide and high and 6 px thick, and no dash. "tap to add" stands where "resets" stands on the others.

**Account details.** The heights are baselines again.

| Element | Size and position |
|---|---|
| Strip | 232 px wide, with four rows of 150 px. In each, from x 24: name 26 on 32 px, second line 20 on 56 px, number 48 medium on 104 px, and from 118 px a bar of 184 × 16 px with a 4 px time-left mark. The row of the open account has the detail background and its name the main color, the other names the small-text color. Without a number, the bar is a dashed outline. "Reset" is 36 medium |
| Texts | From x 264: name 28 medium and plan 24 on 46 px, headline 42 medium on 98 px, explanation 26 on 136 px |
| × button | 76 × 76 px, at the top right |
| Chart | 672 × 168 px, from x 320 and y 166, for 7 days and 0 to 100%. The level is a 5 px line in the account's color over a 22% tint, and ends in a dot of 16 px. The time-left line is 3 px and runs from 100% at the start to 0% at the reset. "100%" and "0%" (20) are on its left, and day names (22) on 364 px, with today brighter. "time left" (22) stands beside its line |
| Forecast | Short dashes in the account's color from the dot to a ring of 14 px, where the level reaches 0% or the week ends. Beside the ring (24 medium): the time, or how much will be left |
| Where the panel knows nothing | A dashed outline with the reason in two lines (20): "not recorded before Sat 09:12" or "no report since Sat 09:12" |
| Usage | Below the chart, up to x 606, with a title (22) in the first line. By computer: lines at 24, with bars from x 460, 12 px thick and up to 72 px long. By day: for each day a standing bar, 12 px wide and up to 80 px high, with its number (22) above and its name (22) below. The first is centered on x 281, and then there is one every 44 px. What cannot be credited has a darker bar |
| Login that ends soon (U-13) | In place of the usage: the title "Login on your server" (22), in the second line what is known about it (24), and in the third "Sign in there again." in the small-text color |
| Facts from 6.3 | Beside it, from x 650 to 992, at 24 |

Words in the chart are left out where they would touch a line. Both columns below it share the same lines: up to five, 36 px apart, from 411 px on, or six, 32 px apart, from 408 px on.

**Settings page.** One column, at most 520 px wide, in the same colors. Buttons are at least 44 px in each direction, and text is 14 px or larger, except for the labels in the preview (13 px).

## 7. Technical design

### 7.1 Hardware

| Part | Specification [12] |
|---|---|
| Main chip | ESP32-P4 revision 3.2, dual-core RISC-V, 400 MHz |
| Memory | 32 MB PSRAM, 32 MB flash |
| Display | 7-inch, 1024 × 600 (about 0.15 mm per pixel), MIPI-DSI, capacitive touch |
| Wireless | ESP32-C6 co-processor, Wi-Fi 6 on 2.4 GHz |
| Clock | RTC battery holder, rechargeable 1220 cells only |

### 7.2 Software

| Layer | Choice |
|---|---|
| Framework | ESP-IDF 5.5.5 with Waveshare board package 3.0.1 [13]. BOARD.md has the full list and the reasons |
| Interface | LVGL, through the Waveshare board package |
| Wi-Fi | `esp_wifi_remote` with `esp_hosted`, because the main chip has no radio of its own |
| Name in the network | `espressif/mdns`, for `tokentanks.local` |
| Connection to the server (7.10) | SSH, with libssh 0.12.2 [19] as a package for ESP-IDF [20], and ESP-IDF's own crypto library (mbedTLS) |
| Time | Internet time (NTP), or the server's time in a network that blocks it. This and the connection to the server are the panel's only internet use. All rules need the time, so the panel accepts reports only when it has it, about 12 seconds after the start |
| Settings and last known values | NVS. The values are saved at most once a minute, so that the flash lasts for many years |
| History | LittleFS partition in flash |
| Reporters to hand out (7.8) | Two partitions with the packed programs for four systems, one for each of the two versions that the flash can hold (7.9). The panel unpacks them while it sends them, because Windows has no tool for that at hand |
| Updates (7.9) | Two places of 3 MB for the firmware, and ESP-IDF's bootloader, which can go back to the version before |
| Reporter | One small Go program, built for Windows, macOS and Linux. It has its own few lines for HTTP: with Go's library, four programs would not fit into the panel |

The panel knows "an account with a weekly percentage and a reset time". How to read the numbers stays in the reporter. Only the rules in D-2, D-3, D-8 and 6.2 differ between providers, so a new provider needs a small change to the firmware.

### 7.3 Report message

```http
POST /api/v1/usage HTTP/1.1
Host: tokentanks.local
Authorization: Bearer <device key>
Content-Type: application/json

{
  "v": 1,
  "provider": "claude",
  "account": "a3f91c",
  "email": "work@example.com",
  "plan": "Ultra",
  "computer": "macbook",
  "weekly": { "used_percentage": 45.0, "resets_at": 1798729200 }
}
```

- `provider` is `claude` or `openai`.
- `account` is a short code made from the signed-in account's ID. It is the same on every computer. Claude Code gives no account ID, so for Claude it is made from the organization ID and the email address.
- `email` is the account's address, which labels its tank (6.1). The panel keeps 64 bytes of it. A report without one leaves the label as it was.
- `used_percentage` is what is **used**. The panel converts it to what is left.
- `resets_at` is Unix time in seconds, supplied by Claude Code or Codex, so a wrong clock on one computer does no harm.
- `five_hour` is optional and has the same two fields.
- `banked_resets` is an optional number, sent only for OpenAI.
- `live` is optional. It is `true` when the number was read from the account at that moment: always for OpenAI, and for Claude when it comes from `/usage`.
- `fable` is optional and has the same two fields as `weekly`: Fable's own weekly limit. It comes only with live Claude reports.
- `test` is optional. When it is `true`, the panel checks and answers the report as usual but stores nothing. It never answers a test with `409` or `422`, because a test takes no place on the panel and belongs to no account. The reporter's test option (R-2) uses it.

| Response | Meaning |
|---|---|
| `204` | Accepted. Also for old numbers that change nothing (D-2) |
| `400` | Malformed, or a percentage or time out of range |
| `401` | Wrong device key |
| `409` | The panel already shows four accounts |
| `422` | The reset time does not fit this account, so the numbers were ignored (D-8) |
| `502` | Only on a workstation, a Mac or a server: the reporter in between (4.4, 7.8, 7.10) does not reach the panel |
| `503` | The panel does not know the time yet, or its tests are running. Try again later |

**The panel first has to prove that it is the panel.** In another network, any device can have its address. So before a computer sends the device key or a report, it sends a riddle without the key: `POST /api/v1/proof` with `{"v":1,"riddle":"…"}`, which are 32 to 64 random hex digits. The answer is `{"proof":"…"}`, the riddle's HMAC-SHA-256 with the device key, in hex. The computer calculates the same and compares. A proof counts for 30 seconds. After an error, or after an answer that no panel would give, there is a new riddle at once.

### 7.4 Reading the Claude limit

Setup (7.8) adds this to Claude Code's `settings.json` on each computer:

```json
{
  "statusLine": { "type": "command", "command": "~/.tokentanks/tokentanks-reporter statusline" }
}
```

Claude Code then runs the reporter and passes it JSON on standard input [2]:

| Field | Sent as |
|---|---|
| `rate_limits.seven_day.used_percentage` | `weekly.used_percentage` |
| `rate_limits.seven_day.resets_at` (Unix seconds) | `weekly.resets_at` |
| `rate_limits.five_hour`, only if present | `five_hour` |

- `rate_limits` can be missing at the start of a session. Claude Code 2.1.358 then fetches it by itself within about 10 seconds, before the first reply. Either limit can be missing on its own.
- Claude Code cancels a status line program that is still running when the next update arrives. The reporter must hand the sending to a separate process and exit at once.
- This text works in every shell, also when the user's folder has a space in its name. On Windows, Claude Code runs it in Git Bash or, if that is not installed, in PowerShell, and a quoted program works in only one of the two.
- If there is a status line already, it stays (R-9). The command becomes `{ ~/.tokentanks/tokentanks-reporter statusline -pass || cat; } | { <the old one> }`: the reporter reads along and prints nothing. If it should ever be gone, `cat` takes its place.
- One mistake in `settings.json` switches off all of it, also hooks and permissions. So the reporter changes nothing else in there, keeps a copy, and leaves a file alone that is not valid.
- `claude auth status` names the login that is stored now, but a session in another terminal can go on with an older login for hours. The reporter therefore compares the reset time with those of the accounts it knows. It sends nothing when it is not certain whose numbers they are.
- Claude Code 2.1.352 or newer is needed. That is what the slower "stable" channel delivered on 2026-12-26. In some older versions, asking for the account at a bad moment could sign the user out.

Every 10 minutes the reporter also runs Claude Code's own `/usage` command in the background. The answer holds the account's current limits as JSON, including Fable's. These reports are marked `live`.

- The reporter asks `claude auth status` before and after. If the account has changed in between, it sends nothing.
- When the server is busy, Claude Code shows the last known numbers and says so. The reporter does not send those.
- It uses the `claude` program for the terminal. If that is missing, it uses the copy inside the VS Code extension, provided that it is new enough.

### 7.5 Reading the OpenAI limit

The reporter starts `codex app-server` and exchanges one line of JSON per message over standard input and output. It sends `initialize` and `initialized`, then `account/read`, which names the account, and `account/rateLimits/read` [4]. The answer can hold several limits. The one with the ID `codex` is shared by ChatGPT and Codex, and the others count single models. In it, the reporter uses the window whose `windowDurationMins` is 10080 (7 days), and takes `usedPercent` and `resetsAt` from it. `rateLimitResetCredits.availableCount` gives the number of banked resets, when OpenAI provides it. Codex CLI 0.154.0 or newer is needed.

### 7.6 Hellos, and more than one Claude account on a computer

A reporter that keeps running (R-11) says once a minute that it is there:

```http
POST /api/v1/computer HTTP/1.1
Authorization: Bearer <device key>

{ "v": 1, "computer": "laptop" }
```

The answer is `204`, or `400`, `401`, `502` or `503` as in 7.3. So the reporter knows whether the panel is there. If not, it asks again every 10 seconds, and leaves Claude Code and Codex alone meanwhile. As soon as the panel is back, it reads the limits.

**More than one Claude account.** Claude Code knows one account per configuration folder, and Anthropic's documentation recommends a folder for each account [15]. The reporter reads the usual login, and each folder in `~/.tokentanks/claude`. The user makes such a folder by signing in with Claude Code itself, here for one called "work":

```
CLAUDE_CONFIG_DIR=~/.tokentanks/claude/work claude auth login
```

- The reporter only asks Claude Code whose login this is (`claude auth status`), and for its limits (`/usage`). It never signs in or out, and never reads, copies or removes a login.
- These folders are for the reporter alone, one account in each. So there was never another account in there, the name is certain, and the reporter does not need to compare the reset time (7.4).
- To take an account away, sign out in its folder in the same way (`claude auth logout`), and delete the folder.

**Logins that end (U-13).** The server's hello also says until when each Claude account can be read there:

```json
"logins": [{ "account": "7f3a9c", "until": 1800230400 }]
```

- `until` is the first moment at which the login can end. `claude auth status` names the last one (`loginExpiresAt`), about four weeks after the sign-in. Claude Code's documentation says that a login can end up to three days earlier, and that using it does not make it last longer.
- If an account has several logins on the server, the one that lasts longest counts. If Claude Code names no end for one of them, nothing is said about the account.
- The day belongs to the account whose numbers the login gives, also if Claude Code names another one (7.4).
- The reporter remembers this, because Claude Code may not name the account any more when the login has ended. If it says before that time that nobody is signed in, `until` is that moment. The same counts for an account that had to make way for another one in the server's usual login, as long as it has no other login there.
- If Claude Code names a much later end for the same account, somebody has signed in again there. Nothing is said about the account then until its next numbers come, because the name can be wrong until then (7.4).
- The panel believes it only from its server, and keeps it in memory only. After a restart it comes with the first hello.

### 7.7 The settings page

One file of HTML that the panel serves at `/`. It asks for the PIN, unless the address holds it as in the QR code, and keeps it in the browser. Then it talks to one address:

```http
GET /api/v1/settings HTTP/1.1
X-Pin: 123456
```

The answer has everything that the page shows: the accounts, also the removed ones, with label, level, color and line as on the panel; the computers; the time zone; the light at night (`"night": {"from": 46, "until": 14, "light": 6}`); the device key for the setup commands; the programs that the panel can hand out; and the server, such as `"server": {"name": "me@server.example.net", "open": true, "text": "connected"}`, or `null`. A `POST` to the same address changes one thing and gets the same answer:

| `do` | What else | What it does |
|---|---|---|
| `rename` | `provider`, `account`, `name` | Renames an account |
| `place` | `provider`, `account`, `place` | Moves it: 0 is the first on the left, and `null` is off the panel |
| `clear` | `provider`, `account` | "Clear this week" (6.4) |
| `zone` | `zone`, `rule` | Sets the time zone. The page has the list of them, with the rule that the panel's C library needs |
| `night` | `from`, `until`, `light` | Light at night (6.5): half hours after midnight, 0 to 47, and a step from 1 to 10. What is missing stays as it is, so the page sends only what was moved |
| `new key` | | Makes a new device key. All computers then need the command again, but not the server |
| `no server` | | The panel does not call its server any more (6.4) |

| Response | Meaning |
|---|---|
| `400`, `409` | It did not work. `problem` says why, for a person |
| `401` | Wrong PIN |
| `429` | Five wrong PINs in a row from the same device. From then on, the panel looks at only one a minute from there |

### 7.8 Setting up a computer

The settings page has one command for each system. It downloads the reporter from the panel (port 81), compares its SHA-256 with the one in the command, and starts `setup` with the panel's address, the device key and, if one was typed on the page, a name for the computer. Without that, the panel shows the computer's own name. `setup` does this, and does it again when the same command is pasted later, for example for an update:

1. It sends a test report. If the panel does not accept it, nothing on the computer changes.
2. It puts the program and its settings into the folder `.tokentanks` in the user's own folder, on every system.
3. It adds the status line to Claude Code's settings (7.4).
4. It makes the reporter run in the background: with the Task Scheduler on Windows, launchd on a Mac and systemd on Linux. On a Linux computer without systemd, the panel gets only Claude's numbers, and only after each reply.
5. It waits for the first round and shows for each account whether it was sent.

- **The commands use the IP address, not `tokentanks.local`.** Windows 11, macOS, iPhones and Android find that name, but on Linux only some programs do, and the reporter is not one of them. When the panel no longer answers there, or another device does, the reporter looks for it by its name and saves the new address. On Linux, the command has to be pasted again.
- **On a Mac, launchd starts the reporter through Apple's `osascript`.** Since macOS 15, a program needs a permission to reach other devices in the home network. When launchd itself starts a program like this one, macOS usually blocks it without asking. A program that `osascript` starts gets through. Others have measured that on macOS 15.7, 26.3 and 27.0, but Apple does not document it. The user sees "osascript" in the list of login items. `setup` waits until the reporter has reached the panel from there. If that does not happen, it names the place in the Mac's settings.
- On a Mac, the status line hands its report to the reporter in the background. Straight to the panel, it would need the same permission for the app around it, such as VS Code. A command pasted into Apple's Terminal needs none. In another terminal app, `setup` can fail, and then says so.
- A background job does not know what a terminal has set, such as the folders of programs or a proxy. `setup` writes that down for it. When it comes through SSH, it asks the user's shell there.
- `tokentanks-reporter workstation <name>` sets up a workstation from a computer that is set up already. It sends the program and the settings through the SSH connection, so the device key never stands in a command that others there can see, and adds the way back (4.4). The settings page's command for Linux hides the key in the same way. An older reporter may not pass on everything that a newer one sends, so `workstation` first asks for an update of this computer if the panel has another version. `server` does the same.
- `tokentanks-reporter server <name>` sets up the server (4.5), from a computer that is set up already and that SSH leads to the server. `<name>` is what the user types after `ssh`. It does this, and can be repeated:
  1. It asks the panel for its public SSH key, and gets the reporter for Linux from it.
  2. Through SSH, it sets up the reporter on the server like on every other computer. There it also runs while nobody is signed in (`loginctl enable-linger`, which usually needs no administrator).
  3. On the server, it adds one line for the panel's key to `~/.ssh/authorized_keys`, after a copy of that file. It checks that all other lines are the same as before. The key can start this one command, and open no terminal, no files and no ports [21]:

     ```
     restrict,command="exec ~/.tokentanks/tokentanks-reporter panel" ssh-ed25519 AAAA... TokenTanks panel
     ```

  4. It tells the panel where the server is (7.10). For a new server, somebody touches "Yes, use it" on the panel now (M-8).
  5. It waits until the panel has called, and shows the accounts. If the panel has reached the server inside its own network, that does not prove the way from elsewhere, and the command says so.
- `tokentanks-reporter remove` undoes all of it, on a server also that line. Only the folder stays, because it can hold logins (7.6). On a workstation, the way back in the other computer's `~/.ssh/config` stays too, and `remove` says so. The panel itself does not hear that its server is gone, so there `remove` also names the button for that on the settings page.
- To end the running reporter, the new one leaves it a note, and it stops by itself. Ending it from outside could also end a Claude Code that is just renewing its login, and that can sign the user out.
- The programs are for Windows and Linux on Intel and AMD chips, and for Macs with both kinds of chips.

### 7.9 Updates

`tools\make_update.ps1` builds the last commit and makes one file, `update\TokenTanks-<time of the commit>.tokentanks`, of about 9 MB. It has the firmware and the programs for the computers (7.8), so both always belong together. The owner chooses it on the settings page under "Update", on any device in the home network. Nobody has to touch the panel.

1. The page sends the file in pieces of at most 16 kB. Each is a message of its own, so the computers can ask in between, and one that gets lost costs only itself:

   ```http
   POST /api/v1/update?at=32768&of=9355776 HTTP/1.1
   X-Pin: 123456
   ```

   The answer `{"at": 49152}` says which byte the panel wants next. `409` with a `problem` ends it. The file waits in the panel's memory. Nothing in the flash changes until all of it is there and its signature is right.
2. The panel takes only a file that is signed with the owner's own key (`local/update/key.pem`, made before the first build), and only a newer version than its own. A version is the time of its commit in UTC, and then the commit, such as `2026-12-28.1530-7b11be9`. Older ones need the cable.
3. The panel writes the file into the place that is not in use. What the owner changes meanwhile is saved at once, as always. Then it starts the new version **on trial**. After a minute, that one has to do all that the old one could do just before: draw its screen, read the touch, read what was saved, reach the Wi-Fi and the router, and answer on its settings page. The Wi-Fi and the page always count, because the next update has to come that way. As long as the trial runs, the new version saves nothing but a Wi-Fi that somebody chooses on the panel. So it takes no other changes, neither from the page nor on the panel, and says so.
4. If it can do all of that, it is accepted, saves, and starts once more, because some faults show only then.
5. If it cannot for 5 minutes, or if it crashes, hangs or loses its power, the old version comes back by itself. It says so on its screen for an hour, and on the page it says why, until a newer version runs. If the installing itself fails, it says the same, but on the page only until its next start.
   One thing does not count against the new version: if the Wi-Fi chip misses a start, the panel starts again by itself (BOARD.md). Then the trial begins anew, up to three times.
6. A version that crashes five times in a row later on is given up as well.

The page's state (7.7) has an object for it: `"update": {"step": "", "percent": 0, "version": "", "problem": ""}`. `step` is `installing`, `trying`, for an hour `done`, or empty.

An update changes neither the bootloader nor the partition table nor the software of the Wi-Fi chip. Those need the cable. And it changes nothing on the computers: each one gets the new reporter when its command is pasted again (7.8).

### 7.10 The connection to the server

The panel calls the server (4.5) over SSH and keeps the connection open. SSH proves both sides to each other and encrypts everything, so neither the device key nor the riddle of 7.3 is needed here. The panel has a key of its own for this. It makes that key itself, and the private half never leaves it.

**Where the server is,** the panel hears from the computer that sets it up (7.8):

```http
POST /api/v1/server HTTP/1.1
Authorization: Bearer <device key>

{ "v": 1, "host": "server.example.net", "port": 22, "user": "me", "key": "AAAAC3NzaC1lZDI1NTE5AAAAI...",
  "local": "192.168.1.20", "local_port": 22 }
```

- `key` is the server's own public key, by which the panel knows it again. `local` is its address in its own network: many routers do not lead back in what comes from inside, so the public name can lead nowhere there.
- The answer is `{"key": "...", "asks": true, "inside": false, "problem": ""}`: the panel's public key, whether a finger has to agree first (M-8), whether it reached its server at `local`, and why it did not reach it the last time. Without a `host`, the message is only a question.
- The same user on the same server at another address needs no finger, because the server's key proves it.

**A call.** If the panel is in the server's own network, or in one with the same range of addresses, it first tries `local`. If nobody answers there, or another computer, it goes to `host`. The server has to show the saved key before the panel shows its own. Then the panel opens one channel without a terminal. The server starts `tokentanks-reporter panel` there, whatever is asked for. This command only joins the connection to the reporter that runs all the time, through a socket that no other user can open. So a round of readings survives a lost connection. A new connection replaces the one before.

**What is said** are lines of text:

| From | Line | Meaning |
|---|---|---|
| Server | `TokenTanks 1 1798729200` | The greeting, with the time. It counts until the internet's has come (7.2). What a shell has printed before it is left out |
| Server | `problem The reporter does not run there` | In place of the greeting |
| Server | `usage {...}`, `computer {...}` | A report (7.3), or the hello of 7.6 |
| Panel | `204` | The answer to each of these two, with the status of 7.3 or 7.6. `404` for something that the panel does not know |

**When.** The reporter says hello once a minute. That is also the sign of life: after 130 seconds of silence, the panel hangs up and calls again. The reporter hangs up when an answer takes longer than 15 seconds. All this takes less than 1 MB a day, so a phone's hotspot will do. If a call fails, the panel waits 15 seconds, then 30, and then a minute each time. It calls at once when the Wi-Fi is back, in another network, and when a connection has ended that lasted for more than a minute. If the server turns the key down or shows another key of its own, the panel calls only every 10 minutes: some servers shut an address out after a few failures. When the setup (7.8) is given again meanwhile, the next call comes at most 3 minutes after the last one.

If a call fails, the panel also asks the network's name service. So it can say which of the two is wrong: the internet is away, or nobody answers at the server. The first is also how it notices that its own Wi-Fi is stuck, where the router answers no pings (BOARD.md, known fault 2).

**The kinds of keys and ciphers:** Ed25519 for both keys, `curve25519-sha256` or `ecdh-sha2-nistp384` for the exchange, `chacha20-poly1305` or `aes256-gcm` for the rest. Tested with OpenSSH 8.9 and 9.6.

## 8. Security

| Asset | Risk | Handling |
|---|---|---|
| Claude and ChatGPT logins | High | Never leave the computer they are on. The panel has no use for them. The user signs in to Claude Code and Codex themselves, and the reporter only asks these programs for numbers (7.6) |
| Wi-Fi password | Medium | Typed on the panel and stored there. Hidden while typing unless "Show" is pressed, never shown again (M-4) |
| The panel's SSH key for the server | Low. Its holder gets the reports with the email addresses. No terminal, no files, no ports, no login of an account | Made by the panel, and stored only there. The chip does not encrypt it, so if the panel is lost: `tokentanks-reporter remove` on the server, or delete the line "TokenTanks panel" in `~/.ssh/authorized_keys` |
| Device key, stored on every computer that is set up | Low. It only allows sending fake levels | Random per panel, readable only by the user's own login on each computer, can be replaced |
| PIN of the settings page | Low. It allows changing what the panel shows, and it gives the device key | Random per panel, shown only on its screen. After five wrong ones in a row from one device, it has one try a minute. Somebody in the home network who pretends to be 250 devices could still find it within days |

Nobody can put another program on the panel through the network: it takes only files that are signed with the owner's key, and none that is older than its own version. So the PIN, which a listener can learn, is not enough for that. Whoever has the panel and a cable can.

The connection to the server is encrypted, and safe in every network (7.10). Local traffic is plain HTTP. Reports contain only what R-3 names: percentages, times, plan names, short account codes, nicknames, the number of banked resets and the accounts' email addresses. So somebody who listens in the home network can learn the device key, the PIN and the addresses. Somebody who can also change what is sent there could hand a computer another program while it is being set up: the SHA-256 in the command comes from the same page. So set up computers and open the settings page only in a network that you trust. On the road, that is the hotspot of your own phone. In another network, a device that has the panel's address by chance learns nothing, because it cannot prove that it is the panel (7.3). There is one exception: it takes the panel's place within 30 seconds after a proof, and no message fails in between. Then it gets one message with the device key, and more only if it answers like a panel, until the 30 seconds are over. And whoever stands in front of the panel can read the addresses. That is the price of labels with email addresses (6.1).

On a workstation that others use too, another user could take the port of the way back (4.4) while no connection is open. Then no reports arrive from there. But that user learns nothing either, with the same exception (7.3).

Only a finger on the panel can allow a new server, never a message from the network.

Because the panel holds no account secrets, v1 does not use the chip's permanent hardware encryption. That keeps the board easy to reflash.

## 9. Quality targets

| Area | Target |
|---|---|
| Glance test, from 1.5 m | The user names the account with the most left within 2 seconds, 9 times out of 10 |
| Claude Code reply to updated tank | Under 3 seconds on the same network, under 5 seconds over SSH |
| Claude use outside a terminal to updated tank | At most 11 minutes while a computer signed in to that account is awake |
| OpenAI usage to updated tank | At most 11 minutes while a computer with Codex is awake |
| Tap on a tank to details on screen | Under 200 ms |
| Change on the settings page to the panel | Under 2 seconds |
| Power-on to home screen with last known values | Under 5 seconds |
| Wi-Fi back, or a new network, to the connection with the server | Under 20 seconds |
| Setting up one computer | Under 2 minutes |
| Stability | 14 days without a crash or manual restart |
| Wi-Fi loss | Reconnects automatically |
| Accuracy | Within 1 point of `/usage` in Claude Code and `/status` in Codex |

## 10. Milestones

The panel was built in this order, one milestone at a time. Each one was checked on the real computers or the real board before the next began, except for a few points (see below). M0 needed no board: a small stand-in server received the reports.

| # | Milestone | Done when |
|---|---|---|
| M0 | Reporter, no hardware | It identifies each account and shows the right weekly limit on every computer |
| M1 | Board check | Display, touch and Wi-Fi all work in one test build. Chip revision and board package version are recorded. (The C6 does not tell its version.) |
| M2 | First real tank | One account updates on the panel from a local computer, and from a workstation over SSH |
| M3 | All accounts | Each tank shows correct data, including the reset and gray states. The glance test passes. |
| M4 | Account details | Tapping each tank shows the right details for that account |
| M5 | Easy setup | A blank panel joins Wi-Fi from its own screen, each computer is set up with one pasted command, and accounts can be renamed, reordered and removed |
| M6 | Daily use | Night dimming, firmware updates |
| M6b | Anywhere | The owner's server feeds the panel: with all other computers off and the panel in another network, all tanks follow their accounts. Old numbers and logins that end soon show (U-6, U-7, U-13) |
| M7 | v1 release | 14-day stability run passed |

The screen hours (M-2) belong to the night dimming, so they came with M6.

The panel went into daily use on 30 December 2026, before all of these checks had been made. The README lists what nobody has tried yet.

## 11. Acceptance tests for v1

1. From 1.5 m, the user names the account with the most left within 2 seconds, without touching anything.
2. Replies on two computers signed in to the same Claude account update the same tank.
3. A reply on a workstation over SSH updates the panel.
4. After switching accounts with `/login`, the next reply updates the new account's tank and leaves the old one alone. This also holds while a second terminal goes on with the old login.
5. The status lines of two computers report 40% and then 35% used for the same Claude week. The tank stays at 60% left. The same after a live number (7.3) of 38%. A live number of 35% changes the tank to 65% left, because the limit was reset early (D-2).
6. A report for a new week at 2% used replaces the previous week's 90%.
7. An account with 55% left and 77% of its week to go is amber. The same 55% with 30% of the week to go is blue.
8. When the weekly reset passes with no report, the tank becomes an empty outline marked "Reset".
9. After using ChatGPT on the phone in a way that counts, the OpenAI tank catches up within 11 minutes. Advanced models, images and Voice count. Text chats on Instant do not [3].
10. With the panel unplugged, Claude Code and Codex work normally on all systems, with no visible delay or error.
11. With the router off for 20 minutes, the tanks turn gray, then recover without help.
12. After a power cut, the last values return with their original times.
13. No login or password appears in any report, in the serial log or on the settings page. No full email address appears in the serial log or in what the reporter prints.
14. Tapping a tank opens that account's details. Tapping another account switches to it. The × button and a 60-second wait both return to the home screen.
15. For a Claude account used on two computers, the split by computer adds up to the percentage used, also after an early reset.
16. A new account appears on the panel after its first use on a computer that is set up, with nothing typed on the panel.
17. Renaming or reordering an account changes the panel within 2 seconds, without a restart.
18. A removed account stays off the panel while computers still report it. Added back, it returns with its readings.
19. A blank panel joins Wi-Fi from its own screen, without a phone or a computer. After a wrong password it says so, and it keeps the network that worked before.
20. Claude use outside a terminal, for example on claude.ai, reaches the tank within 11 minutes while a computer signed in to that account is awake.
21. A report that names one Claude account but has the reset time of another changes neither tank, and the computer that sent it learns why (D-8).
22. The bar shows the same time and date as a phone. When the tanks turn gray because the router is off, it says so (U-11).
23. A tap on a free place opens the settings, and their page says how to add an account (U-12). An account that the user signs in to with Claude Code, in a folder of its own, appears on the panel by itself, and the usual login on that computer is still the same (7.6).
24. In a dark room, the panel gets dim at 23:00 and bright at 07:00. While it is dim, the numbers and the colors can still be read. A tap on a tank opens its details at once, with the full light, and a minute after closing them it is dim again (U-8).
25. After a power cut at night with the router off, the panel shows its tanks and is dim within two minutes.
26. An update that is chosen on the settings page starts on trial within 5 minutes, and is accepted about a minute later, without a finger on the panel. The accounts, their readings, the PIN, the key and the Wi-Fi are the same, and the computers go on reporting (M-5).
27. A new version that crashes, hangs or cannot do what the one before could: within 10 minutes, the one before is back by itself, and the page says why (M-5).
28. The plug is pulled while an update is sent, while it is installed, and while it is on trial. Each time, one of the two versions runs afterwards with all accounts, and the next try works (M-5).
29. With all computers but the server off, and the panel in another network such as a phone's hotspot, all tanks follow their accounts within 11 minutes (4.5).
30. The Wi-Fi goes away and comes back, the server starts again, or its internet connection fails for a while: afterwards the panel is connected again within 2 minutes, without help.
31. On the server, the panel's key gives no terminal, no files and no ports, whatever is asked for. The private half never leaves the panel, so this is tried with the same line for another key, against real OpenSSH servers (`TestRealSSH`). On the owner's server, the panel's line is the one of 7.8. All other lines of `~/.ssh/authorized_keys` are the same as before the setup, and `remove` takes out only the panel's.
32. Another computer in the place of the server hears neither a report nor the panel's public key, and the panel says why it is not connected.
33. A new server is used only after a finger on the panel has agreed (M-8).
34. The reporter never signs in or out, and never changes a login, whatever Claude Code answers (7.6).
35. After 20 minutes without a report, a tank says from when its number is. After an hour, it is gray. If that is so for all of them, the bar says why (U-6, U-7, U-11).
36. Three days before a login on the server can end, its tank says by which day to sign in again, and its details say where. After the user has signed in again there, the tank looks as before (U-13).

## 12. Risks

| Risk | Impact | Response |
|---|---|---|
| Claude is used outside a terminal (VS Code's Claude panel, desktop app, claude.ai, phone) | The panel shows too much left for some minutes | `/usage` every 10 minutes (R-10) |
| Fable's separate weekly limit runs out first | Fable stops while the tank still shows room | The account details show Fable's limit (6.3) |
| Claude Code leaves out the usage fields, as users reported for some versions [7] | Claude tanks stop updating | Tanks turn gray instead of showing wrong data, and `check` says what is missing |
| `claude auth status` does not identify the account | Reports cannot be matched to a tank | It does. An account with a folder of its own has a name that is certain (7.6) |
| No awake computer has Codex signed in | The OpenAI tank stops updating | Set up Codex on at least two computers |
| Claude resets a limit early. On 1 and 4 September 2026 it did so by itself. Since then, the user starts such a reset with a click. The reset time stays the same | Too little shown as left | A live number that is clearly lower replaces the old one (D-2) |
| Two Claude accounts have the same reset time | The reporter and the panel (D-8) cannot tell their numbers apart. A computer then sends only the account that it saw first | Give such an account a folder of its own, where the time does not matter (7.6) |
| Anthropic moves an account's weekly reset time. It says that the time is fixed [14], and no lasting move is known since June 2026 | Computers that know the account stop sending its numbers, and its tank turns gray | `check` says so and names the file to delete. Then the computer learns the new time. The panel believes it after "Clear this week" (6.4), or when the week that it knows is over |
| The router gives the panel another address | Reports do not arrive | The reporter then looks for `tokentanks.local` (7.8). A fixed address in the router avoids it, and Linux needs that |
| A later macOS also blocks programs that `osascript` starts (7.8) | The reports from a Mac stop, and its tanks turn gray if no other computer has their accounts | `check` on the Mac says that the panel does not answer. The proper way would be a signed app, for which Apple wants a paid developer account |
| Every Claude login ends some day, about four weeks after the sign-in. `claude auth status` names the last possible day, and it can be three days earlier | The tank turns gray an hour later | The panel says three days before by when to sign in again on the server (U-13). On every computer, `check` shows the day for each login |
| A network does not let SSH through, or wants a sign-in on a web page | The panel does not reach the server, and says so after 10 minutes. The tanks turn gray after an hour | The hotspot of a phone |
| The server is off, or its internet connection fails | The same | The other computers go on reporting in the panel's network. The panel calls again by itself |
| A later version of OpenSSH drops the kinds of keys that the panel knows (7.10) | The panel is not connected any more after an update of the server | The panel has two ways to exchange keys. Servers after OpenSSH 10.7 will by default no longer take the first, `curve25519-sha256`, but still the second, `ecdh-sha2-nistp384`. A new library comes with an update of the panel (7.9) |
| A flaw is found in the SSH library | Somebody between the panel and the server could attack the panel | An update of the panel. The library has nothing to do before the server has proved itself, except for the first messages |
| A later Claude Code reads its login in scripts only when asked to (`--bare` is to become the default of `claude -p`) | `/usage` gives no numbers any more, on all computers | `check` says so. A new version of the reporter |
| A new version has a fault that its trial does not find | The panel works worse, or takes no more updates | Five crashes in a row bring the version before back. Before each release, `test_update.py --quick` on the same commit shows whether the next update still works. For all else there is the cable, which needs no key |
| The key for updates is lost | The panel takes no more updates over the page | A new key, and one flash over the cable (`tools/make_update.py`) |
| Same picture on screen all day | Faint image retention | Dim at night (U-8), and move the picture by a pixel every hour (6.1). Whether so little helps with this display is not known |
| Board package mismatch. The registry page pairs hardware V1.0 with package v1, while the latest release is v3 | Display or touch fails | Settled: package 3.0.1 runs on the board, and every package version uses the same pins and panel settings. The V1.0 note is out of date |

## 13. Decisions

### Made

| Decision | Reason |
|---|---|
| A dedicated panel, not a phone or desktop app | Look and see: no phone to open, no virtual screen to switch |
| One weekly tank per account | The plans that the panel was made for, Claude Ultra and ChatGPT Pro, have one weekly limit and no 5-hour limit |
| Color shows pace, not just level | A weekly limit that runs out early can mean days of waiting |
| OpenAI numbers come from Codex, not the billing API | The billing API covers pay-per-token accounts, not ChatGPT Pro |
| The reporter runs on Windows, macOS and Linux from v1 | People use all three, often side by side |
| Tanks show what is left, not what is used | Reads like a phone battery |
| Tapping a tank opens that account's details | Look first, then tap for the reason |
| Wi-Fi is set on the panel's own screen, not through a network that the panel opens | Fewer steps, and the phone never has to change networks |
| Claude numbers come from the status line and also from `/usage` | Claude Code is used inside VS Code. Its terminal runs the status line, its Claude panel does not. `/usage` covers every way of using Claude, gives Fable's limit, and shows when a limit was reset early |
| Accounts add themselves and are managed from a phone or computer | Nothing is hard-coded, and no login is typed into the panel |
| The panel hands out the reporter itself | Nothing has to be published, the internet is not needed, and the programs always match the panel. They fit into its flash: 7 MB for four systems |
| Reports from a workstation end at the reporter on the computer in front of the user, not at the panel | No error lines in the terminal, and the settings page stays out of reach for others on the workstation (4.4) |
| The panel calls the owner's server over SSH | It works from nearly every network, needs no computer near the panel, and the server's router needs no new open port. HTTPS would need an open port, a certificate and a web server that somebody looks after |
| The panel has no sign-in | Anthropic lets its users sign in to Claude Code, but no other program or device may offer that login [9]. So whoever adds an account signs in with Claude Code itself |
| A tank is labelled with the email address, on two lines | "Claude A" tells nobody which account that is. Two addresses can be nearly the same before the "@", so the whole address has to be there. It takes 25 px of the tanks' height, and the panel has to get the full address |
| A bar like the one on a phone, although time and date answer neither of the two questions | It says why tanks are gray, and a desk panel without a clock looks odd. It took only empty space: the tanks and all texts kept their size |
| An old number shows after 20 minutes that it is old, and is gray after an hour | With 60 minutes and 24 hours, an old number would pass for a new one. A server reports day and night, so a gray tank means that something is wrong |
| The panel says three days before a login on the server ends that it is time to sign in again | Otherwise the tank would just stop one day, perhaps on a journey |
| The panel remembers one Wi-Fi network | In another place, its password is typed again. A list of networks would be one more thing to look after |
| The light at night has three values, and there is none for the day | Two hours and a step from 1 to 10 are what a person can set by looking. Percent would promise a precision that the lamps do not have, and by day nobody has asked for less light |

### Still open

| # | Question | Assumed for now | Effect if different |
|---|---|---|---|
| 1 | Does the bar at the top also stay on the account details (6.3)? | No. They need the room, and close by themselves after 60 seconds | The details begin 46 px lower and have to get tighter |
| 2 | Does an update also need a finger on the panel (7.9)? | No. The signature is enough | One more screen, and a walk to the panel for each update |

## 14. References

1. What is the Ultra plan: <https://support.claude.com/en/articles/17728952-what-is-the-ultra-plan>
2. Claude Code status line, including `rate_limits`: <https://code.claude.com/docs/en/statusline>
3. About ChatGPT Pro tiers: <https://help.openai.com/en/articles/9793128-about-chatgpt-pro-tiers>
4. Codex app server, `account/rateLimits/read`: <https://learn.chatgpt.com/docs/app-server>
5. Status line outside the terminal (user reports, June and July 2026): VS Code panel <https://github.com/anthropics/claude-code/issues/77829>, desktop app <https://github.com/anthropics/claude-code/issues/65679>
6. Fable's weekly limit missing from the status line (user report, September 2026): <https://github.com/anthropics/claude-code/issues/91920>
7. Usage fields missing in some versions (user report): <https://github.com/anthropics/claude-code/issues/60612>
8. Claude Code CLI reference, `claude auth status`: <https://code.claude.com/docs/en/cli-reference>
9. Claude Code legal and compliance, "Authentication and credential use": <https://code.claude.com/docs/en/legal-and-compliance>
10. `clauth` source, single-use refresh tokens (community project): <https://docs.rs/crate/clauth/0.5.5/source/src/oauth.rs>
11. Setup-token rejected by the usage endpoint (user report): <https://github.com/anthropics/claude-code/issues/81015>
12. Waveshare board documentation: <https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-7B>
13. Waveshare board package: <https://components.espressif.com/components/waveshare/esp32_p4_wifi6_touch_lcd_7b>
14. How usage and length limits work, including the fixed weekly reset time: <https://support.claude.com/en/articles/11647753-how-do-usage-and-length-limits-work>
15. Claude Code authentication, "Log in with multiple accounts": <https://code.claude.com/docs/en/authentication>
16. Anthropic's Consumer Terms, "Use of our Services" (section 3) and "Termination" (section 12): <https://www.anthropic.com/legal/consumer-terms>
17. What "Sign in with Claude" can ask for: <https://platform.claude.com/docs/en/manage-claude/oauth-apps/sign-in-with-claude-scopes-tokens-and-claims>
18. "Sign in with ChatGPT" cannot read the limits (OpenAI's collaborator, 1 October 2026): <https://github.com/openai/sign-in-with-chatgpt-devkit/issues/3#issuecomment-5936080960>
19. libssh 0.12.2: <https://www.libssh.org/2026/07/28/libssh-0-12-2-security-release/>
20. libssh for ESP-IDF: <https://components.espressif.com/components/david-cermak/libssh>
21. OpenSSH, what a line in `authorized_keys` can allow: <https://man.openbsd.org/sshd#AUTHORIZED_KEYS_FILE_FORMAT>
22. A hotspot that uses 2.4 GHz ("Maximize Compatibility"): <https://support.apple.com/guide/platform-support/sup025284ac0>
