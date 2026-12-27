# VCS for X51

VCS is an original C Atari 2600 emulator prototype integrated into Mach5's X51 applications. No third-party emulator implementation is included. It is not yet a compatibility-tested emulator.

## Use

Build the application with `make -C X51 Build/Apps/VCS` (PowerPC) or `make -C X51 PROCESSOR=Arm64 Build/Arm64/Apps/VCS`. The normal `build.sh` application packaging includes VCS; Arm64 source distribution includes its core.

In X51, launch `/Apps/VCS`, or `/Apps/VCS /Home/VCS/game.bin`.

- Command-O: enter a cartridge path; files can also be dropped on the window.
- Arrow keys: joystick; Space: fire.
- 1: console reset switch; 2: console select switch.
- Command-P: pause/resume; Command-R: power cycle.
- `/Apps/VCS -c /Home/VCS/game.bin 120`: run 120 bounded frame steps and print a picture checksum. A step ends at VSYNC or a cycle budget; it is not necessarily one complete video frame.

Cartridges may be flat 2048-byte or 4096-byte images, or 8192-byte F8 images. Unsupported sizes are rejected; unsupported opcodes stop execution with an address and opcode report.

## Implemented milestone and limits

The core provides documented CPU instruction decoding, bus-cycle stepping, three TIA clocks per CPU cycle, WSYNC read stalls, mirrored RAM, input ports, a timer, and initial playfield/player/missile/ball rendering and collisions.

Video uses an approximate palette and a fixed 160 by 192 crop beginning at scanline 40. TIA positioning, motion and register timing are simplified. Audio, PAL, paddles, bank-switching schemes other than F8 and undocumented CPU opcodes are not implemented. Passing the current fixtures does not establish hardware accuracy or game compatibility.

## Regression checks

From the repository root:

```sh
clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined Tests/vcs.c X51/VCS/VCS.c -o /tmp/vcs-test
/tmp/vcs-test
python3 Tests/vcs-rom.py /tmp/vcs-raster.bin
```

The C suite checks 151 documented opcode decodes, exhaustive binary ADC/SBC inputs, valid BCD arithmetic, selected addressing/stack behavior, and bus/timer/video fixtures. Decode coverage is not exhaustive semantic or timing coverage for every opcode.

The Python generator emits an original silent 4 KB raster/input fixture, not a downloaded game. It has no external assets or assembler macros. The fixture ran for 120 VSYNC events under the host sanitizer build. Both PowerPC and Arm64 X51 headless application runs on disposable volumes reported 120 frame steps, 120 VSYNC and picture checksum `f42433c5`. These checks did not exercise the graphical controls or establish compatibility with a third-party game.

Never run integration checks against the user's Desktop.img or the build's original X51.img: create a disposable volume or copy first.

Included test games

Two original silent 4 KB mini-games are bundled at `/System/VCS/LaneCatch.bin` and `/System/VCS/LaneDodge.bin`. Launch either with `/Apps/VCS PATH`, or Command-O in VCS. Tap Left/Right to switch lanes; Space or 1 restarts. Catch the falling block in Lane Catch; avoid it in Lane Dodge. Green means success, red means a miss. The same lanes repeat on both screen halves. These deliberately simple games have no on-screen score or game-over.

Source: `Tests/vcs-games.py`; regenerate with `python3 Tests/vcs-games.py X51/Files/System/VCS`. The generator and cartridges are original CC0-1.0 material with no external assets. Instructions and checksums are in `X51/Files/System/VCS/README.txt`.

`Tests/vcs-games.c`, linked with `X51/VCS/VCS.c` under AddressSanitizer and UndefinedBehaviorSanitizer, passed input/release, catch/dodge outcome, fire restart and 1,610-VSYNC execution checks for each cartridge. This is core-level testing, not GUI input validation or proof of hardware accuracy.

## Local Asteroids cartridge

The user-supplied `Asteroids.bin` is kept locally at `Roms/VCS/Asteroids.bin`, outside Git. `build.sh` packages it at `/System/Arcade/Roms/VCS/Asteroids.bin`; select Asteroids under Local cartridges in VCS and choose Play. This is not a public-domain cartridge or a repository asset.

The 8192-byte cartridge uses F8 banking. `Tests/vcs-f8.c` checks bank-switch reads/writes, mirrors, reset, ROM write protection and flat-cartridge regressions. It optionally accepts a local ROM path for 1800 bounded steps with reset, joystick and fire input. Build it with the sanitizer flags above, substituting `Tests/vcs-f8.c` for `Tests/vcs.c`.

PowerPC and Arm64 headless runs on disposable volumes each reported 120 frame steps, 60 VSYNC and picture checksum `c30fc68d` for the supplied cartridge. This is a loading/execution smoke test, not verification of complete gameplay or graphical controls.

## External public-domain test games: pending

No third-party game binary has been downloaded or committed for this milestone. The local user-supplied cartridge above is separate from the public-domain candidate review, which is not a completed provenance audit.

Core Escape, repository `MuriloMGrosso/Core-Escape`, revision `8cdce9be1d4df120ba5a8fa3b8608876d287467f`, has a repository-level CC0 license and includes a separate DASM companion `macro.h` crediting multiple authors. The rights applicable to those bundled contributions have not been established here, so its ROM has not been accepted under the no-GPL/public-domain requirement. This is an unresolved provenance question, not a determination that the game is GPL.

Do not substitute freeware for an explicit public-domain dedication. Check contributed code and embedded assets before adding external cartridges. The original silent fixture is available for development while this remains unresolved.
