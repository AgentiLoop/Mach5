# Game Changer for X51

Native launcher: `/Apps/GameChanger`, built for PowerPC and Arm64.

## Run and display modes

From the X51 terminal:

- `/Apps/GameChanger` uses the saved display mode (widescreen initially).
- `/Apps/GameChanger --widescreen` fills the display.
- `/Apps/GameChanger --letterbox` centers an undistorted 16:9 viewport. Displays taller than 16:9 get top/bottom bars; wider displays get side bars.
- `/Apps/GameChanger --check-layout` checks 19 resolutions in both modes, from 640×480 through 5120×2880.

**L** changes and saves the mode. Command-line overrides affect that launch; pressing L saves a new preference. Display changes resize the running launcher. Artwork stays square; background images are cropped to fill rather than distorted.

Implementation: `X51/Apps/GameChanger.c:99–137,169–187,344–348,401–437` (line positions may change with later edits).

## Controls

| Input | Action |
| --- | --- |
| Left / Right | Previous / next carousel item; wraps between pages |
| Down / Return / Space | Activate the selected carousel item |
| Up / Backspace | Return home, or leave grid mode |
| Escape | Switch between pointer selection and movement-driven carousel navigation |
| G | Toggle grid |
| L | Toggle and save 16:9 letterbox mode |
| Q | Quit |
| Pointer click, in pointer mode | Activate an item or page indicator |
| Horizontal drag, in pointer mode | Change carousel selection |
| Right mouse button | Back |
| Middle mouse button | Activate carousel selection |
| Mouse wheel | Change carousel selection, or scroll the grid vertically |

Escape currently changes input behavior and the hint, **not actual cursor visibility**. In grid mode, switch to pointer mode to click entries. The first 20 catalog items are displayed; entries without an explicit action do not navigate to sections from the grid.

## X51 launch mappings

| Supplied entry | X51 behavior |
| --- | --- |
| Safari | Launch `/Apps/Browser` |
| Arcade64 | Launch `/Apps/Arcade` from the carousel |
| Pac Man | Launch `/Apps/Arcade puckman` |
| Quit | Close the launcher |
| Restart / Power | Require a second activation, then request restart / power-off |
| Sleep / BigPEmu | Explain that sleep / Wine is unavailable |
| Other unconfigured entries | Show a notice in the carousel; no action in the grid |

Launching an application hides the launcher; its exit callback restores the launcher. These mappings do not install ROMs, Wine, or additional emulators. Browser launch/return is covered by regression tests; actual arcade game execution is not covered by these tests.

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

The importer requires Avenir Next and AppKit. JSON files are import inputs, not live runtime configuration: reimport and rebuild after changing the source catalog or sizing. The importer does not download games or music (`X51/Tools/importgamechanger.swift:1–89`).

## Verification

Run these **serially**, from the repository root, after `./build.sh`:

```sh
swift test -c release --filter GameChangerTests
Tests/arm64.sh GameChangerTests
```

The four regression tests cover:

- 38 layout checks; launch, artwork, carousel section navigation, letterbox toggling and quit.
- Browser launch and return.
- 2560×1080 pillarboxing, 2560×1440 HiDPI, and live resolution rollback to 1280×800.
- Black grid background, grid action semantics, retained click selection, bounded vertical scrolling, browser launch from the grid and saved letterbox preference.

Tests run on temporary copies of the built disk images (`Tests/Mach5CoreTests/DesktopTestCase.swift:29–39`), not the live images.

## Parity status and remaining work

This is a working native port, **not a verified pixel-exact replica**. It uses the supplied catalog, original background/logo/icons, imported sizing profiles and rasterized Avenir Next labels; the carousel includes white selection highlighting, blue inactive labels, page slides and section fades.

Grid labels now use the original SwiftUI text settings: 18-point system font, at most two centered lines, imported at 2x resolution. The importer additionally requires SwiftUI. Native cells center the icon/label stack using its rendered text height and a scaled seven-point gap. Regression checks cover label visibility and vertical centering (`X51/Tools/importgamechanger.swift:70–91`, `X51/Apps/GameChanger.c:224–237`, `Tests/Mach5CoreTests/GameChangerTests.swift:83–89`).

Cells retain the original 160×192 size, 26-point column gap, 16-point row gap and 32-point outer padding when the viewport is at least 968 points wide; narrower viewports scale down to keep all five columns accessible. Short viewports scroll vertically. Selection stays on the last clicked cell rather than following hover.

Known differences still requiring work:

* No side-by-side screenshot or pixel-difference validation against the original macOS app.
* Original spring/bounce animations and startup window fade are not reproduced.
* Cursor hiding is not implemented.
* Typography rasterization, clock spacing and layout on unmatched resolutions have not been visually certified.
* Startup sound is not included.
* macOS-only application/system actions are replaced by the limited X51 mappings above.

The original grid is defined in `../GameChanger/Sources/GameChanger/Views/Main/GameGridView.swift:8–104`; the native geometry and drawing are in `X51/Apps/GameChanger.c:210–237`. Passing the regression tests establishes the listed behavior and display checks, not complete visual or emulator parity.
