<img src="Docs/x51-logo.png" width="320" height="320" alt="X51 OS: a mothership on its way round the globe, and the name below it">

# Mach5 and X51

**X51** is an independent, Unix-style operating system written in C. It runs on **Raspberry Pi 5**, a bare-metal **M1 Mac mini**, and Apple silicon Macs in the **3D-accelerated Mach5 ARM64 VM**, as well as the original **PowerPC 750 fantasy computer**. Its kernel, Strata file system, C library, shell, window server and apps are its own. Created and invented by **Todd Bruss**: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.

**Mach5** is the Mac application that hosts the ARM64 VM and emulates the original PowerPC machine. Its ARM64 processor runs through Apple's Hypervisor framework, with Facet sending 3D work to Metal on the Mac's GPU. The real Pi 5 and M1 Mac mini are separate bare-metal targets, not Mach5 emulations.

The project began with a PowerPC 750 computer that never existed—an experiment expected to fail and end there. Instead, it booted to a desktop and kept growing. **PowerPC is not being updated for 3D. Active graphics and self-hosting compiler development is on ARM64.** The PowerPC interpreter, MMU, FPU and PowerPC-to-ARM64 compiler come from [BeigeBox](https://github.com/AgentiLoop/BeigeBox); none of its emulated Macintosh hardware was taken along.

Websites: [mach5.xcf.ai](https://mach5.xcf.ai) for the Mac VM and fantasy computer, [x51.xcf.ai](https://x51.xcf.ai) for the operating system. Their pages are in `Site`; `npx wrangler deploy` in `Site/mach5` or `Site/x51` puts one online.

## Status

X51 reached its GUI on the first boot attempt on all four targets. That is a boot milestone, not a claim of complete hardware support or feature parity.

| Target | Where X51 runs | Graphics and development |
| --- | --- | --- |
| [Raspberry Pi 5](#raspberry-pi-5) | Bare-metal ARM64, booting to the desktop | X51's own VideoCore VII driver and shader compiler; WebGL, OpenGL ES and Facet3D |
| [M1 Mac mini](#apple-m1) | Bare-metal Apple silicon, booting to the desktop | X51's own driver and shader compiler for the M1's GPU; all eight processor cores; HDMI and Thunderbolt displays as one desktop. In development |
| [Mach5 ARM64](#arm64) | Apple silicon Mac VM, using Apple's Hypervisor framework | GPU-accelerated 3D through Facet and Metal; self-hosting C11 compiler |
| Mach5 PowerPC 750 | Emulated fantasy computer on an Apple silicon Mac | The original desktop target; no new 3D work |

**StrataSphere** is X51's own web browser, distinct from the optional Mac-hosted WebKit Browser. Its WebGL pipeline runs Crazy Taxi on the ARM64 VM and Raspberry Pi 5. For that web version **60 FPS on the Pi is a goal, not an achieved benchmark**; in [Dcast](#dreamcast-and-playstation-2), X51's own Dreamcast emulator, the game has run at 60 pictures a second there. Native apps and emulators use [Facet3D](#drawing-in-space) directly, while [`cc`](#compiling-in-x51) compiles C11 programs and itself inside ARM64 X51.

The desktop has windows that snap to each other and to the screen's edges and then move as one. Menus tear off and stay where they are put. A dock keeps programs in the order of their use, a second one holds files, folders and the basket, and files in `/Home` are icons on the desktop. Text is written in the Editor, and Settings changes how it all looks and behaves.

X51's system code is C, with architecture-specific assembly for startup and processor transitions. The Mac host is Swift, and StrataSphere includes JavaScript bindings and third-party components such as QuickJS and libopus; see [Browser and StrataSphere](#browser-and-stratasphere) for their roles and licenses.

It can also be arranged like a NeXT: the dock at the right, menus torn off at the left, and windows joined in between.

![StrataSphere on the first website, with Clock, Monitor and Terminal joined to it, torn-off menus at the left and the dock at the right](Site/x51/public/next-web.webp)

![Files with its folders as columns, above the Editor, Monitor and Clock](Site/x51/public/next-files.webp)

![Cube.c in the Editor, compiled in the Terminal and running in 3D](Site/x51/public/next-code.webp)

### New since the end of December 2026

* **M1 Mac mini:** X51 runs on the real one, with its own GPU driver, all eight cores, its own room on the Mac's drive, Wi-Fi, sound, and a wireless Magic Keyboard and Magic Trackpad. See [Apple M1](#apple-m1).
* **Two displays as one desktop**, each with a size of its own, HiDPI up to a picture of 5120 x 2880 on an LG UltraFine 5K.
* **Dreamcast and PlayStation 2** emulators, drawn by Facet3D. See [below](#dreamcast-and-playstation-2).
* **A dock for files**, and a desktop that can be a grid in line with it. See [Dock for files](#dock-for-files).
* **Trackpads** scroll farther the faster two fingers go, and a flick goes on by itself.
* **Updates over the network** for the Mac mini too, tried once before they are kept.

## Build and run

Needs Swift 6 and LLVM 18 with `lld` (`brew install llvm@18`).

```sh
./build.sh                      # the emulator, the boot ROM, X51 and its volume
open .build/Mach5.app           # start it in a window
swift test -c release           # after ./build.sh
.build/release/Mach5 run --rom X51/Build/BootROM.bin --disk X51/Build/X51.img \
    --type 'uname -a\nls -l /\nshutdown\n'      # without a window, on the serial console
```

The app's volume is `X51/Build/Desktop.img`. The app makes it the first time and gives it each new build's `/System`, `/Apps` and `/dev`; everything else on it stays. `run` also takes `--keys`, `--drag` and `--screenshot` to use the display without a window.

While X51 starts, the display shows what it says, the same as the serial console gets (`X51/Kernel/Mach5/Messages.c`); if the kernel stops, why it did is there too. In the window that stays for three seconds before the desktop comes, with ten dots (on an M1 Mac a display behind Thunderbolt that is still coming on is waited for, up to eight seconds, and then shows the same for two and a half seconds before the desktop), and Cmd-S held in that time or before gives single-user mode: a shell for the superuser on the display, which the Mac's keyboard types at, without drivers, Wi-Fi, remote access and clock service. `exit` there starts those and the desktop. Other keys do nothing; on a serial console it is control-S. Without a window nobody looks, and nothing waits unless `run` is told to with `--hold SECONDS`. What the kernel itself has said is in `/dev/messages`. On a Raspberry Pi, which starts again a minute after the kernel has stopped, the next start adds why it did, and all that was said before, to `/System.panics`; without power in between that is lost.

## Arm64

`./build.sh` makes both computers; the Arm64 one's boot ROM and system are in `X51/Build/Arm64`. In the app, choose it in the Processor menu: X51 saves its volume and the app opens again as the other computer. Both use the same volume, `X51/Build/Desktop.img`, so files, settings and the desktop are the same; at a change the app gives it the other processor's `/System` and `/Apps`. Without a window:

```sh
.build/Mach5.app/Contents/MacOS/Mach5 run --rom X51/Build/Arm64/BootROM.bin --disk X51/Build/Arm64/X51.img --type 'uname -a\nshutdown\n'
Tests/arm64.sh                  # X51's tests on the Arm64 Mach5
```

It runs on Apple's Hypervisor framework (`Sources/Mach5Core/Processor/Arm64Processor.swift`), which macOS allows only to a program signed for it: hence the app's copy of `Mach5`, not the one in `.build/release`. A boot ROM says which processor it is for, and that is the one the computer gets.

The Arm64 Mach5 has one, two or four processors, each one of the Mac's own: choose in the Processor menu, where the app opens again with that many, or give `run` or `window` `--processors 4`. Without either it has one. Keystone says how many there are; those after the first wait in the boot ROM until X51 sends for them, which it does as it starts. The devices interrupt the first; each has its own timer, and the signal router lets one call another.

What X51 has to know of a processor is in `PowerPC` and `Arm64` folders in `X51/Kernel`, `X51/Library` and `X51/BootROM`; all else is shared. The Arm64 X51 is little-endian with 64-bit addresses. Pixels, sounds and the volume are the same bytes on both.

## Compiling in X51

`cc` is X51's own C compiler (`X51/Compiler`): it reads C11, writes Arm64 machine code and links it with the library and the Toolkit. It is a program of X51 on Arm64, and the same source is one of the Mac; both make the same program from the same files, byte for byte. In a Terminal of X51:

```sh
cp /System/Examples/* /Home; cd /Home
cc hello.c && ./hello           # a program for the Terminal
cc Bounce.c && ./Bounce &       # one with a window
cc Cube.c && ./Cube &           # one that draws in space
cc Swarm.c && ./Swarm &         # one that calculates there too
cc Gears.c && ./Gears &         # one with desktop OpenGL, as programs were long ago
```

And on the Mac, after `./build.sh`:

```sh
X51/Build/Arm64/cc -o hello X51/Files/System/Examples/hello.c
```

The headers and the library are in `/System/Compiler`, the sources of X51's programs, apps, Toolkit and of `cc` itself in `/System/Sources`: `cc` compiles all of them, itself included. `/System` is replaced by every new build, so work in `/Home`. There is no assembly language, no `long double` and no array with a length that is only known while the program runs. X51 itself is still built with LLVM, which makes faster code. The PowerPC has no `cc` yet.

### Drawing in space

Programs draw in space with OpenGL ES 3.0: `<GLES3/gl3.h>` has its functions under their usual names, and `Space.h` makes of what they draw a picture for a window. It is what the WebGL of web pages is made of (`X51/Space`, `X51/Web/Gl.c`), so Facet draws it on Apple's GPU, a Raspberry Pi 5 on its own (see [its graphics chip](#its-graphics-chip)), and where there is neither the processor does. `<GLES3/gl31.h>` adds compute shaders in GLSL ES 3.10, with buffer blocks, images, shared variables, atomic functions and barriers. On the Raspberry Pi 5 its GPU runs them too.

`<GL/gl.h>` is desktop OpenGL, for a space made with `SpaceDesktop`: most of version 2.1, with `glBegin`, matrices, lights, fog and lists, and shaders in GLSL 1.10 to 3.30; `<GL/glu.h>` has a few of the functions beside it. What is missing is said at the top of `gl.h`.

Facet3D is X51's own way to draw in space, straight to the GPU with no OpenGL in between, made for emulators and games written for X51 (`X51/Facet3D`; `Facet3D.h` tells how). What draws have in common is prepared once, draws that follow each other become one, and one thread says what is drawn while another draws it and a window shows the newest picture. A scene like a Dreamcast's, 3000 strips from 60 textures (`Tests/Compiler/scene.c`), takes 1.5 ms a picture on an M4 and 5.5 ms on a Raspberry Pi 5, where the same by OpenGL ES, drawn strip by strip, takes 13.7 and 12.3. It needs an Arm64 computer with a GPU; `Columns.c` is an example. What can be seen through it sorts at every pixel (`f3Sort`), as the Dreamcast does: 600 such strips with 4 layers make that scene 1.6 ms longer on the M4 and 10.6 ms on the Raspberry Pi.

Programs hear of game controllers with `x51ReadControllers`: pads, levers of arcade cabinets, trackballs and spinners, on the Mach5 those of the Mac, on a Raspberry Pi those on USB. `controllers` shows them. Arcade, VCS and Game Changer are used with them; in VCS a spinner turns a paddle (Game > Paddles). In a game Select is a coin, Start starts, the guide button pauses, and Select with Start leads back to the list.

## Archives

`zip` and `unzip` make `.zip` archives and take them apart, and in Files Compress and Expand in the menu File do; opening an archive expands it too. The new file or folder is beside the old one under a name that is free, and nothing is written over. In Arcade the menu Game has both for the folders and archives of its list.

```sh
zip notes.zip Welcome.txt Letters     # a new archive, or more in an old one; -9 packs harder, -0 not at all
unzip -l notes.zip                    # what is in it; -t: whether it is all right
unzip -d Old notes.zip Letters        # some or all of it into a folder; -o also over what is there
```

Permissions, times and links are kept, X51's attributes are not. There are no passwords, and nothing of 2 GB or more. Whatever the names in an archive say, nothing is put outside of the folder. All of it, `X51/Archive` and the two programs, was written for X51 after the public descriptions of the format (RFC 1951 and PKWARE's APPNOTE); there is no code of any other zip program in it. It is under the same licence as the rest, and programs made with `cc` can use it: `#include <Archive.h>`.

## Arcade

`Arcade` in the dock plays the games of old arcade boards from the contents of their chips (`X51/Apps/Arcade.c`, the boards in `X51/Arcade`). It is C without anything of one processor in it, and the same program on the Arm64 Mach5 and on the Raspberry Pi 5. There, sound is still to come, so the games are silent.

| Board | Parts | Games |
|---|---|---|
| `pacman`, `pacman32k`, `piranha`: Namco Pac-Man, 1980 | Z80 at 3.072 MHz, Namco's 3 voices, 8 sprites | Puck Man, Pac-Man, Hangly-Man, Piranha, Abscam, Titan and many more |
| `galaxian`, `crazymazey`: Namco Galaxian, 1979 | Z80 at 3.072 MHz, sounds from timers and noise, 8 sprites | Pac-Man as others made it for this board, Ghost Muncher, Crazy Mazey |
| `worldcup`: Tecmo World Cup '90, 1989 | two Z80s at 8 MHz and one at 4 MHz, YM2608 | Pac-Man as somebody made it for this one |
| `anniversary`, `anniversaryflash`: Cosmodog, 2000 and 2006 | Z180 at 18.432 MHz, Namco's 3 voices and recorded sound, 64 sprites, stars | Pac-Man - 25th Anniversary Edition, Rev 2.00 and 3.00, with Ms. Pac-Man and Galaga in it |

The chips belong to somebody and are not in this repository. Put them into `Roms` beside `build.sh`, which brings them into `/System/Arcade`, on the Mach5's volume and on the card for a Pi; do not give such a card or volume away. Or put them into `/Home/Arcade` in X51 and choose Look Again; `./remote.sh -i 'cat > /Home/Arcade/game.zip' < game.zip` brings a file to a Pi. Folders and `.zip` archives in any order will do, also archives in archives, and nothing has to be unpacked: a chip is known by the checksum of what is in it, not by its name.

The list is a tree of these folders and archives with their games: `Pac-Man.zip` with fifty games in it, a folder with one archive for each board, or both beside each other. Return, a double click or the arrow at its left opens one and closes it, as the Right and Left keys do, and it is so again the next time. The folders in an archive, and those in a folder that has chips itself, are parts of its games and are not shown. A game that needs chips from several archives is under the one with those that the fewest other games have, and under each that has them all. One without a whole game says what is still missing. `Arcade -t` prints the tree.

The arrows play, 5 is a coin, 1 and 2 start, P waits and Escape goes back to the list. The window's green button, or Command-F, gives the game the whole screen, and there Escape goes back to the window; with Option the button only makes the window as large as the screen, and back; Full screen beside the list, or Start in Full Screen in the menu Game, has every game begin that way. Each folder or archive right in `/Home/Arcade` is a section of Game Changer, and beside it here one can give it a picture there, from an SVG, PNG or WebP file. Show in Game Changer says whether Game Changer has a card for the game, and beside a folder or archive for all in it; at first every game has one that is not somebody else's copy, a bootleg or a hack. The switches inside a cabinet, such as how many lives there are, are below it; a click turns one, and the arrow at the left of a setting goes back to the one before. `Arcade -l` says in a Terminal which games are complete, and the checksums of files that belong to none.

Pac-Man - 25th Anniversary Edition wants two coins for a game; Up and Down choose Pac-Man, Ms. Pac-Man or Galaga before 1 starts it, Space fires, and 9 is the switch inside for its settings. What the program keeps for itself, settings and high scores, lasts until the game is left. Rev 3.00 needs the chip of Rev 2.00 beside it, which is in the same archive: the colors of Galaga's sprites and the waves of its sounds are from there.

`X51/Arcade/Games` says which chips a game has, which board it is for and what its levers and switches do. A game for one of these boards that is not in it needs no program, only its lines in `/Home/Arcade/Games`; what they mean is at the top of `X51/Arcade/Games`. Another board is a file like `X51/Arcade/PacMan.c` and its name in `Games.c`. The list is made by `X51/Tools/listgames.py` from the drivers of MAME (BSD-3-Clause), whose authors found out what is known about these boards. Of the games in it, those tried here are the 50 complete in MAME's archive `puckman` and both in `25pacman`. A picture, which has a sixtieth of a second, takes a Pi 5 0.7 ms, and 2.8 ms for the World Cup board.

## Dreamcast and PlayStation 2

`Dcast` and `PS2` in the dock are emulators of X51's own, in C (`X51/Dreamcast`, `X51/PS2`), and [Facet3D](#drawing-in-space) draws for both. They need an Arm64 X51 with a GPU. Game Changer has a section for each, and controllers work as in Arcade.

* **Dcast** plays `.gdi`, `.cue` and `.iso` discs and `.elf` and `.bin` programs from `/Home/Dcast`, and needs no ROM of the console. `Paper Airplane`, a program of X51's own, comes with it. With shadows, *Crazy Taxi* ran at 60 pictures a second on a Raspberry Pi 5 with a 1920 x 1080 display, in its window and full screen (December 2026); with antialiasing full screen was slower. Other games have hardly been tried.
* **PS2** is younger. It needs the ROMs of your own console, in `PS2` beside `build.sh` or in `/Home/PS2`, and discs in `/Home/PS2`. *18 Wheeler* can be played on the Mach5 with four processors; memory cards do not work yet, and little else has been tried.

No game and no console's ROM is in this repository.

## Drivers

A driver is a C file that `cc -driver` makes part of the running kernel, in X51 or on the Mac; both make the same file. `X51/Shared/Driver.h` has all it can use: registers, interrupts, memory, tasks, the Raspberry Pi's firmware, and devices in `/dev` that programs read and write.

```sh
cp /System/Examples/note.c /Home; cd /Home
cc -driver note.c               # on the Mac: X51/Build/Arm64/cc -driver note.c
driver load note.driver
echo remember this > /dev/note; cat /dev/note
driver                          # what is loaded
driver remove note
```

X51 loads the drivers in `/System/Drivers` and in `/Home/Drivers` when it starts. A driver can do anything, so a mistake in one stops the whole system; one of your own that does so at the start is left out the next time. Those of the Raspberry Pi are in `X51/Drivers`: its clock (`/dev/clock`), its green light (`/dev/light`), its temperature (`/dev/temperature`), its fan (`/dev/fan`) and how fast its processor runs (`/dev/speed`); the one of its graphics chip is `X51/Gpu/gpu.c`. Those that X51 cannot start without, such as the card's, are in the kernel itself. The PowerPC has no `cc`, and so no drivers.

## Apple M1

X51 boots to its graphical desktop on a real M1 Mac mini, as a separate bare-metal target alongside the Mach5 VM and Raspberry Pi 5. The desktop has been seen on HDMI and Thunderbolt displays. X51 has also run directly after an m1n1 chainload, without m1n1's hypervisor; that is distinct from an unassisted iBoot start from disk, described below. A successful desktop boot does not mean every peripheral is supported.

```sh
./m1.sh                                    # after ./build.sh: X51/Build/Arm64/AppleM1/X51.bin, the kernel with the volume behind it
./m1.sh kernel                             # the kernel alone; needs a prepared X51 volume to reach the desktop
./m1.sh try --type 'uname -a\n' --after '# '   # on Tests/m1.c; --level2 begins in exception level 2, as a Mac does
```

The image starts like a kernel of Apple's: at byte 2048, with iBoot's boot arguments (`X51/Kernel/AppleSilicon/Start.S`). There is no other loader in it. While X51 starts the display has its icon and "X51 OS" below it (`X51/Tools/buildemblem.c`), and under that what the kernel says; if it stops, its message has the whole display. m1n1 can start the same file over USB from another computer, with its `chainload.py -r`. White squares at the display's top left say how far it came before there were letters: one, it runs; two, it has moved to its place; three, it has left exception level 2.

There are drivers for the display as iBoot leaves it, the interrupt controller, the timer, the serial console and the watchdog. The volume that comes with the image is in memory, so nothing written to it stays, unless X51 has room on the Mac's own drive (below). The Mac mini's own loudspeaker plays what programs write to `/dev/sound` (`X51/Kernel/AppleSilicon/Sound.c`); it has been heard on a real one. Settings, on its page Sound, chooses where sound comes out: HDMI, Thunderbolt or the computer, of which it shows those that are there now (`/dev/soundoutputs`). HDMI and Thunderbolt are there when the display says that it takes sound with its picture (`DisplaySound.h`, `SoundHelper.c`); **nobody has heard that yet**, as neither display it was tried with takes any. The speakers of an LG UltraFine 5K are a USB device in it, on a USB controller that is reached by PCI Express through Thunderbolt (`PciExpress.c`, `UsbSound.c`); they are there as Thunderbolt too, and have been heard on a real one. How bright such a display is can be set in Settings, on its page Screen (`Brightness.c`): that is a USB device in it as well. It has been tried with an LG UltraFine 5K; other makers' displays are left alone. The headphone socket is silent. The mini's Ethernet socket has a driver (`Ethernet.c`, for the gigabit chip BCM57762); `Tests/apple-ethernet.c` exercises it with a model of the chip. What is known of that chip is from the drivers of OpenBSD and FreeBSD, and no code is. USB-A input, all eight processor cores and GPU drawing have run on the real mini; the four slow cores take what the fast ones have no time for. The GPU now draws desktop command lists and copies the result to the display; some paths, including page painting in StrataSphere, still use the CPU. What is known of the hardware is from Asahi Linux's documentation and sources; no code is.

Apple's keyboards and mice work without a wire (`X51/Kernel/AppleSilicon/Bluetooth.c`, `BluetoothRings.c`, for the Bluetooth half of the BCM4378): `bluetooth scan` shows those that can be paired, `bluetooth pair "Magic Keyboard"` pairs with one and shows the code to type on it, `bluetooth` alone tells which are paired, and `bluetooth forget NAME` ends that. A finger that goes up or down a Magic Mouse scrolls. Their keys are kept in `/Home/.desktop/Bluetooth`, sealed as the Wi-Fi's password is, and they connect again after a start. A device that X51 has paired with has to be paired again in macOS. The chip's program is Apple's; `./m1.sh` takes it from this Mac. A Magic Keyboard and a Magic Trackpad have been used with a real mini; one that already belongs to another computer is paired with its cable. `Tests/m1-bluetooth.c` tries the driver with a made-up chip.

An HDMI and a Thunderbolt display are one desktop. Settings, on its page Screen, says on which side the second one is, which is the main one, and gives each a size of its own. An LG UltraFine 5K begins with the first display's size, and gets its own as soon as the desktop is there and the display answers ("Detecting Screen Res"). **This is still being worked on:** at some starts that display has stayed black until the next one.

The mini's Wi-Fi (the other half of the BCM4378) joins a network on the real one; it has lost the connection at times.

X51 can live on the Mac's drive, beside macOS (`X51/Kernel/AppleSilicon/Volume.c`, `Nvme.c`). `echo "room for X51" > /dev/drive`, as user 0, gives it the largest part of the drive that no partition has, at least 4 GB; from the next start on its volume is there. X51 puts a mark at the start of that part and changes neither the list of partitions nor anything outside. macOS does not know of it, so a partition made there later overwrites X51's files. Every start holds the mark against the list: if a partition has come into that part, or the list is damaged, X51 writes nothing and has its volume in memory. An image with another system replaces `/System`, `/Apps` and `/dev` on the drive; `/Home` stays. The kernel of the system on the drive is `/System/Kernel.m1`: a kernel that starts without a volume goes over to it, and if it is damaged or missing does the work itself. `Tests/m1volume.sh` tries all this on a pretend drive, with the power going at any moment.

`./update.sh -b AppleM1 -a ADDRESS`, after `./build.sh`, gives a mini whose volume is on its drive another kernel, system and apps over the network; `/Home` stays. The new ones are tried once. Only if the desktop comes up and the Mac here says so are they kept, and otherwise the next start, three minutes later, is the one from before. `back` at the end goes back to those before the last update. So far the mini's first kernel still comes from another Mac over USB, by m1n1.

The direct-iBoot installation path is separate from the successful bare-metal chainload. Once its volume is prepared on the drive, `./m1boot.sh serve` makes the kernel without a volume and gives it to the mini's recovery with a script that runs Apple's `kmutil configure-boot` there; it prints the line to type. This is intended to let iBoot start X51 in place of m1n1, without another computer supplying the image over USB. `sh install.sh back`, in recovery, brings m1n1 back. Later kernels come with `./update.sh`, not from recovery. **An unassisted iBoot start is not confirmed here**; the real-hardware boot milestone above does not establish that installation path.

## Raspberry Pi 5

The ARM64 X51 boots on a real Raspberry Pi 5 to its desktop, with a keyboard and a trackpad on USB and 3D drawn by its VideoCore VII GPU. QEMU has no Pi 5; its Pi 4 has the same kinds of devices at other places, and there X51 starts from an SD card to the desktop, which looks as on the Mach5 pixel by pixel, and passes its own checks.

```sh
./card.sh                       # after ./build.sh: the card, X51/Build/Arm64/RaspberryPi5/Card.img
./card.sh RaspberryPi4 run      # the same on QEMU's Pi 4 (brew install qemu); control-A X ends it
./card.sh RaspberryPi4 window   # and with its screen in a window, for the Mac's keyboard and trackpad
./card.sh RaspberryPi4Radio window  # and with a made-up Wi-Fi, for the Wi-Fi tab of Settings: join "Bench" with "correct horse"
```

The image is only as large as what is in it, so it is written quickly; it goes onto a microSD card of any size with any tool that writes whole cards, and everything on the card is lost. Each time X51 starts it compares its partition with the card, and gives the volume what is left (at most 512 GB); once it has the whole card nothing is done. An image of a card on a larger one grows too. The console is the three-pin UART connector between the HDMI sockets, 115200 bits a second. What X51 says while it starts, and why it stopped if it does, is on the monitor too. If it stops it starts again after a minute.

X51 starts there as in the Mach5's window: what it says stays for three seconds, and then the desktop comes by itself. Cmd-S (the Windows key and S on a PC's keyboard), held in that time or before, gives single-user mode, a shell on the monitor which the USB keyboard types at, and `exit` starts the rest and the desktop.

`./remote.sh 'COMMAND'` runs a command on a Pi in the same network from the Mac, as the superuser, and prints what it says; with `-i` it gets input, so `./remote.sh -i 'cat > /Home/a' < a` brings a file there. `./card.sh` makes a key for this, which is on the card and in `~/Library/Application Support/Mach5`: whoever has the key or the card can do anything on that Pi, so do not give the image away. Without the key nothing can be asked for, only computers of the same network are answered at all, and everything is encrypted (`X51/Library/Remote.h`). Like X51's TLS no expert has examined it. A volume without a key, as in the Mach5, has nothing open. `rm /System/Remote` and a restart close it on a Pi.

X51 uses all the memory a Pi 5 has, from 1 to 32 GB. The firmware writes the size into the device tree, which `./card.sh` fetches and puts on the card; `X51/Kernel/RaspberryPi/MemorySize.c` reads it when X51 starts and says it in `/dev/messages`. `Tests/memory-size.sh` tries every size.

Programs and pictures have the same memory there, and Monitor and Settings show it as one. Pictures begin at the bottom and programs further up, and whichever has filled its side goes on in the other's. Only the kernel's own stays below 510 MB, programs always leave 96 MB for a picture, so that the desktop can still be used, and pictures are below 4 GB, because the commands that draw them have addresses of 32 bits. The Arm64 Mach5 has it the same way; with a PowerPC pictures have a memory of their own.

| Pi 5 with | Memory, about | Of which pictures may have |
|---|---|---|
| 1 GB | 1 GB | 0.5 GB |
| 2 GB | 2 GB | 1.5 GB |
| 4 GB | 4 GB | 3.5 GB |
| 8 GB | 8 GB | 3.5 GB |
| 16 GB | 16 GB | 3.5 GB |
| 32 GB | 32 GB | 3.5 GB |

There are drivers for the display, USB keyboards, mice and hubs, Ethernet, Wi-Fi, the serial console, the interrupt controller, the timer, the card and the power switch (`X51/Kernel/RaspberryPi`; `Peripherals.h` says where the devices are). The kernel draws the desktop's windows with the processor, by the same code Prism uses (`Sources/Mach5Raster`); what is in space the graphics chip draws, as told below. The picture begins with the size the firmware has given the monitor, which on a Pi 5 is often 1920 x 1080; Settings has fifteen, from 1024 x 640 to 3840 x 2160, whatever that is. On a Pi 5 the monitor on the first HDMI socket is asked which sizes it has, and is really sent the one that is chosen, up to 3840 x 2160 at 60 Hz (`Hdmi.c`). For any other size the kernel stretches the picture, or shrinks one that is larger, with black at the sides if the shape is another. QEMU's Pi 4 has every size up to 3840 x 2160, and its window changes with it. From 1920 x 1080 to 2560 x 1600 each is there twice, with the same room: 2560 x 1440 HiDPI is a picture of 5120 x 2880 pixels, two to a point each way, which the kernel shrinks to what the monitor has. A 4K monitor begins with 1920 x 1080 HiDPI, which is every pixel of it. Sound and USB disks are still to come. The Pi 5's kind of USB controller is in none of QEMU's Pis, whose own kind has a driver only for use there (`UsbDwc2.c`); the Pi 5's is tested on another computer QEMU has (`./card.sh UsbBench run`), and so is its kind of Ethernet, which has not been tried with a real cable yet. What the kernel wants from any computer is in `X51/Kernel/Board.h`; the Mach5's side of it is `X51/Kernel/Mach5`.

Programs run on all processors at the same time, on an Arm64 Mach5 with several and on QEMU's four; the kernel itself is on one of them at a time (`takeKernel` in `X51/Kernel/Arm64/Traps.c`), but for the drawing of windows, which several do at once: whole lists, one after another where they use the same surface (`X51/Kernel/Display.c`), and processors with nothing to do help with what is large (`X51/Kernel/RaspberryPi/Helpers.c`). On the Mach5, Prism draws one list after another. X51 starts all of them by itself, on a Pi 5 too, where that has not been tried yet; `processors` says how many run. A program uses several of them with threads: `<pthread.h>` has creating and joining, mutexes, conditions and `pthread_once`, on every computer X51 runs on. Threads have memory, files and signals together (`X51/Library/Threads.c`; `Process.c` has the kernel's part). Where the processor draws in space or calculates, and where StrataSphere paints large areas of a page or resizes pictures, `X51/Web/Together.c` shares the work out among them.

### Its graphics chip

On a Raspberry Pi 5 the graphics chip, a VideoCore VII, draws what is in space: WebGL in StrataSphere, and programs with OpenGL ES. Neither Metal nor Mesa runs there. Facet and Facet3D are X51's own designs. The Raspberry Pi 5 GPU driver and shader compiler are our own too, written for X51 using Mesa's MIT-licensed hardware description.

* `X51/Gpu/gpu.c` is the driver, which `./card.sh` and `./update.sh` put into `/System/Drivers`. It switches the chip on, gives each program memory of its own on it, and runs the lists of commands that programs make.
* `X51/Web/GpuCard.c` takes the same commands that Facet takes on the Mac (`X51/Shared/Facet.h`) and makes the chip's own lists of them. `X51/Web/GpuCode.c` makes the chip's instructions of a page's shaders.
* `X51/Web/CardHost.c` asks for Facet first, and where that is not there for this. Only if there is neither does the processor draw in space. `X51_NO_FACET=1` before a program's name has the processor do it anyway.

The chip also brings what a large window shows to the monitor, and runs compute shaders. The processor still draws the rest of the desktop, lays out and paints web pages, with what a page puts above its canvas, and runs their scripts. In a game made with three.js it is these that take most of the time, not the drawing. `Tests/gpu.sh` compares what the chip draws with what the processor draws, on a Pi in the same network.

## The computer

| Part | What it is |
| --- | --- |
| Processor | PowerPC 750, 200 MHz, 25 MHz time base; or one, two or four Arm64 processors of the Mac's own |
| Memory | with Arm64 4 GB, as much as a Raspberry Pi 5 with 4 GB: 1536 MB at address 0, 1536 MB of video memory after it, and 1024 MB more at `0x100000000`, all of it for programs and pictures; with a PowerPC 1024 MB, and 2048 MB for pictures alone; 1 MB boot ROM at `0xFFF00000` |
| Keystone | identity, wall clock, random numbers, power switch |
| Signal router | the devices' interrupt lines |
| Vault | storage in 4 KB blocks, moved by the controller |
| Prism | display of 1024 × 640 to 5120 × 2880, every pixel of the Mac's own screen among them (1280 × 800 at power-on); 5K and Retina screens are HiDPI, with two pixels to a point each way with a hardware pointer and a drawing engine: fills, gradients, blends, scaling, soft shadows, rounded corners |
| Touch | keyboard and pointer events, and game controllers; `/dev/controllers` in X51 |
| Chime | short sounds, one at a time, and beside them one that goes on for as long as a program likes: 16-bit samples, 22050 a second; `/dev/sound` in X51 |
| Causeway | Ethernet: whole frames in and out of memory |
| Satchel | the Mac's clipboard, for text; `/dev/clipboard` in X51 |
| Antenna | the Mac's Wi-Fi: the networks in reach, and joining and leaving them |

Registers: `X51/Shared/Mach5Board.h`, `Sources/Mach5Core/Board`.

### How the picture gets to the Mac

Prism draws on the CPU: at 1920 × 1200 a frame takes about half a millisecond, as long as one round trip to the GPU, and X51 needs every list finished at once. The finished frame then goes to the Mac's screen through Metal (`Sources/Mach5/MetalGlass.swift`), and only when something on it has changed.

## X51

* **Kernel** (`X51/Kernel`): protected address spaces with copy-on-write `fork`, preemptive processes, signals, pipes, terminals, named ports, shared memory, `poll`. The kernel itself is not preempted.
* **Strata** (`X51/Strata`): the file system. A volume is a tree of checksummed blocks and nothing in it is overwritten; a change becomes real in one step, when a new volume header is written. So a power cut leaves the last complete state, and keeping an old root keeps the whole volume as it was: a *layer*, readable under `/Layers`. Files have attributes.
* **Older versions** (`X51/Strata/Versions.c`): the versions of `/Home/note` are the files in `/Versions/Home/note`, named after the moment they were saved. The old blocks are moved there, not copied. A file keeps up to 32: the recent ones stay dense, the old ones become few. When less than a sixteenth of the volume is free the oldest go. Not kept are files over 16 MB, names beginning with a dot (so what the basket is emptied of is gone), and changes in place to a file over 1 MB or within a minute of its last change. In a shell: `versions note`, `versions show note 2`, `versions back note 2`, `versions forget note`, and `versions` for the folder.
* **Library** (`X51/Library`): the C library, with Unix names and X51's own calls (`X51.h`).
* **Window server** (`X51/Programs/windowserver.c`): owns the display. Programs draw into shared memory and talk to it over a port (`X51/Toolkit/WindowProtocol.h`).
* **Toolkit** (`X51/Toolkit`): windows, menus, buttons, settings, drawing and text for programs. The typeface, Meridian, is drawn from strokes at build time (`X51/Tools/buildfont.c`).
* **Apps** (`X51/Apps`): Files, Browser, StrataSphere, Editor, Terminal, Settings, Clock and Monitor. The icons are drawn at build time too (`X51/Tools/buildicons.c`), and so is the emblem of the Mach5 and X51 (`X51/Tools/buildemblem.c`).
* **Programs** (`X51/Programs`): `sh` with pipelines, functions, `case`, `$(( ))` and line editing, and about forty commands.
* **Network** (`X51/Kernel/Network.c`): Ethernet, ARP, IP, ICMP, UDP, TCP (`Transmission.c`) and DHCP. X51 opens streams to others; nobody can open one to it.

### Network

The Ethernet cable leads to a small gateway inside the Mach5 (`Sources/Mach5Network`), which needs no administrator rights and changes nothing on the Mac. It gives X51 the address 10.0.51.2 by DHCP, answers questions for names with the Mac's own resolver, and passes streams, datagrams and pings on through ordinary sockets. 10.0.51.1 is the gateway and also the Mac itself: servers that listen only on the Mac's own address (127.0.0.1) can be reached there from X51. Nothing outside can reach X51.

```sh
network                 # the address, and who gave it; `network wait` waits for one
ping example.com
lookup example.com
fetch https://example.com/  # -o FILE keeps it, -d TEXT sends something
```

Programs open a connection with `x51OpenConnection` and then read, write and poll it like a file (`X51.h`); `x51RequestHttp` asks a web server (`X51Http.h`).

Secure connections (`X51Secure.h`, `X51/Library/Secure.c`) are X51's own TLS 1.3, written from the standards: X25519, ChaCha20-Poly1305, and certificates signed with RSA, P-256 or P-384. Older versions of TLS are not spoken, and neither are servers understood that only have AES. A server has to prove who it is, to one of the authorities this Mac trusts (taken over at build time) or one in the file `X51_CERTIFICATES` names. Whether a certificate has been called back is not asked. A program that connects to the same server again takes up its session with a ticket, without the certificate, for at most seven days after that was checked. The code has been tested against OpenSSL, but no expert has examined it: do not trust it with what must not get out.

The Raspberry Pi 5's Ethernet is the Pi's own (`X51/Kernel/RaspberryPi/Ethernet.c`); a cable can be plugged in at any time. Without one the network goes over the Wi-Fi (`Radio.c`): `wifi scan` shows what is in the air, `wifi join NAME` asks for the password, and `wifi leave` forgets it again. Settings has a Wi-Fi tab for the same, on computers that have one. The last network is joined again at every start; its password is in `/Home/.desktop/Wireless`, encrypted with a key made of the Pi's serial number, so that a card or a copy of one does not give it away. A new card can join a network by itself: `./card.sh` puts the name and the password, a line each, from `~/Library/Application Support/Mach5/wireless` on it, if that file is there; those anybody with the card can read. Open networks and WPA2 work; WPA3 alone does not. The Wi-Fi's chip has a program of its own, which is Cypress's and not in this repository: `./card.sh` fetches it from Raspberry Pi's, under Cypress's licence, and puts it on the card. **The Wi-Fi has only been tried with a made-up chip (`RadioBench.c`), not with a real one.** Its generator of random numbers has a driver that has not run on a real one.

The Raspberry Pi has its time from a server in the Internet: the program `timekeeper` asks one (SNTP, at Cloudflare, Google or Apple) as soon as there is a network, and then every hour. `timekeeper` alone tells the time zone and which server answered, `timekeeper sync [SERVER[:PORT]]` asks at once, and `timekeeper zone America/New_York` chooses the zone, as the Time tab of Settings does. Until one is chosen it is that of the Mac the card or the update was made on. Summer time begins and ends by itself. The zones and their rules are in `/System/TimeZones`, which `X51/Tools/timezones.py` makes from the Mac's; `Tests/timezones.sh` compares them with it. The answers of time servers are not signed: whoever controls the network can set the clock. In the Mach5 the clock and the zone are the Mac's.

### Programs with the whole screen

The Terminal knows xterm's codes: a second screen for programs that want all of it, rows that scroll by themselves, 256 and 24-bit colours, the function keys, the mouse, marked pastes. Beyond ASCII it shows box drawings, blocks, Braille dots, many signs and letters with accents (`X51/Toolkit/Symbols.c`); of Chinese, emoji and the like only an empty box as wide as they are.

`X51Screen.h` is the library for such programs: they put text in cells and hear of keys, clicks, pastes and new sizes, and only what has changed is sent. `keys` is an example, and shows what every key sends. For programs from Unix there are `termios.h` and `sys/ioctl.h`, without timeouts for reads (`VMIN`, `VTIME`).

### The agent

`agent` is AgentiLoop, an AI agent for the Terminal, written anew in C (`X51/Programs/agent.c` and `X51/Agent`). You say what you want; a language model reads and changes X51's files and runs commands with X51's shell to get it done. It asks before it changes anything or runs a command.

```sh
agent --setup                                   # where the model is; kept in ~/.agentiloop/env
agent                                           # a conversation; /help tells more
agent -a http://10.0.51.1:11434/v1 -m qwen3:4b  # Ollama on this Mac
agent --yes "count the lines of my notes"       # one request, without questions
```

A key for Claude or OpenAI is kept in a file only its owner can read, but not encrypted. The setup tries whether it works first. The model, the kind of server, the limits and whether it has the whole screen are remembered for the next time (`~/.agentiloop/settings.json`); `agent --reset` deletes all of that folder.

It talks to Anthropic's Messages API and OpenAI's Responses, with an API key, and to servers with OpenAI's Chat Completions: Ollama, LM Studio, oMLX. As in AgentiLoop, a subscription works too. For Claude, give the setup a Claude Code token (`sk-ant-oat01-…`, from `claude setup-token`) in place of the key, or set `ANTHROPIC_OAUTH_TOKEN`. For a ChatGPT Plus or Pro plan, sign in with `codex login` on the Mac, copy its `~/.codex/auth.json` to `~/.codex` in X51 (or to `$CODEX_HOME`), and use `--provider codex` or choice 5 of the setup; its tokens are refreshed when they run out and written back to that file, and `CODEX_REASONING_EFFORT` says how hard it thinks (low, medium, high, xhigh). Both are sent as the vendor's own program sends them, which is how the servers take them. A conversation that grows too long is summarized. What it has of AgentiLoop:

* **Tools:** `read_file`, `write_file`, `edit_file`, `list_dir`, `change_dir`, `glob`, `grep`, `bash`, `web_fetch`, `todo_write`, and `task`, which gives a piece of work to a sub-agent with a conversation of its own. GPT models also have `apply_patch`.
* **Sessions:** every conversation is kept in `~/.agentiloop/sessions`. `agent` goes on with the last one of the folder it is started in, `agent --new` begins another; `/sessions`, `/resume`, `/export`.
* **Taking back:** `/undo`, `/retry` and `/rewind` know what the file tools have changed, but not what commands have.
* **What has changed:** `/diff` shows what git would: `git status --short` and `git diff HEAD`. X51 has no git; the agent reads the repository itself (`X51/Agent/Git.c`) and never writes to it. Renamed files are shown as one gone and one new, and split or sparse indexes and SHA-256 repositories are refused. Where there is no repository, it shows what the file tools have changed.
* **Plan mode:** `/plan` or `--plan`: it changes nothing and says what it would do.
* **Your own:** `AGENTS.md` or `CLAUDE.md` for instructions (`# a note` adds to it), `.agentiloop/commands/NAME.md` for commands, `.agentiloop/hooks.json` for programs that run around tools, `@FILE` in a request to send a file, folder or picture with it.
* **MCP servers:** `~/.agentiloop/mcp.json` and the folder's `.mcp.json`; programs of X51, or servers on the network. On this Mac they are at `10.0.51.1`.
* **For scripts:** `--json` and `--stream-json`, `--allow-tool` and `--deny-tool`; `agent --help` lists all options.

A folder's hooks and MCP servers are programs that run as soon as `agent` works there: look at them first if the folder is not yours.

In a Terminal it has the whole screen: the conversation, a box to type in, and a line with the model and the tokens so far. Enter sends and Option-Enter begins a new line; what is sent while it works waits until it is done. Escape stops it, Page Up and the wheel scroll, and its questions are answered with a key or a click. Answers are shown as the Markdown they are, with tables and the colours of code; a click opens a link, and dragging copies text. What the tools have changed is shown line by line, and in a window of 100 columns or more all changed files are listed beside the conversation (control-F hides them). Control-C ends. That is the usual way there, and `--tui` asks for it by name; `--plain`, and the serial console, have it line by line.

### Windows

* Hold a window's title bar and drag; the bar of the window in use is blue. Near another window or an edge of the screen the window snaps to it, in both directions at once.
* Windows that touch when let go are joined, and dragging one takes all of them along. Click the two rings in a title to part it from the others, or drag with the right button to take it straight out.
* Double-click a title to roll the window up into it, and again to roll it down. Rolled up it is moved, snapped, joined and closed like any other, and its program goes on working. Menus roll up the same way, the main menu too. Both ways make a short swish, from MacXT's Window Shade (`X51/Files/System/Sounds`).
* The bottom corners, left and right, resize; the red button at the left of the title closes. The green one beside it makes the window fill the screen, and puts it back. The slate blue one at the right minimizes the window into the dock, without those joined to it. It is still there after a restart.
* Joining windows and parting them, and minimizing them and bringing them back, have a short sound each. The Sound tab of Settings turns them off.
* `windows` lists them from any shell; `windows -m` lists the menus in sight.

### Menus

* The program in front has its main menu on the screen, at the top left until it is dragged elsewhere; every program's main menu then goes there.
* Click an item to open its menu, or press and slide through to an item and let go.
* Drag an open menu by its title to tear it off. It stays there, works with one click, and is back in the same place the next time the program starts. The red dot puts it away.
* The letter beside an item performs it with Command.
* Command-Escape hides the menus of the program in front, those torn off too, and shows them again. The letters work all the same, and other programs keep their menus.
* Hide, Command-H, takes all windows of the program off the screen; it goes on working. Click it in the dock to have them back. Its minimized windows stay in the dock, and hiding Files leaves the desktop. Hide Others, Command-Option-H, in the Info menu, does it to every program but the one in front. In the Mac's app Command-H, Command-Option-H and Command-Q are X51's while the mouse is in the picture, and the Mac's anywhere else.

### Dock

* The programs in `/Apps`, at the right edge of the screen from the top down: Files is always the first, then come the others, the most used first. Working in a program earns it points, starting it from the dock a few more, and the points fade a little every day. A program that has clearly overtaken another rises and passes over it to its new place, but never while the pointer is on the dock.
* Dock order by, in Settings under Windows, has two other orders: Name, and You, in which you drag the icons to where you want them and they stay there. Files is the first in all three.
* The line under an icon shows the program's share of the use, from the left, in blue while it runs.
* The Clock's icon shows the time over the weekday, the day and the month, whether the Clock runs or not.
* Click to start a program or bring its windows forward; click again for the next of them.
* Click a program with the right button for Open Another, which starts one more, and Remove from Dock. One that is running stays until it quits, with Keep in Dock in the same menu. Files cannot be removed; the right button opens another of its windows.
* Minimized windows stand between the divider and the power switch, each as a small window with its program's icon. Click one to bring it back; clicking the program does too when it has no other window open.
* Dock at the, in Settings under Windows, puts it at the bottom, the left, the right or the top of the screen. It slides out and comes in there. At the left and at the top it leaves the main menu's corner free, everywhere the dock for files, and becomes smaller if there is not enough room. At the sides its icons begin at the top.
* Dock opacity, below that, is how solid its shelf is, from Clear to 100%. The icons are always solid, and clicks on a clear shelf still are the dock's.
* Drag the divider after the programs away from the edge or towards it to make the dock larger or smaller.
* Click the divider with the right button for Turn Hiding On: the dock then stays under its edge of the screen and comes out when the pointer goes there. Turn Hiding Off is in the same place, and so is Put Back Removed when programs were taken out of the dock.
* The switch at the end restarts the machine or turns it off.

### Dock for files

* A second dock, for files, folders and the basket, ends in the corner at the bottom right; the basket is always the last. File dock at the, in Settings under Windows, puts it at another edge. Its size, opacity and hiding are those of the other dock.
* Drag something between two icons to have it there, up to twelve things. They are not moved; what was on the desktop is only no longer there. Drag them along the dock for another order, or to the desktop to have them there again. What lives in another folder just leaves the dock.
* Click to open. Drop things on the middle of a folder to put them into it, and on the basket to throw them away.
* The right button has Open and Remove from Dock, and Empty Basket for the basket.
* The basket used to be an icon on the desktop. What was linked to it there comes into the dock with it, the first time.

### Files

* The desktop is `/Home`. An icon stays where it is put; its place is an attribute of the file. Put beside another it snaps to it and the two are linked: drag any icon of a group and all of it goes along, also into a folder or the basket. Click the link between two to undo it; put together again they are linked again.
* Under icons a name has up to three lines, and a longer one is cut in its middle, so that its end stays in sight; lists and columns always show it whole. Settings has four sizes for their letters, down to Tiny, and three widths for the lines under icons. The fourth, Tile, makes icons as large as in the dock for files, with that dock's size, and the desktop a grid from edge to edge, which the tiles of that dock are in line with: an icon goes to the nearest free tile, and never under a dock that is always there.
* The three signs at the top of a folder window, or Command-1, 2 and 3, show it as icons, as a list or as columns. The list has the time of the last change, the size and the kind; click its head for the order, and again for the other way round. Columns have the folders above beside the one in sight: a click opens a folder in the next column, and the arrow keys go in and out. New windows are like the last one.
* Drop things on folders, folder windows and the basket, or on a Terminal to type their paths. If a name is taken, Files asks, and what is replaced goes to the basket.
* The strip along the bottom of a folder window is the volume's history: a dot for every layer and one for now. Click one to see the folder as it was. A red mark means the file is gone today, an amber one that it has changed. Drag a file out, or choose Bring Back, to have it again.
* Layers > Keep Layer keeps the whole volume as it is at that moment, up to ten times.
* Older versions: whenever a file in `/Home` is saved over, replaced or removed, by any program, what it held is kept. Layers > Older Versions (Command-T) opens a window that goes through them with the arrow keys or the dots along the bottom; Bring Back puts one in the file's place, and what was there becomes a version too. With nothing selected it shows the versions of everything that was in the folder, also of files that are gone. The Editor has it in its File menu.
* `open` opens a file or folder from any shell.

### Browser and StrataSphere

* Web pages in an X51 window: an address field that also searches, Back, Forward, Reload, links, forms, copy and paste. Files are saved in `/Home/Downloads` (up to 64 MB).
* There are two web browsers, with the same window. In the **Browser** the Mac draws the pages: the board has a device, the Porthole (`Sources/Mach5Core/Board/Porthole.swift`), behind which the Mac's own WebKit draws the page (`Sources/Mach5Web`). X51 sees it as `/dev/web`: it sends keys and clicks and gets pictures of it. In the Mach5's window the page itself is shown live, exactly where X51 has it; where something is in front of it, and while windows are moved, X51's picture is seen instead. X51's pointer is above both. Without a window the page is in a hidden one. The window, its controls and its menus are X51's.
* Only web addresses open; the Mac's files are out of reach. There are no tabs, a link that wants a new window opens in the same one, and files cannot be uploaded.
* **StrataSphere** has X51's own web engine (`X51/Web`), original C like the rest but for what runs the scripts. Where there is no Porthole, as on the Raspberry Pi, the Browser opens its pages in StrataSphere. Every window has a program `webpage` of its own that fetches, lays out and draws the page; one that fails takes no window along. So far it knows text, links, lists, style sheets (selectors, variables, media queries, `calc`, `::before` and `::after`), pictures, tables, floats, flexible boxes, grids, gradients, boxes that scroll, forms, cookies, things with a place of their own, and history. Text is drawn from real fonts (`Fonts.c`, `Glyphs.c`): X51 has some for web pages in `/System/Fonts` that are as wide as those of the Mac, letter by letter, so that lines break in the same places, with every weight, Greek, Cyrillic, Hebrew, Arabic, Chinese, Japanese and color emoji (`ColorGlyphs.c`), and a page's own are fetched and used (TrueType, OpenType, WOFF and WOFF2, `Woff.c`). Backgrounds can have several layers with linear, round and conic gradients; masks, `clip-path`, `background-clip: text`, shadows and filters work (`Backdrops.c`). Elements can be turned, scaled and tilted (`Turn.c`), look different under the pointer, and change on the way there: transitions and animations (`Moving.c`) draw only what looks different again, and stand still if Settings says that nothing is to move. Pictures are PNG, JPEG, GIF and WebP, read by X51's own code in the program that fetched them, so that a damaged one harms nothing; moving ones show their first picture. Drawings (SVG, `Drawing.c`) are made in the size they are shown in, so they are always sharp: those in a page and those that are files, with gradients, patterns, masks, filters, text and `<use>`, also from a file with many icons; markers, moving parts and text along a path are left out so far. Icons that are a color seen through a mask work too. Forms can be filled in with the mouse and the keyboard (Tab goes from field to field) and sent, except for files. Text on a page can be selected and copied. Cookies, which signing in needs, are kept for all windows in `/Home/.desktop/Cookies`, where only their owner can read them; parts of a page that come from other sites get none, and Page > Clear Cookies removes all. `webpage -t ADDRESS` prints a page's text in a Terminal, and what its scripts note as well.
* The scripts of X51's own pages are run by [QuickJS](https://github.com/quickjs-ng/quickjs) (`X51/Web/QuickJS`, unchanged, under the MIT licence there). What they find besides the language is X51's: the document and its elements, events, timers, requests, history, storage, observers and elements that pages make themselves (`Script.c`, and `Page.js`, which is JavaScript). Pages made with React, Vue, Svelte and Angular work. Another site's answers are only for a script if that site says so. What a site keeps on this computer is in `/Home/.desktop/Sites`, and Clear Cookies removes that too. A page is read and shown while it is still coming, and its sheets and scripts are asked for as soon as they are seen in it; its scripts run when all of it is there. A script that calculates for more than 10 seconds (30 on the PowerPC) is ended, and none keeps the user from leaving the page. Page > Run Scripts turns them off. WebAssembly runs (`Wasm.c`, an interpreter so far, without vectors), and so do workers, one after another with the page. Sound comes through AudioContext, from WAV and Opus files (`Sound.c`) and from scripts that make each sample themselves (AudioWorklet), as one channel. There are no shadow trees, WebSockets or IndexedDB yet, and the rules a page gives for its own scripts (Content-Security-Policy) are not followed yet. In the Terminal `js` runs JavaScript: a file, `-e TEXT`, or line by line.
* On Arm64, busy scripts become machine code (`X51/Web/Jit`): loops with numbers, arrays and typed arrays run 2 to 5 times as fast, calls, objects and text about as before. QuickJS's files stay as they are: `X51/Tools/addjit.py` makes a copy with a few hooks when X51 is built, and cuts what most instructions do out of QuickJS's own source. `./build.sh` begins by looking for a newer release of QuickJS (`X51/Tools/updatequickjs.py --automatic`); if there is one, it is brought here, tested with the web engine and committed, or the old one stays. The same by hand: `X51/Tools/updatequickjs.py`. With it the JIT adjusts itself: where QuickJS's source has changed, `X51/Tools/learnjit.py` tries the JIT's own way against QuickJS alone, on a Mac with an Apple processor, keeps what gives the same and was really run, leaves the rest to QuickJS, and remembers both in `X51/Web/Jit/Known`. A build with a QuickJS it has not met does the same. It writes no new machine code: what no longer fits is slower until somebody changes the JIT. `Tests/jit.sh` compares random programs with and without it, `Tests/jit.sh speed` measures; `make -C X51 PROCESSOR=Arm64 JIT=0` builds without.
* Scripts draw on a `<canvas>` (`Drawing.c`, `CanvasScript.c`) and, with WebGL 1 and 2, in space: pages made with three.js work, with lights, shadows, reflections, glass and glow, and look as in WebKit. On an Arm64 Mach5 Facet has Apple's GPU draw it, and on a Raspberry Pi 5 its [graphics chip](#its-graphics-chip) does. Where there is neither, the processor does all of it: `Shader.c` reads the programs a page gives for corners and pixels and makes steps of them that `ShaderRun.c` does for 64 pixels at once, and `GlDraw.c` does the rest. It is original code too. A shaded object 1000 pixels wide then gets about 15 pictures a second. The PowerPC is far too slow for it, so there pages are told that there is no WebGL. What canvases and WebGL cannot do yet: compressed textures, transform feedback, drawing off the page (`OffscreenCanvas`), and pictures of other sites as textures.
* The Browser runs the SH-4 processor of [CrazyTaxi](https://github.com/AgentiLoop/CrazyTaxi) (ct.gokart.games) in C instead of JavaScript (`X51/Web/Jit/Sh4.h`), if it is that very source. It was written after CrazyTaxi's `src/sh4.js` and compared with the SH-4 simulator of [crazy-taxi-decomp](https://github.com/consolesplayingconsoles/crazy-taxi-decomp) by Francesc Montserrat ([@fmontserrat](https://github.com/fmontserrat)), the complete decompilation of the Dreamcast game that CrazyTaxi depends on. See [Credits](#credits).
* Opus sounds in web pages are read by [libopus](https://opus-codec.org) 1.5.2 (`X51/Web/Opus`: the files a decoder needs, unchanged, under the BSD licence there).
* The fonts for web pages are not X51's: Arimo, Tinos, Cousine, Gelasio, Inter and Noto under the SIL Open Font License, TeX Gyre under the GUST Font License (LPPL) and DejaVu under its own; `X51/Files/System/Licenses` has them, and Brotli's MIT licence for its word list. `X51/Tools/trimfonts.py` made them smaller.
* The pop-up menus inside pages (`PageScripts.swift`) come from MacXT's GuestBrowserHost, under the MIT licence in `Sources/Mach5Web/LICENSE-GuestBrowserHost`.

### Editor and Settings

* A text file opened on the desktop comes up in the Editor. It has undo and redo, find, a clipboard shared with the Terminal, and wraps long lines. Files dropped on it are opened.
* X51 and the Mac have one clipboard, for text up to 4 MB: what is copied on one is pasted on the other with Cmd-V. In a Terminal `cat FILE > /dev/clipboard` copies a file and `cat /dev/clipboard` shows what is there. X51 looks at the Mac's text only when a program reads it, but any program in X51 may. Without the Mach5's window, and on the Raspberry Pi, X51 has a clipboard of its own.
* Unsaved text is kept as a draft every second. After quitting, a crash or a power cut it is back the next time the Editor starts. Saving replaces the file in one step.
* If a file changes while it is open, the Editor follows; if there are unsaved changes too, it asks before writing over it.
* Settings has a tab for each subject. Its Screen tab changes the display's resolution at once, and the Mac window with it. Unless it is kept within 15 seconds the old size comes back, with the windows where they were.
* Its Sound tab has the volume of all sounds, the beep, one of six (Ping, Pop, Frog, Funk, Tink and Basso, after those NeXTSTEP had, but X51's own), and a switch for each kind of sound: beeps, linking and unlinking, minimizing and expanding, and the window shade. Notices beep, and so does the bell character in a Terminal. Except for the window shade's the sounds are made at build time (`X51/Tools/buildsounds.c`). What a web page plays has its own volume.
* Its Network tab shows whether the Ethernet is connected, the addresses DHCP gave, and the frames received and sent.
* On a computer with Wi-Fi it has a Wi-Fi tab: the networks in reach with how strong they are and which want a password, and buttons to join one, to leave it, and to look again. If joining fails, X51 goes back to the network it was in before. **In the Mach5's window this is the Mac's own Wi-Fi:** joining or leaving a network there does so for the whole Mac. macOS asks once whether Mach5 may use the location, without which it tells no app the names of networks. The Mac remembers its networks itself, so X51 keeps no password there and joins nothing by itself at the start.
* On an M1 Mac it has a Bluetooth tab: the keyboards and mice that are paired, whether they are connected, and new ones in reach, with buttons to pair with one, to forget it, and to look again. The code to type on a keyboard is shown there. New devices are found after they are switched off and on again.
* Where X51 keeps the time itself, as on the Raspberry Pi, a Time tab shows it with the server it is from, and has all time zones: a click chooses one, and what is typed is looked for in their names.
* The other tabs have the backdrop, how far windows snap, the dock in the order of use, of names or your own, large text, the size and width of the names of files, whether things glide, and which programs a fresh desktop starts with. Changes take effect at once.
* The desktop is remembered: the windows open at the end come back at the next start, in the same places, sizes and order, with their folders, texts and web pages. A Terminal comes back with its text, what had scrolled away included, and a new shell in the same directory; a program that was running in it is not started again. The up arrow finds the commands of earlier times, which are in `/Home/.sh_history`. "Remember the desktop" on the Startup tab turns this off; then the programs chosen there start instead. The list is `/Home/.desktop/Desktop`. The Mach5's own window on the Mac comes back where it was too.

## Tests

The processor tests came with it from BeigeBox. Strata is run on the host against a model through thousands of random changes, and with the power cut at random writes, unflushed ones lost or torn. `ScreenTests` uses X51 by its display, keyboard and mouse alone. `AgentTests` has the agent with a model server that says what the test wants. `WebEngineTests` has X51's web engine lay out pages on the Mac, damaged ones too, and uses it in the Browser. `NetworkTests` has X51 on its cable with the gateway, with nobody there, and with damaged frames. `SystemTests` starts the real machine, runs X51's own checks (`X51/Files/System/Tests/system.sh`) both compiled and interpreted, restarts it, and stops it dead while files are changing.

## Credits

[crazy-taxi-decomp](https://github.com/consolesplayingconsoles/crazy-taxi-decomp) by Francesc Montserrat ([@fmontserrat](https://github.com/fmontserrat), [consolesplayingconsoles](https://consolesplayingconsoles.com)), the complete decompilation of the Dreamcast's *Crazy Taxi*, made with his [dc-decomp-kickoff](https://github.com/consolesplayingconsoles/dc-decomp-kickoff). The SH-4 processor in X51's browser (`X51/Web/Jit/Sh4.h`) was checked against its simulator, and so was the one in [CrazyTaxi](https://github.com/AgentiLoop/CrazyTaxi) that it was written after. He gave us his permission to use his work. None of its code is in this repository so far. Thank you, Francesc.

His terms, as he states them. For the toolset:

> Credit, never profit. If you use this decomp, please say where it came from and link to this repository and to [dc-decomp-kickoff](https://github.com/consolesplayingconsoles/dc-decomp-kickoff), whose tools it was made with, and don't make money from it or from anything built on it.

"This repository" is [crazy-taxi-decomp](https://github.com/consolesplayingconsoles/crazy-taxi-decomp). For the game itself:

> All credit for the game goes to the team that made it. Crazy Taxi and its publisher's trademarks belong to their owners, and this project is not affiliated with or endorsed by them.

StrataSphere's About window (Info > About) has a link to the game, [ct.gokart.games](https://ct.gokart.games/), and credits [@fmontserrat](https://github.com/fmontserrat) for the simulator the SH-4 engine was checked against.

## License

[MIT](LICENSE). QuickJS in `X51/Web/QuickJS` has its own, also MIT.
