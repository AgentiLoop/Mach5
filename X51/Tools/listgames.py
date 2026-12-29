#!/usr/bin/env python3
# Writes X51/Arcade/Games from the drivers of MAME (BSD-3-Clause), which know what is in the chips of
# most games: `listgames.py FOLDER > X51/Arcade/Games`, where the folder has MAME's pacman.cpp,
# galaxian.cpp, wc90.cpp and 20pacgal.cpp. Only facts are taken: names, checksums, places, switches. Games whose
# boards differ from those in X51/Arcade are left out.
import re, sys

BOARDS = {
    ("pacman.cpp", "pacman"): "pacman", ("pacman.cpp", "woodpek"): "pacman32k", ("pacman.cpp", "piranha"): "piranha",
    ("galaxian.cpp", "galaxian"): "galaxian", ("galaxian.cpp", "pacmanbl"): "galaxian", ("wc90.cpp", "pac90"): "worldcup",
    ("20pacgal.cpp", "_20pacgal"): "anniversary", ("20pacgal.cpp", "_25pacman"): "anniversaryflash",
}
PLAYED_HERE = ["25pacman"]      # though not in MAME
# The board of 25pacman has the sprites' colors and the voices' waves. Pac-Man's are in its program too, Galaga's in the one
# before it, and so are the four colors of the ship in the menu, which Pac-Man's do not have.
MORE_CHIPS = {"25pacman": ["chip sprites 0000 0080 55b0076e pacman25ver3.u1 13e00", "chip sprites 0070 0004 99a52784 pacman_25th_rev2.0.u13 17e24", "chip sprites 0080 0080 99a52784 pacman_25th_rev2.0.u13 17e00",
                           "chip sound 0000 0100 55b0076e pacman25ver3.u1 13d00", "chip sound 0100 0100 99a52784 pacman_25th_rev2.0.u13 17d00"]}
CIPHERS = {
    "pacman.cpp": {"empty_init": "none", "init_eyes": "eyes"}, "wc90.cpp": {"empty_init": "none"},
    "galaxian.cpp": {"init_galaxian": "none", "init_nolock": "none", "init_pacmanbl": "none", "init_ghostmun": "none", "init_crazym": "crazy"},
    "20pacgal.cpp": {"init_25pacman": "none"},
}
REGIONS = {
    "pacman.cpp": {"maincpu": ("program", 0), "gfx1": ("tiles", 0), "proms": ("colors", 0), "namco": ("sound", 0)},
    "galaxian.cpp": {"maincpu": ("program", 0), "gfx1": ("tiles", 0), "gfx2": ("tiles2", 0), "proms": ("colors", 0)},
    "wc90.cpp": {"maincpu": ("program", 0), "sub": ("program2", 0), "audiocpu": ("program3", 0), "chars": ("tiles", 0), "tiles1_2": ("tiles2", 0),
                 "tiles3_4": ("tiles2", 0x40000), "sprites": ("sprites", 0), "ymsnd": ("sound", 0)},
    "20pacgal.cpp": {"maincpu": ("program", 0), "flash": ("program", 0), "proms": ("colors", 0)},
}
SIZES = {"pacman": {"program": 0xC000, "tiles": 0x2000, "colors": 0x120, "sound": 0x200}, "galaxian": {"program": 0x4000, "tiles": 0x1000, "tiles2": 0x1000, "colors": 0x20},
         "crazymazey": {"program": 0x4000, "tiles": 0x2000, "tiles2": 0x1000, "colors": 0x20}}
SIZES["pacman32k"] = SIZES["piranha"] = SIZES["pacman"]
# In what order a board asks for its ports.
PORTS = {"pacman.cpp": ["IN0", "IN1", "DSW1", "DSW2"], "galaxian.cpp": ["IN0", "IN1", "IN2"], "wc90.cpp": ["P1", "P2", "DSW1", "DSW2", "SYSTEM"], "20pacgal.cpp": ["P1", "P2", "SERVICE", "EEPROMIN"]}
WORDS = {"2C_1C": "2 coins a game", "1C_1C": "1 coin a game", "1C_2C": "1 coin, 2 games", "1C_3C": "1 coin, 3 games", "1C_4C": "1 coin, 4 games", "1C_5C": "1 coin, 5 games",
         "1C_6C": "1 coin, 6 games", "3C_1C": "3 coins a game", "4C_1C": "4 coins a game", "5C_1C": "5 coins a game", "2C_3C": "2 coins, 3 games", "Coin_A": "Coin 1", "Coin_B": "Coin 2",
         "Free_Play": "Free", "Bonus_Life": "Extra life at", "Demo_Sounds": "Demo sounds"}
ACTIONS = {"JOYSTICK_UP": "up", "JOYSTICK_DOWN": "down", "JOYSTICK_LEFT": "left", "JOYSTICK_RIGHT": "right", "BUTTON1": "button1", "BUTTON2": "button2", "BUTTON3": "button3",
           "COIN1": "coin1", "COIN2": "coin2", "START1": "start1", "START2": "start2", "SERVICE1": "service"}

def number(text): return int(text, 0)
def word(text):
    named = re.match(r"DEF_STR\(\s*(\w+)\s*\)", text)
    text = WORDS.get(named.group(1), named.group(1).replace("_", " ")) if named else text.strip('"')
    return re.sub(r"\s+", " ", text)

def withoutComments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r'("(?:[^"\\\n]|\\.)*")|//[^\n]*', lambda found: found.group(1) or "", text)

class Unknown(Exception): pass

def readControls(file, sources, name):
    """What each port has: its bits when nothing is held, contacts and switches."""
    found = re.search(r"INPUT_PORTS_START\(\s*" + name + r"\s*\)(.*?)INPUT_PORTS_END", sources[file], re.S)
    if not found: raise Unknown(name)
    ports, port, switch = {}, None, None
    def clear(mask):    # what is said later about the same bits takes the place of the earlier
        port["contacts"] = [item for item in port["contacts"] if not item[0] & mask]
        port["switches"] = [item for item in port["switches"] if not item["mask"] & mask]
        port["idle"] &= ~mask
    for line in found.group(1).split("\n"):
        for kind, inside in re.findall(r"(PORT_(?:START|INCLUDE|MODIFY|BIT|DIPNAME|CONFNAME|DIPSETTING|CONFSETTING|SERVICE|DIPUNUSED|SERVICE_DIPLOC|SERVICE_NO_TOGGLE|CUSTOM_MEMBER|CONDITION|ADJUSTER|DIPUNKNOWN|DIPUNKNOWN_DIPLOC|DIPUNUSED_DIPLOC))\s*\(((?:[^()]|\([^()]*\))*)\)", line):
            parts = [part.strip() for part in re.findall(r'(?:[^,"]|"[^"]*")+', inside)]
            if kind == "PORT_INCLUDE": ports = readControls(file, sources, parts[0])
            elif kind in ("PORT_START", "PORT_MODIFY"):
                port = ports.setdefault(parts[0].strip('"'), {"idle": 0, "contacts": [], "switches": []}); switch = None
            elif kind == "PORT_BIT":
                mask = number(parts[0]); clear(mask); switch = None
                if parts[1] == "IP_ACTIVE_LOW": port["idle"] |= mask
                action = ACTIONS.get(parts[2].replace("IPT_", ""))
                if "CUSTOM" in parts[2] and file != "20pacgal.cpp": raise Unknown("a port of its own")
                isSecond = "PORT_COCKTAIL" in line or "PORT_PLAYER(2)" in line
                if action: port["contacts"].append((mask, action + ("" if not isSecond or action in ("coin1", "coin2", "start1", "start2", "service") else "2" if not action.startswith("button") else "-2")))
            elif kind in ("PORT_DIPNAME", "PORT_CONFNAME"):
                mask, usual = number(parts[0]), number(parts[1]); clear(mask); port["idle"] |= usual
                switch = {"mask": mask, "usual": usual, "title": word(parts[2]), "settings": []}
                if switch["title"] not in ("Unknown", "Unused"): port["switches"].append(switch)
            elif kind in ("PORT_DIPSETTING", "PORT_CONFSETTING"):
                if switch and "PORT_CONDITION" not in line: switch["settings"].append((number(parts[0]), word(parts[1])))
            elif kind == "PORT_SERVICE_NO_TOGGLE": mask = number(parts[0]); clear(mask); port["idle"] |= mask; port["contacts"].append((mask, "service")); switch = None
            elif kind.startswith("PORT_SERVICE"):
                mask = number(parts[0]); clear(mask); usual = mask if parts[1] == "IP_ACTIVE_LOW" else 0; port["idle"] |= usual; switch = None
                port["switches"].append({"mask": mask, "usual": usual, "title": "Test", "settings": [(usual, "Off"), (mask - usual, "On")]})
            elif kind.startswith("PORT_DIPUN"): mask = number(parts[0]); clear(mask); port["idle"] |= number(parts[1]) if len(parts) > 1 else mask; switch = None
            elif kind == "PORT_CUSTOM_MEMBER": raise Unknown("a port of its own")
    return ports

def writeControls(file, name, ports):
    lines = [f"controls {name}"]
    for index, port in enumerate(PORTS[file]):
        if port in ports: lines.append(f"idle {index} {ports[port]['idle'] & 255:02x}")
    for index, port in enumerate(PORTS[file]):
        for mask, action in ports.get(port, {"contacts": []})["contacts"]: lines.append(f"hold {index} {mask:02x} {action}")
    for index, port in enumerate(PORTS[file]):
        for switch in ports.get(port, {"switches": []})["switches"]:
            lines.append(f"switch {index} {switch['mask']:02x} {switch['usual']:02x} {switch['title']}")
            lines += [f"is {value:02x} {title}" for value, title in switch["settings"]]
    return lines

def readChips(file, source, name):
    """Every byte of every region, as (checksum, name, place in the file); then as long pieces."""
    found = re.search(r"ROM_START\(\s*" + name + r"\s*\)(.*?)ROM_END", source, re.S)
    regions, region, last = {}, None, None
    for kind, inside in re.findall(r"(ROM_[A-Z0-9_]+)\s*\(((?:[^()]|\((?:[^()]|\([^()]*\))*\))*)\)", found.group(1)):
        parts = [part.strip() for part in re.findall(r'(?:[^,"()]|"[^"]*"|\([^()]*\))+', inside)]
        if kind == "ROM_REGION": region = regions.setdefault(parts[1].strip('"'), {})
        elif kind in ("ROM_LOAD", "ROM_LOAD16_BYTE"):
            checksum = re.search(r"CRC\(([0-9a-f]+)\)", inside)
            if not checksum: raise Unknown("a chip nobody has read")
            last = [checksum.group(1), parts[0].strip('"').replace(" ", "_"), 0]
            step, place, size = 2 if "16" in kind else 1, number(parts[1]), number(parts[2])
            for byte in range(size): region[place + byte * step] = (last[0], last[1], byte)
            last[2] = size
        elif kind == "ROM_CONTINUE":
            for byte in range(number(parts[1])): region[number(parts[0]) + byte] = (last[0], last[1], last[2] + byte)
            last[2] += number(parts[1])
        elif kind == "ROM_IGNORE": last[2] += number(parts[0])
        elif kind == "ROM_COPY":
            for byte in range(number(parts[3])):
                from_ = regions[parts[0].strip('"')].get(number(parts[1]) + byte)
                if from_: region[number(parts[2]) + byte] = from_
        else: raise Unknown(kind)
    if file == "galaxian.cpp" and "gfx2" not in regions and "gfx1" in regions: regions["gfx2"] = regions["gfx1"]     # it draws both from the same chips
    return regions

def writeChips(file, board, regions):
    lines = []
    for region, (name, base) in REGIONS[file].items():
        bytes_ = dict(regions.get(region, {}))
        if board == "crazymazey" and name == "tiles2": continue
        room = SIZES.get(board, {}).get(name)
        while bytes_:
            start = min(bytes_)
            checksum, chip, place = bytes_[start]
            step = 1 if bytes_.get(start + 1) == (checksum, chip, place + 1) else 2 if bytes_.get(start + 2) == (checksum, chip, place + 1) else 1
            count = 0
            while bytes_.get(start + count * step) == (checksum, chip, place + count): del bytes_[start + count * step]; count += 1
            if room and start + base + (count - 1) * step >= room: raise Unknown("more chips than the board has room for")
            lines.append(f"chip {name} {start + base:04x} {count:04x} {checksum} {chip}" + (f" {place:x}" if place or step > 1 else "") + (f" {step}" if step > 1 else ""))
    return lines

def main(folder):
    sources = {file: withoutComments(open(f"{folder}/{file}").read()) for file in REGIONS}
    print("# The games Arcade knows, for X51/Arcade/Games.c. Made by X51/Tools/listgames.py out of the drivers of\n"
          "# MAME (BSD-3-Clause), whose authors found all this out.\n#\n"
          "# More can be added in a file of the same kind, /Home/Arcade/Games:\n#\n"
          "#   controls NAME                     what a cabinet has; the games after it can use it\n"
          "#   idle PORT BITS                    what a port says when nobody touches anything\n"
          "#   hold PORT BITS ACTION             which bits turn over while up, coin1, start1... is held\n"
          "#   switch PORT BITS USUAL TITLE      a switch inside, and its settings:\n"
          "#   is BITS NAME\n"
          "#   game NAME YEAR BOARD TURN CIPHER CONTROLS TITLE\n"
          "#       BOARD: pacman, pacman32k, piranha, galaxian, crazymazey, worldcup, anniversary or anniversaryflash\n"
          "#       TURN of the monitor: 0, 90 or 270; CIPHER: none, eyes or crazy\n"
          "#   by MAKER\n"
          "#   chip REGION TO COUNT CHECKSUM NAME [FROM [STEP]]\n"
          "#       REGION: program, program2, program3, tiles, tiles2, sprites, colors or sound\n"
          "#       CHECKSUM: CRC-32 of the whole file, which is how it is found; NAME only helps people\n#\n"
          "# Numbers are hexadecimal, but for YEAR and TURN.")
    written, count = {}, 0
    for file, source in sources.items():
        for year, name, parent, machine, controls, init, turn, maker, title, flags in re.findall(
                r'\nGAMEL?\(\s*([\w?]+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),\s*\w+,\s*(\w+),\s*(ROT\d+)[\w |]*,\s*"([^"]*)",\s*"([^"]*)",\s*([^)\n]*)', source):
            board, cipher = BOARDS.get((file, machine)), CIPHERS[file].get(init)
            if not board or not cipher or ("NOT_WORKING" in flags and name not in PLAYED_HERE) or (turn == "ROT180"): continue
            if cipher == "crazy": board = "crazymazey"
            try:
                lines = writeChips(file, board, readChips(file, source, name)) + MORE_CHIPS.get(name, [])
                if controls not in written:
                    written[controls] = 1
                    print("\n" + "\n".join(writeControls(file, controls, readControls(file, sources, controls))))
            except Unknown as reason: print(f"{name}: left out: {reason}", file=sys.stderr); written.pop(controls, None); continue
            print(f"\ngame {name} {year} {board} {turn[3:]} {cipher} {controls} {title}\nby {maker}\n" + "\n".join(lines))
            count += 1
    print(f"{count} games", file=sys.stderr)

main(sys.argv[1])
