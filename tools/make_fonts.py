"""Makes the panel's fonts from Inter and Noto Sans Thai (PRD 6.6), as C files in firmware/main/fonts.

    make_fonts.py

The results are in Git, so this is needed only when a size or a character changes. It needs Node.js, and the internet
the first time. Everything that it downloads stays in firmware/build/fonts, which Git ignores.
"""
import concurrent.futures
import hashlib
import pathlib
import re
import shutil
import subprocess
import urllib.request
import zipfile

FIRMWARE = pathlib.Path(__file__).resolve().parent.parent / "firmware"
WORK, OUT = FIRMWARE / "build" / "fonts", FIRMWARE / "main" / "fonts"

INTER = ("https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip",
         "9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e")
THAI = ("https://github.com/notofonts/thai/releases/download/NotoSansThai-v2.002/NotoSansThai-v2.002.zip",
        "af889cc673fc714060ce5e4e088fbad32aa4c0571a19958efeaff128a22da485")
CONVERTER = "lv_font_conv@1.5.3"

ASCII = "0x20-0x7E"
LATIN = ASCII + ",0xA0-0xFF,0x2013,0x2014,0x2018,0x2019,0x201C,0x201D,0x2022,0x2026"
THAI_LETTERS = "0x0E01-0x0E3A,0x0E3F-0x0E5B"
# Name: size, weight, characters of Inter, is Thai needed? Montserrat has LVGL's symbols, in the two sizes that use them.
FONTS = {
    "20": (20, "Regular", LATIN, True, "lv_font_montserrat_20"),
    "22": (22, "Regular", ASCII, False, None),
    "24": (24, "Regular", LATIN, True, None),
    "24m": (24, "Medium", ASCII, False, None),
    "26": (26, "Regular", LATIN, True, None),
    "28": (28, "Regular", LATIN, True, "lv_font_montserrat_28"),
    "28m": (28, "Medium", LATIN, True, None),
    "32": (32, "Medium", LATIN, True, None),
    "36": (36, "Medium", ASCII, False, None),
    "42": (42, "Medium", ASCII, False, None),
    "44": (44, "Medium", "0x25", False, None),            # %
    "48": (48, "Medium", "0x25,0x30-0x39,0x2013", False, None),  # %, digits and a dash
    "104": (104, "Medium", "0x30-0x39,0x2013", False, None),
}


def fetch(source):
    url, checksum = source
    path = WORK / url.rsplit("/", 1)[1]
    if not path.exists():
        with urllib.request.urlopen(url, timeout=60) as answer:
            path.write_bytes(answer.read())
    if hashlib.sha256(path.read_bytes()).hexdigest() != checksum:
        raise SystemExit(f"{path} is not the file that this script knows")
    return zipfile.ZipFile(path)


def cut(text):
    """Adds ญ and ฐ without their lower part, as U+E080 and U+E081, for a vowel that stands there (firmware/main/thai.h).
    A letter's picture is stored row by row from the top, so the shorter ones use the same picture."""
    glyphs = re.findall(r"    \{\.bitmap_index = .*?\}", text)
    first = int(re.search(r"range_start = 3585, .*?glyph_id_start = (\d+)", text)[1])
    short = []
    for letter in "ญฐ":
        glyph = glyphs[first + ord(letter) - 3585]
        below = int(re.search(r"ofs_y = -(\d+)", glyph)[1])
        short.append(re.sub(r"box_h = (\d+)", lambda m: f"box_h = {int(m[1]) - below}", glyph).replace(f"ofs_y = -{below}", "ofs_y = 0"))
    text = text.replace(glyphs[-1], ",\n".join([glyphs[-1], *short]))
    text = re.sub(r"(kern_(?:left|right)_class_mapping\[\] =\n\{.*?)\n\};", r"\1,\n    0, 0\n};", text, flags=re.S)
    text = re.sub(r"(cmaps\[\] =\n\{.*?)\n\};", rf"\1,\n    {{\n        .range_start = {0xE080}, .range_length = 2, .glyph_id_start = {len(glyphs)},\n"
                  "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n    }\n};", text, flags=re.S)
    return re.sub(r"cmap_num = (\d+)", lambda m: f"cmap_num = {int(m[1]) + 1}", text)


def make(key):
    size, weight, letters, thai, symbols = FONTS[key]
    name = f"ui_font_{key}"
    command = ["node", str(WORK / "node_modules" / "lv_font_conv" / "lv_font_conv.js"), "--size", str(size), "--bpp", "4",
               "--format", "lvgl", "--no-compress", "--lv-include", "lvgl.h", "--lv-font-name", name, "-o", f"{name}.c",
               "--font", f"Inter-{weight}.ttf", "-r", letters]
    if thai:
        command += ["--font", f"NotoSansThai-{weight}.ttf", "-r", THAI_LETTERS]
    if symbols:
        command += ["--lv-fallback", symbols]
    subprocess.run(command, cwd=WORK, check=True)  # the file names above its table must be the same on every computer
    text = (WORK / f"{name}.c").read_text(encoding="utf-8")
    if thai:  # some of its marks have to move (firmware/main/thai.h)
        text = text.replace("#include \"lvgl.h\"\n#endif\n", "#include \"lvgl.h\"\n#endif\n#include \"../ui.h\"\n")
        text = cut(text.replace(".get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,", ".get_glyph_dsc = ui_thai_glyph,"))
    (OUT / f"{name}.c").write_text(text.rstrip() + "\n", encoding="utf-8", newline="\n")
    return f"{name}: {len(text) // 1024} kB"


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(exist_ok=True)
    with fetch(INTER) as inter, fetch(THAI) as thai:
        for weight in ("Regular", "Medium"):
            (WORK / f"Inter-{weight}.ttf").write_bytes(inter.read(f"extras/ttf/Inter-{weight}.ttf"))
            (WORK / f"NotoSansThai-{weight}.ttf").write_bytes(thai.read(f"NotoSansThai/unhinted/ttf/NotoSansThai-{weight}.ttf"))
        for archive, name, out in (inter, "LICENSE.txt", "LICENSE-Inter.txt"), (thai, "OFL.txt", "LICENSE-NotoSansThai.txt"):
            text = archive.read(name).decode("utf-8").replace("\r\n", "\n")
            (OUT / out).write_text(text, encoding="utf-8", newline="\n")
    if not (WORK / "node_modules" / "lv_font_conv").exists():
        subprocess.run([shutil.which("npm"), "install", CONVERTER, "--prefix", str(WORK), "--cache", str(WORK / "npm-cache"),
                        "--ignore-scripts", "--no-audit", "--no-fund"], cwd=WORK, check=True)
    with concurrent.futures.ThreadPoolExecutor() as pool:
        for line in pool.map(make, FONTS):
            print(line)


if __name__ == "__main__":
    main()
