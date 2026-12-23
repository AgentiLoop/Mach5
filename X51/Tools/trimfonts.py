# Makes the fonts for web pages in X51/Files/System/Fonts from their originals in Google Fonts
# (https://github.com/google/fonts, folder ofl): without hints, and without what web pages in X51 do
# not need. Only for when they are to be made again; the results are checked in. All of them are
# under the SIL Open Font License but DejaVu (https://github.com/dejavu-fonts/dejavu-fonts), which has one
# of its own that asks for as little; both are in X51/Files/System/Licenses.
#
#   python3 trimfonts.py ORIGINALS X51/Files/System/Fonts       (needs fontTools)
import io, sys
from fontTools.ttLib import TTFont
from fontTools.subset import Subsetter, Options
from fontTools.varLib.instancer import instantiateVariableFont

source, target = sys.argv[1:3]
letters = [*range(0x20, 0x530), *range(0x591, 0x5F5), *range(0xFB1D, 0xFB50), *range(0x1E00, 0x2000), *range(0x2000, 0x2C00), *range(0xA720, 0xA800), *range(0xFB00, 0xFB07), 0xFFFD]

def small(codec, rows):
    found = set()
    for first in rows:
        for second in range(0x40, 0xFF):
            try: found |= {ord(letter) for letter in bytes([first, second]).decode(codec)}
            except (UnicodeDecodeError, TypeError): pass
    return found

chinese = small("gb2312", range(0xA1, 0xF8)) | small("big5", range(0xA1, 0xC7)) | small("shift_jis", range(0x81, 0x99))
chinese |= {*range(0x2000, 0x2700), *range(0x3000, 0x3400), *range(0xFF00, 0xFFF0)}

def trim(name, original, characters, limits=None, features=("kern", "mark")):
    font = TTFont(f"{source}/{original}")
    if limits:
        written = io.BytesIO()
        instantiateVariableFont(font, limits).save(written)
        font = TTFont(written)
    options = Options(hinting=False, layout_features=list(features), name_IDs=[0, 1, 2, 3, 4, 5, 6, 13, 14], notdef_outline=True, drop_tables=["SVG ", "DSIG", "vhea", "vmtx", "STAT", "MVAR", "meta"])
    trimmer = Subsetter(options)
    trimmer.populate(unicodes=characters)
    trimmer.subset(font)
    font.save(f"{target}/{name}.ttf")

for italic in ("", "Italic"):
    trim("Arimo" + italic, f"Arimo{italic}.ttf", letters)
    trim("Inter" + italic, f"Inter{italic}.ttf", letters, {"opsz": 24})
    trim("Gelasio" + italic, "Gelasio" + ("-Italic" if italic else "") + ".ttf", letters)
for face in ("Regular", "Bold", "Italic", "BoldItalic"):
    for family in ("Tinos", "Cousine"): trim(family + face.replace("Regular", ""), f"{family}-{face}.ttf", letters)
trim("DejaVu", "DejaVuSans.ttf", letters)
trim("DejaVuBold", "DejaVuSans-Bold.ttf", letters)
trim("DejaVuMono", "DejaVuSansMono.ttf", letters)
trim("DejaVuMonoBold", "DejaVuSansMono-Bold.ttf", letters)
trim("NotoArabic", "Arabic.ttf", [*range(0x600, 0x700), *range(0x750, 0x780), *range(0x8A0, 0x900), *range(0xFB50, 0xFF00)], {"wdth": 100}, ("mark",))
trim("NotoChinese", "SC.ttf", sorted(chinese), {"wght": 400}, ())
emoji = TTFont(f"{source}/Emoji.ttf")
for table in ("SVG ", "vhea", "vmtx"): del emoji[table]       # the drawings are in it a second time
emoji.save(f"{target}/NotoEmoji.ttf")
