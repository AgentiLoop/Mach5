#!/bin/zsh
# Builds m1n1, the boot loader of an M1 Mac, with X51's icon and name (X51/BootLogo) in place of Asahi's: ../m1n1/build/m1n1.bin, or in the folder
# that M1N1 names. Installs nothing. Needs llvm@18, Python with Pillow, and Rust's target aarch64-unknown-none-softfloat.
set -e
cd "$(dirname "$0")"
logo=$PWD/X51/BootLogo
export PATH=/opt/homebrew/opt/llvm@18/bin:$PATH
cd "${M1N1:-../m1n1}"
cp "$logo"/x51_{256,128}.png data/
mkdir -p build
rm -f build/x51.logo build/m1n1.bin
# The pictures as plain pixels on black, which m1n1's Makefile would otherwise ask ImageMagick for.
python3 - <<'PYTHON'
from PIL import Image
for size in (256, 128):
    icon = Image.open(f"data/x51_{size}.png").convert("RGBA")
    picture = Image.new("RGBA", icon.size, (0, 0, 0, 255))
    picture.alpha_composite(icon)
    open(f"build/x51_{size}.rgba", "wb").write(picture.tobytes())
PYTHON
# bash, because the echo of macOS's sh writes its "-n" into the logo, and m1n1 then does not find it.
make -j8 LOGO=x51 SHELL=/bin/bash
python3 - <<'PYTHON'
loader, whole = (open(f"build/{name}.bin", "rb").read() for name in ("m1n1-asahi", "m1n1"))
pictures = b"".join(open(f"build/x51_{size}.rgba", "rb").read() for size in (256, 128))
if whole != loader + b"m1n1_logo_256128" + pictures:
    raise SystemExit("The logo is not as m1n1 expects it")
PYTHON
echo "$PWD/build/m1n1.bin has X51's icon"
