# What the largest screen costs

`./measure.sh [ADDRESS]` after `./build.sh`: StrataSphere, X51's own browser, fills a display of 5120 x 2880 with
https://macxt.xcf.ai, which stands, is scrolled down and up, and has the pointer moving over it. First without a
window, as fast as the Mac can, then the same desktop in the app's window, behind the others.

![What was measured](Performance.jpg)

## Before Metal 4: 2026-12-23, commit f916255

Apple M4, macOS 27.3.1, Arm64 guest. Two runs, "first / second". Nothing else used more than half a processor when the
first began; tests of other projects ran at the end of the first and during the second.

### In the window, 10 seconds each

| | stands | scrolled down | scrolled up | pointer moves |
|---|---|---|---|---|
| Pictures a second on the screen | 60.0 / 59.9 | 56.1 / 54.6 | 57.8 / 57.7 | 60.0 / 59.7 |
| Processor, ms a second | 108 / 123 | 229 / 238 | 290 / 295 | 119 / 135 |
| Wakeups a second | 2376 / 2375 | 643 / 654 | 710 / 751 | 766 / 797 |
| In draw lists, ms a guest frame | 0.50 / 0.52 | 2.90 / 2.83 | 3.19 / 3.05 | 0.44 / 0.32 |
| Part of it waiting for the GPU's copies | 91 / 89 % | 83 / 82 % | 85 / 83 % | 89 / 82 % |
| Copied to the glass, Mpixels a picture | 2.04 / 2.02 | 10.35 / 10.29 | 11.23 / 11.27 | 2.03 / 2.03 |

The whole picture is 14.75 Mpixels. The page never rests: something on it moves in every picture. The processor's
milliseconds depend on the speed macOS lets it run at, up to five times between runs: compare only runs made in turns.

### Without a window

| | stands (10 s) | scrolled down (5 s) | scrolled up (5 s) | pointer moves (5 s) |
|---|---|---|---|---|
| Of the time there is for it | 19 / 17 % | 38 / 39 % | 43 / 43 % | 19 / 20 % |
| Longest frame, ms | 4.4 / 5.4 | 16.4 / 17.2 | 17.0 / 18.1 | 8.1 / 13.8 |
| Frames longer than a 60th of a second | 0 / 0 of 600 | 0 / 1 of 300 | 2 / 9 of 300 | 0 / 0 of 300 |
| In draw lists, ms a guest frame | 0.32 / 0.31 | 3.84 / 3.78 | 3.63 / 3.71 | 0.24 / 0.22 |
| Facet, ms waited for each run | 1.99 / 1.70 | 2.10 / 1.56 | 3.10 / 3.26 | 1.99 / 2.10 |

### Operations while the page is scrolled down, without a window (first run, 300 frames)

| | commands | Mpixels | ms |
|---|---|---|---|
| Fill | 6741 | 60 | 24.7 |
| Copy, processor | 299 | 34 | 2.9 |
| Blend | 1559 | 829 | 102.4 |
| SoftShadow | 1556 | 76 | 62.0 |
| Copy, GPU (only handing it over) | 599 | 8304 | 13.3 |
| Waiting for the GPU's copies | | | 899.1 |

So most of the time in the draw lists is spent waiting until the GPU has copied, not drawing.

## One Metal 4 queue: 2026-12-23, step 2

The glass, the large copies and Facet share one device and one MTL4CommandQueue; the GPU's programs are kept on the disk.
Measured in turns with e197f2b, the version before. Other programs were busy during some of the runs.

| In the window, each run | stands | scrolled down | scrolled up | pointer moves |
|---|---|---|---|---|
| Pictures a second, before | 60.0 / 60.0 / 59.9 | 52.8 / 56.2 / 54.7 | 56.2 / 55.7 / 58.1 | 60.0 / 60.0 / 60.0 |
| Pictures a second, Metal 4 | 59.8 / 59.5 | 57.4 / 56.4 | 58.1 / 57.3 | 59.8 / 59.9 |
| Processor, ms a second, before | 446 / 349 / 90 | 514 / 520 / 215 | 480 / 507 / 270 | 141 / 381 / 98 |
| Processor, ms a second, Metal 4 | 162 / 215 | 285 / 231 | 345 / 282 | 183 / 123 |
| In draw lists, ms a guest frame, before | 0.86 / 0.61 / 0.37 | 4.37 / 3.68 / 2.69 | 4.24 / 3.99 / 2.93 | 0.16 / 0.42 / 0.45 |
| In draw lists, ms a guest frame, Metal 4 | 0.57 / 1.05 | 3.21 / 2.94 | 3.32 / 2.95 | 0.39 / 0.38 |

No difference larger than that between two runs of the same version: the processor still waits for the same copies.
The first launch compiles 15 programs, and one more in the window; the launches after that compile none.

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
