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
## Read-only HDMI register snapshot

`X51/Tools/hdmitiming.c` reads the programmed transmitter timing independently
of the firmware framebuffer query. It is an opt-in diagnostic, not an
installed startup driver. The diagnostic built with X51's Arm64 compiler and
was loaded on the real Pi 5, read through `/dev/hdmitiming`, then removed.
It makes no register writes.

Captured values:

| Register | HDMI 0 | HDMI 1 |
| --- | --- | --- |
| VID_CTL | 80010000 | 98010000 |
| HORZA | 0058c780 | 00100280 |
| HORZB | 0094002c | 00300060 |
| VERTA0 / VERTA1 | 05000438 | 020001e0 |
| VERTB0 / VERTB1 | 00000024 | 00000021 |
| MISC | 00000000 | 00000000 |
| SCHEDULER | 000cb00b | 000cb008 |

**HDMI 0 has 1920 × 1080 active dimensions programmed**, with equal field
registers and no pixel repetition. Horizontal active/front/sync/back values
are 1920/88/44/148 (2200 total). The vertical fields decode as 1080/0/5/36
(1121 total). The zero front porch is what was read; it is not silently
replaced with a conventional 1080p timing. This snapshot does not measure
pixel clock, refresh rate, transmitted frames, or receiver lock.

HDMI 1 has 640 × 480 active dimensions programmed. That does not prove a
second monitor is connected or receiving video: the earlier DDC scan returned
no EDID there. The enable bit alone is not a connection test.

Hardware-field references are the Raspberry Pi Linux `rpi-6.12.y` sources:
`drivers/gpu/drm/vc4/vc4_hdmi.c` (VC5 masks and BCM2712 timing callback),
`vc4_hdmi_regs.h` (VC6 register offsets), `vc4_regs.h` (vertical back porch
and video-enable bit), and `arch/arm64/boot/dts/broadcom/bcm2712.dtsi`
(register regions). Only hardware facts were used; no Linux driver code was
incorporated. The corresponding source URLs are:

```text
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/drivers/gpu/drm/vc4/vc4_hdmi.c
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/drivers/gpu/drm/vc4/vc4_hdmi_regs.h
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/drivers/gpu/drm/vc4/vc4_regs.h
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/arch/arm64/boot/dts/broadcom/bcm2712.dtsi
```

`Tests/hdmi-timing.c` passed nine host fixture cases under AddressSanitizer
and UndefinedBehaviorSanitizer, with warnings treated as errors. Fixtures
cover the captured HDMI0 values, synthetic 4K, repetition, invalid dimensions,
unequal fields, inaccessible registers, HDMI1 addressing, and wrong-board
rejection. The test exposes no register-write function. Synthetic 4K decoding
is **not** a successful hardware mode switch.

The next step remains an output-selection path with verified clock and scanout
configuration. No display mode was changed by this diagnostic, and no real
1440p or 4K output switch has been verified.



## Capture-based detailed timing selection

Cycle 3 adds `X51/Tools/edidtimings.c`, a standalone capture inspector and
candidate selector. It is not wired into the kernel or Settings and does not
change the current output. Build on the Mac with clang, or with X51's Arm64
compiler; pass a binary EDID file, optionally followed by width and height.

The tool selects the first supported detailed descriptor matching those
pixels, preserving base-block order rather than using the CTA native flag.
For the exact capture below, both the host build and the X51-compiled program
run on the real Pi returned:

| Requested pixels | Selected pixel clock | Horizontal active/front/sync/back | Vertical active/front/sync/back |
| --- | --- | --- | --- |
| 3840 × 2160 | 533,250,000 Hz | 3840/48/32/80 | 2160/3/5/54 |
| 2560 × 1440 | 241,500,000 Hz | 2560/48/32/80 | 1440/3/5/33 |

The file used on the Pi was copied from this recorded capture, **not freshly
read from DDC**. Running the inspector there tests the compiled program, not
HDMI output. Temporary program/capture files were removed after the run.

Validation covers the header, supported EDID version, full block count,
checksums, CTA data/descriptor boundaries, nonnegative porches, and candidate
capacity. Interlaced, stereo, bordered and non-separate-sync detailed timings
are skipped. Unknown extension kinds are counted and skipped. The inspector
is deliberately incomplete: it does not expand VIC-only, established or
standard timings, and does not validate monitor ranges, link bandwidth,
colour format or board clock limits. A missing candidate is not proof that
the monitor lacks that resolution. No monitor-specific timings are compiled
into the tool.

`Tests/edid-timings.c` passed 31 fixture cases and 50,000 deterministic malformed
captures with AddressSanitizer, UndefinedBehaviorSanitizer and warnings as
errors. The tool also built with X51's compiler. Its four detailed descriptors
match the recorded decoder results, including both 4K rates. Field layouts
were cross-checked against these pinned primary sources (hardware-format
facts only, not copied driver implementation):

```text
https://raw.githubusercontent.com/torvalds/linux/v6.12/include/drm/drm_edid.h
https://raw.githubusercontent.com/torvalds/linux/v6.12/drivers/gpu/drm/drm_edid.c
```

**Required after cycle 3:** a live EDID path feeding mode selection, validation
of the Pi's clock/link/scanout configuration, coordinated output switching and
rollback, and verification of a real 1440p or 4K signal. Cycle 4 below adds
live acquisition for the standalone selector only; the overall goal remains unmet.

## Live DDC feeding the selector (cycle 4)

`X51/Tools/hdmiedid.c` is an opt-in loadable driver, not installed at startup.
On loading it captures each HDMI port once; `/dev/hdmiedid0` and
`/dev/hdmiedid1` return binary snapshots directly usable by `edidtimings`.
Reload to refresh a snapshot. This is a live acquisition path for the candidate
selector, not integration into Settings or kernel output-mode selection.

Both tools built with X51's Arm64 compiler. On the real Pi, the selector read
`/dev/hdmiedid0` directly and selected 3840 × 2160 at 59.997 Hz and
2560 × 1440 at 59.951 Hz, with the clocks and porches in the table above.
Two fresh 256-byte captures matched each other and the recorded EDID below;
both checksums were zero modulo 256. HDMI1 returned a read error, not
fabricated capabilities. The first before/after timing comparison reused a
load-time snapshot and was invalid. The check was repeated by removing and
reloading the timing diagnostic on each side of a fresh DDC acquisition.
All reported HDMI0 values matched, including 1920 × 1080 active dimensions.
HDMI1 timing fields matched, but VID_CTL changed from 98010000 to 98090000;
the cause was not established. This is not evidence that every HDMI register
was unchanged. Temporary drivers were removed, their absence checked with
`driver list`, and all uploaded files removed. No card flashing or deliberate
output-mode switch occurred.

The driver performs DDC controller writes to send byte-offset requests and
read replies. It does not write HDMI timing, clock or scanout registers.
It saves and restores the five configuration/transmit registers it changes;
transaction status is cleared and receive-data registers are not restored.
Busy/inaccessible controllers and interrupt-enabled ownership are rejected.
There is no arbitration with a firmware master: use only as an opt-in
acquisition tool while no other DDC owner is active, not as a periodic poller.
Transactions busy-wait for at most 100 ms each without yielding; failed
captures expose an error rather than a partial EDID. Header/checksum failures
are rejected. Only a base block plus one extension is supported; additional
extensions return an error rather than being silently dropped. E-DDC segment
addressing and hotplug handling remain unimplemented.

`Tests/hdmi-edid.c` passed 49 host fixtures with AddressSanitizer,
UndefinedBehaviorSanitizer and warnings as errors. The model covers both
ports, one/two-block reads, partial userspace reads and EOF, every transaction
failing by NACK or timeout, every saved-register probe failing, busy and
interrupt-owned controllers, invalid headers/checksums, too many extensions,
wrong-board rejection and publication errors. It checks configuration
restoration on success/failure and restricts writes to the DDC register set.
Mock restoration checks are not a physical bus-recovery or concurrency test.

The four references were opened with `web.run` during this cycle's final
verification, after the live tests. In `i2c-brcmstb.c`, lines 14–68 define
the eight-word data banks, control/status bits and register order used here.
In `bcm2712.dtsi`, lines 175–179 and 310–328 establish the address translation
and DDC regions, yielding 0x107d508200 and 0x107d508280.
These are hardware-field checks, not proof of safe concurrent ownership.

```text
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/drivers/i2c/busses/i2c-brcmstb.c
https://raw.githubusercontent.com/raspberrypi/linux/rpi-6.12.y/arch/arm64/boot/dts/broadcom/bcm2712.dtsi
```

For the pinned Linux v6.12 EDID references above, `drm_edid.h:63–85` and
`drm_edid.c:3344–3351` agree with the active/blanking, sync offset/width and
polarity fields in `edidtimings.c:26–39`. Earlier cycle-3 completion and the
initial cycle-4 draft asserted web checks before retained tool evidence
supported them. Those assertions were premature; this final verification
supplies the source-access evidence. No Linux implementation was copied.

Next is a validated clock/link/scanout mode-switch path with rollback and
actual receiver/output verification. Neither the new live acquisition nor
the prior capture selector implements that. The overall display goal remains
unreached; selecting a candidate is not switching the HDMI output.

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

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
