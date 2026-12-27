# LG monitor timings read from the Raspberry Pi 5

## Evidence, 2026-12-26

HDMI 0 DDC returned 256 bytes from the connected monitor. Both 128-byte
blocks sum to zero modulo 256. The name descriptor is `LG HDR 4K`;
the product identifier is GSM / 0x7706. This does not identify a retail model.
HDMI 1 returned no EDID. The scan restored its saved controller registers;
no display mode was changed and the temporary diagnostic driver was removed.

The bytes below were decoded with `edid-decode`, built from the Android source
mirror's `android15-d4-release` branch (tree
`28baa939ad4736c6230bd99997b3dc264f1ebfcd`). Source:
`https://android.googlesource.com/platform/external/edid-decode/+/refs/heads/android15-d4-release/`.
The command was `edid-decode --check /tmp/mach5-lg-edid.hex`.

## Advertised input sizes, not tested X51 output modes

| Pixels | Refresh rates decoded from the EDID (Hz) |
| --- | --- |
| 640 × 480 | 59.940 |
| 720 × 480 | 59.940 |
| 720 × 576 | 50.000 |
| 800 × 600 | 60.317 |
| 1024 × 768 | 60.004 |
| 1152 × 864 | 60.000 |
| 1280 × 720 | 60.000 |
| 1280 × 800 | 59.810 |
| 1280 × 1024 | 60.020 |
| 1600 × 900 | 60.000 |
| 1920 × 1080 | 24.000, 30.000, 50.000, 60.000 |
| 2560 × 1440 | 59.951 |
| 3840 × 2160 | 24.000, 25.000, 29.981, 30.000, 50.000, 59.997, 60.000 |

Rates above are the decoder's nominal values; duplicate timing entries have
been consolidated. They are not measurements of the running HDMI signal.

**The preferred base-block timing is 3840 × 2160 at 59.997 Hz**, with a
533.250 MHz pixel clock, totals of 4000 × 2222, horizontal porches/sync
48/32/80 and vertical porches/sync 3/5/54, positive H and negative V sync.
The CTA block also advertises 3840 × 2160 at 60 Hz (VIC 97, 594 MHz), plus
2560 × 1440 at 59.951 Hz as a detailed timing.

There is an inconsistency: CTA marks 1920 × 1080 as native, while the base
block prefers 3840 × 2160. Do not use that CTA native flag alone to conclude
that this is a 1080p panel. The EDID does not independently prove the physical
panel's pixel count.

The decoder's strict conformity check **fails**, despite valid checksums:
missing Video Capability Data Block, advertised timings outside the base
range limits, and mixed native progressive resolutions. It also warns about
overscan defaults and duplicated serial-number fields. Those are properties
of the captured EDID, not evidence that the DDC read was empty.

## Why this does not yet fix X51 output selection

At commit `7e5b4f8`, `X51/Kernel/RaspberryPi/Display.c:429-446` gets the
firmware framebuffer size, allocates it and builds the desktop size list.
Its `listSizes` at lines 410-426 uses a fixed table, not EDID timings.
`GLASS_CAN_CHANGE` at line 37 is true only for Pi 4; `showPicture` at
lines 300-314 therefore does not request a new framebuffer size on Pi 5.
`placePicture` at lines 260-275 fits a desktop picture into the existing
framebuffer. Selecting a larger desktop there is not proof of a larger HDMI
output mode.

The previously observed 1920 × 1080 firmware framebuffer is therefore not
the monitor's maximum capability. Remaining work: establish a working
output-mode selection path and verify the actual HDMI timing after a change.
No 1440p or 4K output switch has been verified by this investigation.
Do not hardcode this monitor's timings as capabilities of other monitors.

At an actual 3840 × 2160 output, 1× would give 3840 × 2160 logical units;
2× would give 1920 × 1080 logical units. Scaling and HDMI timing are separate
choices. A 4K desktop downsampled into a 1080p framebuffer is not 4K output.

## Captured EDID

```text
00 ff ff ff ff ff ff 00 1e 6d 06 77 71 02 0c 00
01 20 01 03 80 3c 22 78 ea 3e 31 ae 50 47 ac 27
0c 50 54 21 08 00 71 40 81 80 81 c0 a9 c0 d1 c0
81 00 01 01 01 01 4d d0 00 a0 f0 70 3e 80 30 20
35 00 58 54 21 00 00 1a a3 66 00 a0 f0 70 1f 80
30 20 35 00 58 54 21 00 00 1a 00 00 00 fd 00 38
3d 1e 87 3c 00 0a 20 20 20 20 20 20 00 00 00 fc
00 4c 47 20 48 44 52 20 34 4b 0a 20 20 20 01 39
02 03 3b 71 4d 90 22 20 1f 12 03 04 01 61 60 5d
5e 5f 23 09 07 07 6d 03 0c 00 20 00 b8 3c 20 00
60 01 02 03 67 d8 5d c4 01 78 80 03 e3 0f 00 03
e3 05 c0 00 e6 06 05 01 52 48 5d 02 3a 80 18 71
38 2d 40 58 2c 45 00 58 54 21 00 00 1e 56 5e 00
a0 a0 a0 29 50 30 20 35 00 58 54 21 00 00 1a 00
00 00 ff 00 32 30 31 4e 54 48 4d 50 35 30 35 37
0a 00 00 00 00 00 00 00 00 00 00 00 00 00 00 df
```
