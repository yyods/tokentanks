# Notices

The [MIT License](LICENSE) covers the source code, the tools, the documents and the pictures in this repository, except for
what is named here.

## The photo

The MIT License does not cover the photo `docs/images/panel-on-desk.jpg`. All rights reserved.

Copyright (c) 2026 yyods

## Fonts in this repository

`firmware/main/fonts/*.c` are made from two fonts, with `tools/make_fonts.py`. Both have the SIL Open Font License 1.1:

- Inter, copyright (c) 2016 The Inter Project Authors: `firmware/main/fonts/LICENSE-Inter.txt`
- Noto Sans Thai, copyright 2022 The Noto Project Authors: `firmware/main/fonts/LICENSE-NotoSansThai.txt`

The pictures of the panel in `docs/images/` show texts in these fonts.

## What the build needs besides

They are not in this repository. ESP-IDF comes with an installation of its own, which has its licenses. After the first build, the
others are in `firmware/managed_components`, each with its license:

| Package | License |
|---|---|
| ESP-IDF, with FreeRTOS, lwIP, mbedTLS and cJSON | Apache-2.0, and for its parts others such as MIT and BSD |
| `espressif/*`, and the board package of Waveshare | Apache-2.0, except for FreeType, libpng, zlib and `esp_new_jpeg`, which have their own |
| `lvgl/lvgl`, with the symbols of Font Awesome in its Montserrat fonts | MIT, and for the fonts SIL Open Font License 1.1 |
| `joltwallet/littlefs`, with littlefs itself | MIT, and BSD-3-Clause |
| `david-cermak/libssh`, which contains [libssh](https://www.libssh.org) | **LGPL-2.1** |

**If you pass on a built firmware, or a panel with it,** pass on the copyright notices and license texts of this project, of all
these packages, of the two fonts and of Go, and say that libssh is in it under the LGPL-2.1. libssh's license also gives the
other person rights: they must be able to get libssh's source, and to put a changed libssh into the firmware. A link to this
repository is not enough for that, because libssh is not in it. So pass on, together with the firmware, this repository in
exactly the version that you built, with your own changes but without the photo named above. Also pass on the folder
`firmware/managed_components` from your build, which has the source of libssh. Section 6 of the LGPL-2.1 names other ways, such as
a written offer. This repository contains no built firmware.

The reporter uses nothing but Go and its standard library (BSD-3-Clause).

## Time zones

The list in `firmware/main/page.html` is made from the time zone database of IANA, which is in the public domain.
