# Game Changer for X51

Native launcher: `/Apps/GameChanger`, built for PowerPC and Arm64.

## Run and display modes

From the X51 terminal:

- `/Apps/GameChanger` uses the saved display mode (widescreen initially).
- `/Apps/GameChanger --widescreen` fills the display.
- `/Apps/GameChanger --letterbox` centers an undistorted 16:9 viewport. Taller displays get top/bottom bars; wider displays get side bars.
- `/Apps/GameChanger --check-layout` checks 19 resolutions in both modes, from 640×480 through 5120×2880.

**L** changes and saves the mode. Command-line overrides affect that launch; pressing L saves a new preference. Display changes resize the running launcher. Artwork stays square; background images are cropped to fill rather than distorted.

Implementation: `X51/Apps/GameChanger.c:101–145,176–195,390–394,463–491` (`makeLayout`, `changedSize`, `toggleLetterbox`, `checkLayouts`, and launch options).

## Controls

| Input | Action |
| --- | --- |
| Left / Right | Previous / next carousel item; wraps between pages |
| Down / Return / Space | Activate the selected carousel item |
| Up / Backspace | Return home, or leave grid mode |
| Escape | Toggle actual cursor visibility and pointer-selection mode |
| G | Toggle grid |
| L | Toggle and save 16:9 letterbox mode |
| Command-V | Open the native VCS browser |
| Command-A | Open the native Arcade browser |
| Command-D | Open the section Dreamcast |
| Command-P | Open the section PlayStation 2 |
| Q / Command-Q | Quit |
| Pointer movement, cursor hidden | Accumulate horizontal movement toward previous / next selection |
| Pointer click, in pointer mode | Activate an item, a page's dot or an arrow |
| Horizontal drag, in pointer mode | Change carousel selection |
| Right mouse button | Back |
| Middle mouse button | Activate carousel selection |
| Mouse wheel | Change carousel selection, or scroll the grid vertically |

Navigation mode starts with the cursor hidden. Visibility is focus-scoped: launching another application restores its cursor, returning to the launcher hides it again, and quitting restores the desktop cursor. Escape switches between the two input modes. Vertical-only pointer events preserve horizontal progress in either direction; the selection threshold is 175 points.

**VCS** and **Arcade** buttons are visible at the bottom right in both carousel and grid modes, inside the widescreen or letterbox viewport. Press **Escape** to show the pointer, then click either button; **Command-V** and **Command-A** also work with the pointer hidden. The shortcuts are printed on the buttons. These controls are an intentional X51 addition to the supplied presentation.

The carousel halo follows the selected item even while the pointer is visible. Arrow keys and moving the pointer away from cards no longer clear it (`X51/Apps/GameChanger.c:211–221`).

In grid mode, switch to pointer mode to click entries. Of the first 20 catalog items, those with something behind them are displayed; entries without an explicit action do not navigate to sections from the grid.

## X51 launch mappings

| Supplied entry / shortcut | X51 behavior |
| --- | --- |
| Safari | Launch `/Apps/Browser` |
| Arcade64 | Launch `/Apps/Arcade` from the carousel |
| Command-A | Launch `/Apps/Arcade` |
| Command-V | Launch `/Apps/VCS` |
| Dreamcast, in Console; Command-D | Open the section with Dcast and its games |
| PlayStation 2, in Console; Command-P | Open the section with PS2 and its games |
| Quit | Close the launcher |
| Restart / Power | Require a second activation, then request restart / power-off |
| Sleep | Explain that sleep is unavailable |

Cards with nothing behind them are hidden, in the carousel and in the grid: makers and consoles without games, BigPEmu (it needs Wine), the catalog's own Pac Man, whose place the folders have taken, and any section left empty by that, such as Computer (`leadsSomewhere` and `hideEmpty` in `X51/Apps/GameChanger.c`).

## The emulators' games

The launcher has no list of games. It asks each emulator, `--list-launcher-games`, at its start and again whenever one comes back to it, without waiting for the answer; if something has changed the cards are made again and the chosen one stays chosen. Each line has a game's identifier, its title, the folder it is in and that one's picture, with tabs between; without the last two it is in none. Another emulator needs a line in `programs` in `X51/Apps/GameChanger.c`, with its icon and the section where its folders and loose games are, and has to understand `--list-launcher-games`, `--config FILE` and `--configure FILE`.

At first every game is shown but for others' copies, which are those whose maker in `X51/Arcade/Games` is `bootleg` or `hack`. The emulator can be told otherwise: **Show in Game Changer** beside a game in Arcade, VCS, Dcast or PS2, and **Show all in Game Changer** beside a folder or archive, which takes all out if all are there and otherwise puts all in. Games that are left out are grey in the emulator's list and still play there. What somebody chose is kept, a line for a game and with a + before it if it is shown, in `/Home/GameChanger/Hidden/Arcade`, `/Home/GameChanger/Hidden/VCS`, `/Home/GameChanger/Hidden/Dcast` and `/Home/GameChanger/Hidden/PS2` (`X51/Toolkit/Launcher.c`); `--list-games` still names all.

Each folder right in `/Home/Arcade`, `/Home/VCS`, `/Home/Dcast` or `/Home/PS2` is a section with all that is in it, however deep, and so is each `.zip` archive right in `/Home/Arcade`; an archive in a folder is part of that folder. Its card has the folder's name, without `.zip`, and is in Arcade, in Atari, in Dreamcast or in PlayStation 2, and in the grid. A game that is in no folder is beside those cards, and one that is in two folders is in both sections. Nothing about them is in the launcher: a folder that is added, renamed or left without shown games changes the cards.

A Dreamcast's disc is several files, so a folder with one disc (`.gdi`, `.cue` or `.iso`) is no section but that game, with the folder's name; `.bin` files beside a disc are its tracks and not listed:

```
/Home/Dcast/Paper Airplane.bin             a game beside the cards of the folders
/Home/Dcast/Crazy Cars/disc.gdi, track...  the game Crazy Cars, beside them too
/Home/Dcast/Racing/Fast Cars/disc.gdi ...  the section Racing with the game Fast Cars
```

For PS2 it is the same with `.iso` and `.bin`. The ROMs of consoles in `/Home/PS2` are no games and are not listed; if there is one, there or in `/System/PS2`, **PS2 Browser** is a game too: what the console itself shows without a disc.

A folder's card and its games have the Pac-Man's picture if all in it are for that board or have its name, and otherwise the emulator's. **Picture in Game Changer** beside the folder or archive in the emulator gives it another: Choose... asks for the path of an SVG, PNG or WebP file, a file can be dropped on the window, and Usual takes it away again. `webpage -p FILE TO` makes a square of 512 points of it with the web engine's readers, with the whole picture in its middle, which is kept in `/Home/GameChanger/Pictures` under a number made of the folder's path; so the file itself is not needed afterwards, and a folder that is renamed has the usual picture again.

A game's name is shown without what is in brackets if no other in its section has the same name; what is still too long for its card ends after a whole word with three dots (`shortenNames` and `fitName`).

A section of up to ten pages has a dot for each. One with more has the page's number between two arrows, which can be clicked.

A program that is running already is not started again: its card leads to it. An emulator's card leads to the emulator whatever it is playing. A game's card leads to the game if it is being played, and otherwise the running emulator plays it in place of the one before (`launch` in `X51/Apps/GameChanger.c`, `hearLauncher` in `Arcade.c`, `VCS.c`, `Dcast.c` and `PS2.c`, over the ports "Arcade", "VCS", "Dcast" and "PS2").

Launching an application hides the launcher; its exit callback restores the launcher and its selection. These mappings do not install ROMs, Wine, or additional emulators. Native game launch, fullscreen input and return are tested using the original Lamp arcade diagnostic and Lane Catch VCS fixture, not downloaded commercial games. Command-F toggles fullscreen in those native applications; Command-Q closes them and returns to Game Changer.

## Presentation

The launcher uses the supplied catalog, background/logo/icons, imported sizing profiles and rasterized Avenir Next labels. Carousel highlights blend white over the backdrop rather than replacing it with translucent pixels. Inactive labels are blue; page slides take 0.6 seconds and section fades take 0.75 seconds.

Startup has a 0.5-second linear fade from black and independently staggered card springs. The springs use the original startup parameters: 0.1–0.2-second delays, 25–75-point upward displacement (scaled to the native layout), 1.75-second response and 0.5 damping fraction. Native drawing stops the spring after four seconds per card. This is an explicit damped-spring implementation, not SwiftUI's animation engine.

Grid labels use 18-point system text, at most two centered lines, imported at 2x resolution. Cells center the icon/label stack using its rendered text height and a scaled seven-point gap. Cells retain the original 160×192 size, 26-point column gap, 16-point row gap and 32-point outer padding when the viewport is at least 968 points wide. Narrower viewports scale down to keep all five columns accessible; short viewports scroll vertically. Selection stays on the last clicked cell rather than following hover.

Reference startup behavior: `../GameChanger/Sources/GameChanger/App/AppDelegate.swift:70–94` and `../GameChanger/Sources/GameChanger/Views/Components/AppIconView.swift:93–110`. Native implementation: `X51/Apps/GameChanger.c:196–224,336–341,504–509`. Grid rendering: `X51/Tools/importgamechanger.swift:70–91` and `X51/Apps/GameChanger.c:225–252`.

## Importing the supplied assets

On macOS, from the Mach5 repository root:

```sh
swift X51/Tools/importgamechanger.swift ../GameChanger/Sources/GameChanger
./build.sh
```

The importer reads `Resources/app_items.json`, `Resources/gamechanger-ui.json`, and the supplied background, logo and SVG icons. It writes:

- `X51/Apps/GameChangerCatalog.h` — compiled catalog and sizing profiles.
- `X51/Files/System/GameChanger/Artwork` — packed raster artwork and text.
- Copies of both JSON inputs beside the artwork archive.

The importer requires Avenir Next, AppKit and SwiftUI. JSON files are import inputs, not live runtime configuration: reimport and rebuild after changing the source catalog or sizing. No music or games are downloaded by the importer.

## Verification

Run these **serially**, from the repository root, after `./build.sh`:

```sh
swift test -c release --filter GameChangerTests
Tests/arm64.sh GameChangerTests
swift test -c release --filter ArcadeTests.testLauncherPlaysNativeGamesAndReturns
Tests/arm64.sh ArcadeTests/testLauncherPlaysNativeGamesAndReturns
```

The Arm64 script requires a slash between class and method; a dot selects no tests.

The launcher regression tests cover:

- 38 layout checks; launch, artwork, carousel section navigation, letterbox toggling and quit.
- Browser launch and return, including cursor visibility.
- 2560×1080 pillarboxing, 2560×1440 HiDPI, and live resolution rollback to 1280×800.
- Black grid background, action semantics, retained click selection, bounded scrolling, label placement and saved letterbox preference.
- Native VCS and Arcade browser round trips in both layouts.
- Highlight blending, including antialiased corners, without darkening the backdrop.
- Left/right movement with interleaved vertical-only events, preserving progress until 175 points.
- Startup animation without input and stable card pixels after settling, in both layouts.
- Persistent carousel highlight after arrow keys in pointer mode and movement away from cards.
- Ten pages with dots, more with arrows, and lists that change while the launcher is open.
- Visible VCS/Arcade button labels and shortcut hints, click-launch-return and retained layout in carousel/grid and widescreen/letterbox modes.

All ten launcher tests passed on both PowerPC and Arm64 on December 27, 2026 after adding the persistent highlight and visible game controls. The additional gameplay test opens Arcade and VCS from each launcher layout, plays the local fixtures with held directional input, toggles fullscreen and verifies return to the unchanged launcher. That gameplay test passed on both processors earlier on the same date; it was not rerun for the visible-controls change.

Tests use temporary copies of built disk images (`Tests/Mach5CoreTests/DesktopTestCase.swift:29–39`; `Tests/Mach5CoreTests/ArcadeTests.swift:248–309`), not the user's live desktop image.

## Fidelity boundaries

The native functionality above is implemented and tested. **Pixel-exact parity with the macOS app is not certified.** Specifically:

- No side-by-side screenshot or pixel-difference validation against the original has been completed.
- Native startup fades from black; the original fades its transparent window over the underlying desktop. Spring parameters match the reference, but SwiftUI's exact interpolation is not reproduced or visually certified.
- Typography rasterization, clock spacing and layout on unmatched resolutions have not been visually certified.
- Startup sound is not included.
- macOS-only application/system actions are replaced by the X51 mappings above. Screen recording, camera and microphone shortcuts are not ported.
- Gameplay tests establish the launcher integration with the fixtures, not compatibility with every commercial ROM.
- Trackpad behavior is covered by synthetic pointer-event regression tests; physical trackpad feel has not been manually verified.

Passing these tests establishes the listed native behaviors and display checks, not complete visual or emulator parity.

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
