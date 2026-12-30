# The board: facts, versions and known faults

Collected in December 2026, while the panel was built. "Measured" means read from the one board on which it was built. Everything else has a source.

## The board

| | |
|---|---|
| Model | Waveshare ESP32-P4-WIFI6-Touch-LCD-7B |
| Port | The "USB TO UART" connector (CH343). Resets and enters download mode by itself |
| Chip (measured) | ESP32-P4 revision **v3.2**, 400 MHz, secure boot and flash encryption off |
| Memory (measured) | 32 MB flash (GigaDevice), 32 MB PSRAM at 200 MHz, memory test passes |

## Versions to use

This exact set is tested on the board. An older chip than v3.1 needs other settings, and nobody has tried that.

| Part | Version |
|---|---|
| ESP-IDF | 5.5.5 |
| `waveshare/esp32_p4_wifi6_touch_lcd_7b` (board package) | 3.0.1 |
| `espressif/esp_lvgl_adapter` | 0.6.4 |
| `lvgl/lvgl` | 9.5.0 |
| `espressif/esp_hosted` / `espressif/esp_wifi_remote` | 1.4.7 / 1.2.5 |
| `joltwallet/littlefs`, for the readings | 1.23.4 |
| `espressif/mdns`, for the name `tokentanks.local` | 1.16.1 |
| `david-cermak/libssh`, for the connection to the server (PRD 7.10), with `espressif/sock_utils` | 0.12.2, with 0.2.2. Newer ones of `sock_utils` have another licence |
| Chip revision setting | minimum v3.1 (`CONFIG_ESP32P4_REV_MIN_301=y`), which gives 301 to 399 |

Why not something else:

- **Waveshare's FAQ says 5.5.1 to 5.5.4.** It is out of date. Waveshare's own factory firmware for this board was built with 5.5.5 in September 2026. ESP-IDF 5.5.1 cannot run on a v3.2 chip, and 5.5.2 targets older chips by default.
- **Package 3.0.2** has the same C code as 3.0.1 but pulls in a newer display adapter (0.8.0 or later). No run of it on this board model was found (December 2026).
- **"V1.0 pairs with package v1"** is leftover text. All nine package versions use identical pins, panel timing and startup commands. Package 1.0.0 to 1.0.3 would stop with an error on a v3.x chip.
- **ESP-IDF 6.1** has a boot crash reported on this board model with a v3.2 chip.

If there are boot, picture or SDIO faults, try ESP-IDF 5.5.7 with the same packages first.

## Pins and parts

| Part | Details |
|---|---|
| Panel | EK79007, 1024 × 600, 2 lanes at 1000 Mbit/s, reset GPIO 33 |
| Backlight | GPIO 32, PWM, inverted. Only `light.c` sets it. See "The light" |
| Touch | GT911 on I2C (SDA 7, SCL 8), polled |
| Wi-Fi (ESP32-C6) | SDIO: CLK 18, CMD 19, D0 to D3 on 14 to 17, 40 MHz. Reset GPIO 54 |
| Partition table | At `0x9000`. The bootloader does not fit below the usual `0x8000` |
| Flash (`firmware/partitions.csv`) | Settings and accounts (`nvs`), two places of 3 MB for the firmware, 8 MB for the readings (`history`), and two places for the reporters that the panel hands out: `programs` belongs to `ota_0`, `programs_1` to `ota_1`. The load test writes to the last 512 kB of `programs_1`, which is larger than the reporters may be. Programs must end below 16 MB, and above that nothing can be mapped into memory |

Touch comes out rotated 180° with the package defaults. Set `mirror_x` and `mirror_y` to 0. Measured with that: all five test squares hit, at most 18 px from their centers, and 15 px in a second test. A dot on the screen followed the finger along all edges. Measured only up to 64 px from the left edge, 60 px from the right, 85 px from the top and 31 px from the bottom.

The touch chip shares the reset line of the display. After the display has been started again (`repair`), touch still works. Tried with a finger.

A task of its own reads the touch chip every 10 ms and queues what happens. LVGL looks only between two redraws, and it missed taps when somebody typed fast. Now it gets everything that has happened since its last look. The chip itself is set to one report every 10 ms (read from it: register `0x8056` is 5). `follow.h` counts on that when it tells a fast swipe from a second finger.

The C6's software version cannot be read. The C6 does not answer that question, so its software is older than 1.0.2, where the answer was added. The main chip's side is `esp_hosted` 1.4.7. The two work together. The panel no longer asks, because each try delayed the start by 5 seconds.

## Known faults with this set

1. **Picture shifted sideways.** With an earlier program on this board, the whole picture once moved about 190 px to the side, wrapped around, and stayed that way until a reset. That was with Wi-Fi traffic and without flash writes. Cause unknown. A screenshot from the board cannot show this fault, because it reads the memory, not the glass. See "What the display tests showed".
2. **Wi-Fi stops while still connected.** With the same program, this board once kept its IP address, but almost no traffic passed until a reset (2 of 17 connection attempts). So `network.c` pings the router every 15 seconds. Tried with `board.py cmd deaf on`: the panel noticed after 48 seconds and was connected again 6 seconds later. Because the fault stayed, it restarted 3 minutes after the first alarm, and 10 seconds later it was online. If the fault stays even then, the count of U-7 begins again with that restart: the tanks turn gray after about 13 minutes instead of 10. While the fault lasts, the panel restarts once an hour if it still gets an address after each restart. After the first restart the tanks can have their colors again, but only until the last report is an hour old. After the later ones they are gray at once (all simulated, not tried on the board). **Some routers never answer a ping.** There, the calls to the owner's server show the fault: three in a row, and not even the name service answers. Then the panel connects again. If it gets no address any more, it restarts 6 to 9 minutes after the fault began. If it gets one, perhaps only the internet is away, so it restarts after an hour, and then once an hour at most. All is well again with the first message from the server, or, if that one is off, when the name service has told a name after each of five failed calls in a row (`test_network.c`, not tried on the board). For that, the panel sends a question of its own for `pool.ntp.org`. `getaddrinfo()` would tell an answer that lwIP has kept, which proves nothing. And never call `dns_clear_cache()`: if the clock is just waiting for a name, it can wait forever, because lwIP then forgets its next question, too (read in `dns.c` and `sntp.c` of ESP-IDF 5.5.5). Without a server, nothing notices the fault in such a network. **Others answer only some pings.** While the server's messages arrive, at least one a minute, lost pings do not count, and with a server that is off, those five names do the same. Before that repair, a router that lost half of them made the healthy panel restart within an hour. What is left: without a server, or with one that is off while the internet breaks off now and then, such a router can still make a healthy panel restart, once an hour at most (all simulated).
3. **Reading Wi-Fi scan results one at a time** times out on this C6. Read them all at once.

4. **A silent C6 crashes the panel.** Tried with `board.py cmd mute`, which holds the C6 in reset: ESP-Hosted stops the program within 3 seconds of every start. After three such starts, `network.c` goes on without Wi-Fi and says so on the screen, until the power is switched off and on. The same test showed that GPIO 54 really resets the C6, so a restart of the panel also restarts the C6.
5. **Weak random numbers.** The main chip has no radio, so `esp_random()` is not random enough for a PIN or a device key. Call `bootloader_random_enable()` first.
6. **The USB connector can fall silent.** Once, after three days of flashing and tests, the computer heard nothing from the board any more, not even the chip's own start message. The panel ran, answered over Wi-Fi, and still heard commands over USB. Only what it said got lost, so it could not be flashed. esptool then leaves the chip in its loader, and the panel stays dark until `board.py programs` restarts it. Unplugging the cable for 5 seconds repaired it.
7. **Wi-Fi ends the program when internal memory runs out.** `esp_hosted` 1.4.7 kept each packet, however small, in 1,664 bytes of internal memory and gave nothing back. When it got none, it stopped the program, and the panel was offline for 13 seconds. Six quick connections at a time were enough, and so was the first computer that fetched its program. Now the packets are in PSRAM (`packet_memory.h`), and so is most of what the network stack needs (`app_main.c`). Espressif knows the fault. Its newer versions have a setting for the same repair, but nobody has shown that they work with a C6 as old as this one.
8. **A planned restart could crash on its way down.** `esp_restart()` resets the other core wherever it is. If that core was in the middle of a cache operation, the next write to the cache's registers ended the program ("Store access fault" in `Cache_WriteBack_All`). The panel then started as after a crash, without knowing the time. In normal use, 1 of 12 planned restarts ended that way. With both cores working on the cache on purpose, it was 13 of 20. Now a task of the highest rank takes the other core first and lets nothing else in: 0 of 44. Since the repair of fault 10, a planned restart does not even get to that part of `esp_restart()`. What did not help: `esp_ipc_isr_stall_other_cpu()` stops the other core in the middle of a lock that the restart needs, and a restart that always runs on core 0 still crashed 3 of 20 times. While core 0 is held, `vTaskDelay()` never ends, because core 0 counts the time for both, and after 0.8 seconds the interrupt watchdog ends the program.
9. **A restart in the first 3 seconds after a start crashed ESP-Hosted**, 12 of 12 times: it tells the C6 to stop, but the C6 does not listen yet, and then the message's memory is given back twice. So `network_restart_panel()` leaves that message out then, as ESP-Hosted's own restart does (0 of 12). Planned restarts go through this function.
10. **A restart by the program could silence the Wi-Fi chip until the power was cut.** `esp_restart()` resets the two cores, but not the bus between the memory and the card controller, which has the C6 on its other side. If a packet is under way at that moment, the bus stays stuck. From then on commands reach the C6, but no data comes back: "failed to get CIS data" in the log, and `SDMMC.idsts` is 0x4000. It happened twice among a few hundred restarts. Neither a reset of the C6 nor another `esp_restart()` helped (more than 20 tries), only a reset of the whole main chip, by software (5 of 5) or over the reset line (3 of 3). At the worst moment on purpose, in the middle of heavy traffic, 5 of 11 restarts ended that way. Espressif knows the fault and is working on a repair in ESP-IDF ([esp-hosted issue 240](https://github.com/espressif/esp-hosted-mcu/issues/240)). Now every planned restart ends in `reset_chip()` (`app_main.c`). It takes the other core, waits until the last packet has ended (about 50 µs), and resets the whole chip by software: 0 of 25 at the same moment. The clock and the RTC memory survive that. A crash still resets only the cores, but by then the last packet has long ended.
    If the C6 is silent all the same, ESP-Hosted resets it every 11 seconds and never begins the connection anew. Only after 19 minutes would it give up. So `network.c` restarts the panel after 15 seconds; normally the C6 is ready after 6. `board.py cmd "mute once"` causes that on purpose: online after 26 to 30 seconds, 3 of 3 times. It has only about 15 ms for that, between the end of the driver's setup and the moment in which the C6 introduces itself. In about 1 of 20 starts it comes too early, and then the driver stops the program, as in fault 4. If it fails at three starts in a row, the panel stays without Wi-Fi, as in fault 4. But if the C6 had answered and then the program crashed, the program is to blame: then `network.c` waits for the fifth crash, after which `update.c` goes back to the version before. A new version on trial is forgiven up to three silent starts (`before_restart()` in `update.c`), and they do not count here either.
11. **The chip's AES unit can write over memory beside its own** on revision 3.x, users report (issue 19580 of ESP-IDF). Espressif has not confirmed it. So the unit is off (`CONFIG_MBEDTLS_HARDWARE_AES=n`), and the crypto library computes by itself. The unit for checking signatures is off as well (`CONFIG_MBEDTLS_HARDWARE_ECDSA_VERIFY=n`): in 5.5.5, its restart disturbs a checksum that the other core is just computing. Never seen here.
12. **A store can get lost** (the same issue, second part, not confirmed either). While one core stops the cache for a write to flash, a store by an interrupt of the other core to PSRAM can vanish. One user saw it once in 12.5 hours, as a crash in `spinlock_acquire`, and repaired it by stopping the other core meanwhile. This panel writes to flash once a minute and has everything in PSRAM, so it could happen here. Never seen here either, and nothing is changed for it. If the panel ever crashes like that, look there first.

## What the Wi-Fi tests showed

Measured with one ordinary router (WPA2, −12 to −16 dBm at the panel). Never tried: WPA3, a router that gives no address, and a network that cannot be saved.

| Test | Result |
|---|---|
| Start until online | 10 to 13 seconds in 24 starts. Internet time follows up to 8 seconds later. A start that takes much longer: known fault 10 |
| Connection dropped (`drop`) | Online again after 7 seconds, 4.5 of them waiting for the address |
| Wrong password | Reason 15 after 6 seconds. The panel tries twice, says so after 14 seconds, and is back on the saved network 5 seconds later |
| Name that does not exist | Reason 201 after 2.4 seconds, message after 8 seconds, back 5 to 7 seconds later |
| `tools\test_wifi_screen.py`, also with `stress on` | All right: 95 characters, up to 16 keys per second with overlapping fingers, double taps, 12 seconds of wild tapping |
| Data to the panel while it redraws and writes to flash | 5.1 Mbit/s for 60 seconds, no late pictures, 100 kB of internal memory free. Somebody watched: the picture stood still |

What the reasons in the log mean (read in the driver's code): 15, 202 (WPA3) and 204 mostly a wrong password, but a weak signal can end the same way. 201: no such name. 210: a password is missing, or there should be none. 211: only WEP or WPA. 5: the router is full. 2, 4, 200: the radio. After its own disconnect, the C6 can report 8, 202, 203, or nothing at all.

A disconnect also cuts off a running search. The C6 reports that within 0.1 seconds as the end of the search, with a status other than 0.

## What the display tests showed

Measured with a test program, while it redrew the picture and wrote to flash all the time.

| Test | Result |
|---|---|
| Load test, 274 flash writes, `CONFIG_LCD_DSI_ISR_CACHE_SAFE` off | 525 pictures late, longest gap in the data 32.5 ms |
| The same with it on (now the default) | 0 pictures late, longest gap 0.5 ms of 1.04 ms allowed |
| Data held back 300 times at random moments, for 0.02 to 40 ms | The display ran out of pixels 207 times and was in step again every time |
| Display started again 40 times, half with 48 and half with 52 MHz | The same position every time. A start takes about 0.65 s |

After late data, the part up to the display bridge is in step again: the position that `display.c` measures (4108 px) has never moved. It cannot see a shift behind the bridge. So somebody looked: after 300 more times of held-back data (355 pictures late) and a new start of the display, the edges were in place and the picture was calm. But not between the two, so it is open whether late data causes the lasting shift. On another board of this model, a flash write was enough while `CONFIG_LCD_DSI_ISR_CACHE_SAFE` was off (issue 23).

## What the report tests showed

Measured with `tools\test_reports.py` and with real reports.

| Test | Result |
|---|---|
| From sending a report to the panel's answer, on the same network | 16 to 20 ms, at most 70 ms while the panel redraws and writes to flash all the time. The tank follows within 0.2 s |
| From a reply in Claude Code to the panel's answer | 0.7 to 0.9 s on a laptop. Over SSH 1.1 s, fed by hand |
| Through `ssh -R` | 0.2 s as a rule, now and then more than 1 s, once more than 2 s. That is the SSH connection: requests that ended on the laptop had the same delays |
| Four pings a second for 3 minutes, with the radio's usual power saving | 129 of 719 lost, in phases of up to a minute. Half of the answers took more than 58 ms. The router lost none at the same time |
| The same with it off (now the default, `esp_wifi_set_ps`) | 1 of 713 lost. Half of the answers took less than 3 ms |
| Six computers that ask 4 times a second, all in the same millisecond | With the web server's usual queue of 5, the sixth had to try again after 1 or 3 s. With 12 (`backlog_conn`), 966 of 966 were answered within 0.6 s |
| Ten connections that say nothing | Hold up nobody |
| A computer that stops in the middle of a report | Holds up the others for a second at most |
| From a reset to the home screen with the last known values | 1.5 s. Gray at first, in their colors after 11 to 17 s, when internet time is there |
| `crash` | The same, 0.7 s later |
| No network, made up with `fake 201` and `drop` | The tanks keep their colors for 10 minutes, then turn gray, and get their colors back when the network returns. After a long failure, the panel tries about once a minute |
| No network for the radio either, made up with `fake away` and `drop` | From a running connection, 110 s: 7 attempts failed, and the radio of the C6 was restarted twice. Right after a start, 310 s: 9 attempts and 3 restarts. The panel was online again by itself 58 and 43 s after the network came back, because it tries about once a minute. Free memory while connected: 123 kB before, 122 kB after |
| 45 s of reports while the panel redraws and writes to flash (505 writes) | No picture late, 105 kB of internal memory free |

## What many connections and downloads showed

Measured with `tools\test_settings.py` and small scripts, over Wi-Fi.

| Test | Result |
|---|---|
| Six quick connections at a time, before the repair | A crash after 0.8 s and 118 answers |
| The same now | 186 answers a second, as a rule within 50 ms |
| Twelve at a time, half of them for the page, while somebody downloads a program | 90 answers a second. The download runs at 0.8 to 0.9 MB/s |
| A program for a computer (4.1 to 4.6 MB) | 3.6 to 4.1 s. All four at once: 15.5 s. Reports and the page then take at most 61 ms. No picture was late |
| Twelve connections at a time, downloads, 12 flash writes a second and redraws all the time, together | No crash, no picture late, no request for memory failed. The memory for DMA was down to 14 kB, and with the details open to 0.5 kB |
| All memory for DMA taken away on purpose, then twelve connections at a time and a download, or connections and flash writes | Everything goes on, only slower: the details open after 2.2 s instead of 0.1 |
| The display started again six times (`repair`) during flash writes, redraws and six connections at a time | No crash, the picture in the same place each time |
| A computer that sends or reads very slowly | The panel ends it after 1.2 s (sending) or 2.9 s (reading). Until then, the others wait |

## What the details tests showed

Measured with `tools\test_details.py`.

| Test | Result |
|---|---|
| From lifting the finger to the finished picture of the details | 99 to 134 ms in 10 runs, and up to 17 ms more until it is on the glass. Faster from one account to another |
| Internal memory that is free, before and after opening the details 20 times | The same, about 97 kB. While they are open: 76 kB instead of 99 |
| Stack that a task has never used, after all of these tests (`status` prints it) | LVGL's task had 2.2 kB left of the usual 8. So it now has 12 kB, and 6.3 left. All others have 3 kB or more |
| A screenshot over the serial port, at 2 Mbaud | 1.2 s |

## The light

Read in Waveshare's schematic for the 7B and in the data sheet of its lamp driver (AP3032), and computed from both. Nothing of it was measured on the board.

- The driver is always switched on. GPIO 32 only lowers its current, through a filter (R87, C93, R85). So the lamps do not flicker with the PWM, and they get no light at all below a certain power.
- That first power is about 14 of 1023 with the values in the schematic. It differs from board to board, because the parts have tolerances. If all errors add up in the bad direction, it is 119 with resistors of 1%, and 154 with 5%. So steps 1 to 5 in `light.c` (22 to 90) may give no light on some boards. Step 6 (142) is lit on any board with 1% parts, but not on every board with 5% parts, and has about 13% of the light on a usual one. On other boards, the lamps may never go out completely: at a power of 0, up to 9% of the light can be left with 1% parts.
- From the reset until `display_start()`, nothing drives GPIO 32. Then the lamps get nearly their full current. So any start at night may light up the room for a moment, also a planned one, because that resets the whole chip (known fault 10). Nobody has looked yet.
- The package's function for the brightness knows only whole percents and writes a log line each time. So `light.c` sets the PWM itself, always from under its mutex: ESP-IDF does not allow two tasks to do that at the same time (`ledc.h`).

## Good to know for new code

- **Colors.** The display shows 65,536 colors. LVGL cuts off what does not fit, which turns dark grays green. The colors in `ui.h` are the nearest ones that keep the tint (compared in Oklab), so use those.
- **Text.** LVGL and browsers disagree about the height of a line. Place text by its baseline, as `home_screen.c` does. LVGL leaves out the letter spacing after the last letter. Labels that shorten a text with dots need a fixed height of one line.
- **Fingers.** LVGL's `lv_indev_get_press_moved()` notices only fast movements. A slow swipe looks like a tap. So `home_screen.c` compares the place itself.
- **Web server.** It has one task and never closes a silent connection by itself. Each report makes six events in the queue that Wi-Fi uses too. An unread body would make many more, so read it first. The two servers and ping together can take 16 of the 20 sockets, in a debug build 18. Both servers' tasks are called "httpd".
- **Internal memory.** `status` shows it, and says DENIED when somebody asked for memory in vain. Of the 101 kB that are free inside, hardware can use only 63 (DMA). Small requests take that part first, and `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL` keeps nothing free, whatever its help text says.
  - The way to the server left only 6 kB of it. Since then, 56 kB of this project's own variables are in the PSRAM (`main/linker.lf`). `test_server.py` and `test_settings.py` fail when this memory gets short. ESP-IDF 5.5.5 does not do the same for lwIP on this chip, whatever the help text of `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` says: the rule for it comes with the driver for a chip's own Wi-Fi, and a rule that is not there is ignored without a word.
  - Once the display runs, ordinary requests of more than 1 kB go to PSRAM. Never set that limit in `sdkconfig.defaults`: the display's adapter gets its own memory with an ordinary request, and its interrupt reads it while flash is written. At that moment, nobody can read the PSRAM.
  - Leave `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` off. It also changes the buffers and the window that the C6 gets told.
  - A task that touches flash needs a stack that can be read meanwhile. In the chip's fast 8 kB (SPM), its first access ends the program. So give it `MALLOC_CAP_DMA`, or more than 8 kB.
- **lwIP's own checks are off** (`CONFIG_LWIP_ESP_LWIP_ASSERT=n`). They end the program, and a device in the home network could cause that on purpose, by taking no data at the right moment. Two such conversations were replayed on a computer with ESP-IDF's own lwIP: with the checks it stops, without them it goes on. Ordinary devices never got there in 1.8 million connections.
- **Saving.** A save stops both cores for a few milliseconds, every fourth one for about 35 (computed). The flash is made for 100,000 erases per sector. With one save a minute, that takes 14 years. ESP-IDF 5.5.5 can lose what is saved under a key if the power fails in one very short moment of a save. Espressif repaired that on 2026-12-22, but no release has it yet. So whatever the user types needs a key of its own that is only written when it changes.
- **Readings** (`history.c`, LittleFS). Tried on a computer with 250,000 simulated power cuts: each append is there completely or not at all. But a new file can exist and be empty. An append erases about one block of 4 kB. Both cores stand still for 30 ms each time, at most 400 (data sheet). At 25 appends an hour, the flash lasts for centuries, because the work moves over all 8 MB. The mounted partition takes 1.5 kB of internal memory, an open file 4.9 kB.
  - Only `fclose` says whether something was saved. Never open a file with "w": that empties it at once.
  - After any error, mount again. All file calls come from the task that saves (`accounts.c`).
  - LittleFS would begin anew, without any readings, after a single failed read. So the panel lets it do that only if there never was a file system, or at the third start in a row that cannot mount it (`history_missed` in NVS). Until then it goes on without the old readings.
  - Keep `CONFIG_LITTLEFS_USE_MTIME` off, because it hides errors. Keep `CONFIG_LITTLEFS_MMAP_PARTITION` off.
  - Never call `littlefs_create_partition_image()` in a CMake file. It installs Python packages.
  - If the partition ever moves, erase its first two blocks. Otherwise old data there can look like a file system. Blocks that are not in use yet still hold what an earlier program left there.
- **Updates** (`update.c`, PRD 7.9). What a later version has to keep, so that a trial cannot harm anything and the version before can come back:
  - The bootloader, the partition table and the C6's software change only over the cable. An update must not come from an older ESP-IDF than the last cable flash (ESP-IDF, `bootloader.rst`).
  - As long as `update_on_trial()` says so, nothing of the owner's may be saved, erased or formatted, except a Wi-Fi that somebody chooses on the panel: the version before needs that one, too. A new part that saves something has to ask, and to say so to whoever wants to change something.
  - What is saved in another form gets a new key, and the old one stays. `note_t` in `update.c`, the disk version of LittleFS and the form of NVS never change without the cable.
  - `kept` in `network.c` and in `update.c` can come from the other version. Another form needs another `MARK`.
  - Flash with `flash`, never with `app-flash`: that one leaves the boot entries alone, and they may point to the other slot. `board.py programs` asks these entries which slot runs, and writes the reporters of that one.
  - Measured with 9.4 MB: sent in 16 seconds, written at 12.6 blocks of 4 kB a second. In all 4 minutes and 39 seconds, or 2 minutes and 14 seconds if only the firmware is new. With 9.9 MB, all of it new, as on a board that was just flashed over USB: 4 minutes and 12 seconds until the new version starts, 5 minutes and 15 seconds until it is accepted. With six connections that ask without a pause: 5 minutes, no late picture (longest stop 593 of 1,040 µs), at the lowest 16 kB of memory for DMA. `install()` runs in the task that saves, so it saves after each block. 3,508 of that task's 8,192 bytes of stack were never used then.
- **SSH** (`line.c`, `link.c`, PRD 7.10). The library works on a socket that `link.c` has opened, and never waits by itself.
  - Before each connection, `link.c` switches on the source of real random numbers for a moment and calls `line_init()`, which feeds them to the library.
  - It gives up before it begins if there is no home folder ("Couldn't apply options"), because it makes the names of a user's files. So `line_init()` gives it a name for one. Computers have a home folder, so only the board showed that.
  - Its memory comes from the PSRAM (`ssh_memory.h`), and so does the stack of the task, of which it takes 18 kB. So that task must never touch flash or NVS: the `keeper` saves the panel's key and the server.
  - The library works without the chip's units for AES and for checking signatures, which are off (`sdkconfig.defaults`, known fault 11).
  - `ssh_init()` that has failed once stays failed. An open socket belongs to the library only after its connect.
- **Chart.** `chart.c` draws it into a picture of its own in PSRAM (400 kB), once for each change. LVGL only copies it. So the time does not depend on the number of readings, and lines have smooth joints. Call it in LVGL's task or with the display locked, but never while LVGL draws.
- **Restarts.** Always `network_restart_panel()`, or `esp_restart()` when the Wi-Fi is to blame. Both end in `reset_chip()` (`app_main.c`, known faults 8 to 10). Never `esp_restart_noos()` or a reset of the cores alone.
- **Clock.** It survives a planned restart. After a crash it goes on but can be wrong by minutes, so the panel sets it to 0 and waits for internet time.

## Settings that write permanent bits

The hook in `.claude/settings.json` cannot see these, because the firmware itself does the writing. They are off by default and must stay off. `firmware/permanent_bits.cmake` stops the build when one of them is on:

`SECURE_BOOT`, `SECURE_FLASH_ENC_ENABLED`, `SECURE_DISABLE_ROM_DL_MODE`, `SECURE_ENABLE_SECURE_ROM_DL_MODE`, `NVS_ENCRYPTION`, `NVS_SEC_KEY_PROTECT_USING_HMAC`, `BOOTLOADER_APP_ANTI_ROLLBACK`, `BOOTLOADER_ANTI_ROLLBACK_ENABLE`, `ESP_CRYPTO_FORCE_ECC_CONSTANT_TIME_POINT_MUL`, `BOOT_ROM_LOG_ALWAYS_OFF`, `BOOT_ROM_LOG_ON_GPIO_HIGH`, `BOOT_ROM_LOG_ON_GPIO_LOW`.

Plain `BOOTLOADER_APP_ROLLBACK_ENABLE` (needed for M-5) is safe: it only writes ordinary flash.

## Backup

`python tools\backup_flash.py COM5 backup\factory.bin` saves all 32 MB of the main chip, and compares them with the chip's own checksums (about 6 minutes). It only reads. Do this before the first flash: the backup has the factory firmware. Keep it private, because it may hold Wi-Fi details. To bring it back (not tried yet), with ESP-IDF's Python: `python -m esptool --port COM5 --baud 921600 write_flash 0x0 backup\factory.bin`.

## Sources

- Waveshare FAQ: <https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-7B/FAQ>
- Waveshare examples: <https://github.com/waveshareteam/ESP32-P4-WIFI6-Touch-LCD-7B>, shifted picture: issue 23
- Board package: <https://components.espressif.com/components/waveshare/esp32_p4_wifi6_touch_lcd_7b>
- ESP-IDF 6.1 boot crash: <https://github.com/espressif/esp-idf/issues/19369>
- Chip revisions per version: `components/esp_hw_support/port/esp32p4/Kconfig.hw_support` at each ESP-IDF tag
- The chip's AES unit spoils memory, and stores that get lost: <https://github.com/espressif/esp-idf/issues/19580>
- The Wi-Fi driver and internal memory: <https://github.com/espressif/esp-hosted-mcu/issues/144>, Espressif's setting for it: issue 243
- Lost data in NVS, repaired: <https://github.com/espressif/esp-idf/commit/e4cd1639f8ee152b3bc136151d405290765534e1>
- Flash chip GD25Q256E, 100,000 erases: <https://download.gigadevice.com/Datasheet/DS-00526-GD25Q256E-Rev1.3.pdf>
