# X51 on Raspberry Pi 5: GPU acceleration priorities

## Executive recommendation

Prioritize removing pixel copies and CPU raster work, not raising clocks first. The proposed destination is: applications render into GPU-accessible surfaces; the compositor uses V3D for effects that require rendering; the display controller scans out completed buffers, with hardware composition where feasible.

**This is a ranked engineering shortlist, not a benchmark result.** Rankings estimate opportunity for a graphics-heavy desktop, conditional on the bottleneck described in each item. No Pi timing data establishes the order or numerical FPS gains. The candidates overlap and their gains must not be added together.

Scope: source review from the supplied session excerpts plus primary-source internet research. No source implementation, build, hardware benchmark, clock change, or deployment was performed for this report. Local line references describe the reviewed snapshots, not a fresh audit of every project file.

## Hardware and software distinction

Pi 5 uses V3D 7.1. Mesa separates V3D rendering from VC4 display support even on Pi 5. Therefore, issuing native GPU rendering commands and controlling scanout are different jobs. A GPU copy into a firmware framebuffer is accelerated presentation, but it is not zero-copy scanout. [S1]

The Linux HVS implementation describes hardware scaling, colorspace conversion and composition into the display pipeline. Its plane implementation represents layers scanned out by HVS. These are references for a proposed X51 display backend, not libraries that can simply be enabled in a bare-metal OS. Use generation-specific definitions, not old Pi VC4 register assumptions. [S2, S3, S6]

## What X51 already has

Do not count the following as new optimization proposals:

- Native V3D command submission and compute dispatch: `X51/Gpu/gpu.c:975–999,1050–1093`.
- Shared GPU-visible allocations: `X51/Web/GpuCard.c:23–24,130–152`; shared-memory holding in `X51/Gpu/gpu.c:858–875`.
- Asynchronous rendering and interrupt-driven waiting: `X51/Gpu/gpu.c:930–953,1153–1172`.
- Overlap of a following job's binning with rendering: `X51/Gpu/gpu.c:1025–1047,1067–1077`.
- Same-target render-pass grouping: `X51/Web/GpuCard.c:1–7`.
- GPU copying to the firmware framebuffer: `X51/Gpu/gpu.c:1326–1364,1404–1477`.
- A firmware request for the maximum GPU clock, followed by a measured-rate query: `X51/Gpu/gpu.c:405–417`. This does not establish the sustained operating frequency under load.

The CPU drawing path still invokes `prismExecute` and copies changed areas to the framebuffer (`X51/Kernel/RaspberryPi/Display.c:365–398`). Toolkit lines and arcs also perform CPU pixel loops (`X51/Toolkit/Drawing.c:143–185`). These facts do not establish how frequently a particular workload takes those paths.

## Top ten candidates, ranked by expected opportunity

### 1. True scanout buffers and vblank-synchronized page flips

**Expected opportunity: very high for presentation/copy-bound workloads. Difficulty: high.**

Render into display-compatible buffers and switch the display to a completed buffer instead of copying it into the firmware framebuffer. Start with a fullscreen opaque surface; add general compositor output afterward. HVS planes provide the reference model for framebuffer scanout. [S2, S3]

**X51 evidence:** each presented tile is currently read from the source and stored to both the `shown` surface and framebuffer (`X51/Gpu/gpu.c:1326–1335`). Presentation also waits and splits work around the beam (`:1444–1477`).

**Expected benefit:** remove the eligible presentation-copy stage, not the original rendering or the display's own memory reads. No whole-frame multiplier is known.

**Acceptance:** correct colors and pitch, stable buffer lifetime, completion before scanout, no tearing, and lower presentation time. Preserve screenshot and CPU-reader behavior before eliminating the shadow surface. V3D addressability does not automatically imply display addressability. [S4]

### 2. GPU backend for the remaining CPU 2D rendering and composition

**Expected opportunity: very high when CPU rasterization dominates. Difficulty: high.**

Translate eligible fills, blends, gradients, scaled surfaces and vector primitives into batched V3D work. Keep small-operation and unsupported-operation fallbacks. This extends existing acceleration; it does not introduce the first GPU driver.

**X51 evidence:** CPU raster dispatch in `X51/Kernel/RaspberryPi/Display.c:365–398`; toolkit submission through `x51Draw` in `X51/Toolkit/Drawing.c:81–92`; direct CPU line/arc rasterization in `:143–185`. Existing native command generation is described in `X51/Web/GpuCard.c:1–7`.

**Expected benefit:** replace CPU pixel loops for qualifying work. A large raster microbenchmark improvement would not imply the same desktop improvement. Validate with per-operation CPU time and total frame time. V3D's tiled rendering and compute engines are documented in [S4].

### 3. HVS composition of eligible windows and scaled layers

**Expected opportunity: high for moving/scaled opaque windows. Difficulty: high; depends on display ownership from #1.**

Use display layers for suitable surfaces rather than repainting a combined desktop whenever their positions change. Reserve V3D composition for effects or layer configurations the display hardware cannot represent. HVS supports scaling and compositing, but actual resource and format limits must be checked. [S2, S3]

**X51 evidence:** window-frame copying and deferred contents-copy bookkeeping appear in `X51/Programs/windowserver.c:451–509`; CPU fallback scaling is in `X51/Kernel/RaspberryPi/Display.c:186–223`.

**Expected benefit:** eliminate selected composition passes. Moving a layer can become a display-state update instead of rerasterizing its pixels. Bandwidth, transparency, clipping, and display-list capacity remain constraints. This benefit overlaps #1 and #2.

### 4. Keep surfaces GPU-owned between producer, compositor and presentation

**Expected opportunity: high when ownership changes and readbacks dominate. Difficulty: medium–high.**

Extend existing shared allocations into explicit CPU/GPU ownership and fence tracking. Avoid CPU access to completed GPU output unless a consumer actually requires it; keep persistent, pinned mappings for long-lived presentation surfaces.

**X51 evidence:** shared slabs already exist (`X51/Web/GpuCard.c:130–152`), but uploads can wait for all work and readbacks can copy (`:108–119`). Presentation rebuilds mappings and settles source/destination rows (`X51/Gpu/gpu.c:1378–1399`) and settles shown rows afterward (`:1476`).

**Expected benefit:** fewer copies, waits and cache-maintenance operations. Measure each separately. Shared memory is not proof of coherence: retain the barriers and visibility transitions required by the actual hardware. Linux documents distinct V3D and display allocation considerations. [S4]

### 5. Batch presentation regions and amortize job setup

**Expected opportunity: medium–high for many dirty rectangles. Difficulty: medium.**

Submit compatible regions together, or chain their command work so completion and cache transitions occur only at necessary boundaries. Preserve correctness for overlapping regions. Avoid merging sparse damage into a huge rectangle that moves more pixels than it saves in submission overhead.

**X51 evidence:** `bringRows` builds region lists, then serially starts, waits for and settles each region (`X51/Gpu/gpu.c:1404–1429`). Existing WebGL pass batching is already described in `X51/Web/GpuCard.c:1–7`.

**Expected benefit:** fewer per-region submissions and waits, especially for small updates. Test equal total dirty area with one, several and many rectangles. Completion/fence handling is part of the V3D scheduling model. [S4]

### 6. Remove diagnostic-only per-register delays from a validated production path

**Expected opportunity: medium overall; potentially high for tiny jobs. Difficulty: medium, correctness-sensitive.**

Separate diagnostic MMIO checking from normal submission only after identifying which waits are genuinely hardware-required. Do not blindly delete delays, memory barriers or bus-error handling.

**X51 evidence:** `writeChecked` imposes a 3-microsecond wait on each wrapped write; both read and write accesses invoke bus checks (`X51/Gpu/gpu.c:106–139`).

**Quantifiable bound:** eliminating N unnecessary waits removes a nominal `3 × N` microseconds of requested delay, plus any independently measured diagnostic overhead. This is arithmetic on the reviewed code, not a measured Pi gain. For example, 100 eligible writes account for 300 microseconds of requested waits.

**Acceptance:** compare submission time, bus faults, rendered results and long-run stability on the same Pi. Keep diagnostics available for bring-up and fault investigation.

### 7. Refine resource dependencies and scheduling without draining unrelated work

**Expected opportunity: medium when CPU/GPU bubbles dominate. Difficulty: medium–high.**

Use resource-specific completion rather than global waits where correctness allows; retain bounded interactive latency. Consider multiple reusable frame resources so the CPU can prepare the next frame without overwriting work in flight.

**X51 evidence:** asynchronous queues and overlap already exist (`X51/Gpu/gpu.c:1025–1077,1153–1172`). Remaining serialization includes `waitForAll` before non-draft uploads (`X51/Web/GpuCard.c:108–113`) and blocking window-target jobs while beam chasing (`X51/Gpu/gpu.c:1119–1121`).

**Expected benefit:** less idle time, not faster individual shaders. More queued frames can worsen input latency; measure both throughput and input-to-display latency. Linux's scheduler documentation explicitly discusses dependency handling and latency tradeoffs. [S4]

### 8. Tune render-pass traffic and V3D 7.1 shader workloads

**Expected opportunity: medium for GPU-bound effects; low for copy-bound frames. Difficulty: medium–high.**

Profile tile loads/stores, shader time and intermediate surfaces. Preserve tile-local work, remove unnecessary intermediates, and investigate compute for suitable repeated filters. Avoid a blanket conversion of all drawing to compute.

**X51 evidence:** same-target pass grouping already exists (`X51/Web/GpuCard.c:1–7`), multisample/resolve state is tracked (`:208–220`), and compute submission is implemented (`X51/Gpu/gpu.c:975–999`). These are foundations to optimize, not missing features.

**Expected benefit:** workload-specific; no verified gain is available. Use Mesa's V3D 7.1 implementation as a reference rather than older VideoCore shader assumptions. [S1, S4]

### 9. Put the pointer on an independent display layer

**Expected opportunity: modest overall, potentially substantial for pointer-only updates. Difficulty: medium after #1.**

Use an HVS layer for the pointer, subject to the validated Pi 5 plane format and update rules. This is display-hardware offload rather than a faster pointer shader. [S3]

**X51 evidence:** pointer movement redraws both the previous and new areas (`X51/Kernel/RaspberryPi/Display.c:323–340`), with CPU pointer blending in `:127–168`.

**Expected benefit:** avoid those base-picture redraws on eligible pointer-only updates. Do not claim a full-screen saving: the reviewed code already limits them to pointer areas. Test pointer motion over animated GPU content as well as a static desktop.

### 10. Sustain the intended V3D clock before considering overclocking

**Expected opportunity: small if already unthrottled; potentially larger if throttled. Difficulty: low for observation, higher for safe tuning.**

Check measured V3D rate under sustained load, power stability and cooling. Only then evaluate controlled clock experiments. Official documentation states that Pi 5 V3D frequency is independent of the other listed GPU clocks and recommends individual frequency settings rather than the broad `gpu_freq` setting. [S5]

**X51 evidence:** the driver already requests the firmware-reported maximum and queries the measured rate (`X51/Gpu/gpu.c:405–417`). Recommending that request again would not be a new optimization.

**Expected benefit:** unknown without sustained measurements. A hypothetical 10% clock increase has at most a 10% throughput improvement for an ideally frequency-proportional compute bottleneck, not a guaranteed desktop gain. Do not apply Linux utility commands or generic voltage recipes as though they were X51 facilities.

## Recommended implementation order

Expected impact is not the same as cheapest first experiment:

1. Establish Pi baselines and confirm which rendering/presentation path each workload takes.
2. Evaluate #6 and #5 independently: narrowly scoped opportunities with code-visible overhead.
3. Prototype #1 on a fullscreen opaque surface; validate scanout format, synchronization and buffer lifetime before generalizing.
4. Expand #2 and #4, then evaluate hardware-layer composition and pointer presentation.
5. Refine #7 and #8 against measured workloads. Treat #10 as a measured tuning step, not the architecture strategy.

These are recommendations, not actions already performed.

## Measurement and correctness plan

Suggested workloads: fullscreen GPU animation, browser scrolling, translucent overlapping windows, many tiny damage rectangles, window dragging, and pointer-only movement. Run supported 1080p and higher-resolution modes separately.

Record CPU milliseconds/frame, GPU execution time, presentation time, submitted jobs/frame, copied bytes/frame, cache-maintenance time, sustained V3D clock, median and p95/p99 frame time, and input-to-display latency. Compare one change at a time with identical content and thermal conditions.

For context, a 3840 × 2160 × 4-byte image contains 33,177,600 bytes. One complete read plus one complete write at 60 frames/second is approximately **3.98 GB/s of logical pixel traffic**, excluding scanout and additional passes. This is a dimensional calculation, not measured DRAM bandwidth or a prediction that every frame incurs such a copy.

Reject an optimization that introduces tearing, stale pixels, channel-order changes, broken alpha, unsafe buffer reuse, use-after-free, or cross-client memory exposure. Do not exchange process isolation for fewer GPU page-table switches.

The existing `Docs/Performance.md:9–12,38–49,51–66` measurements are explicitly Mac/M4 results. They are not Pi benchmarks and cannot supply numerical speedup claims for this report.

## Primary internet references

Sources were consulted while preparing this report. Moving documentation/source branches are reference material, not pinned versions for an implementation.

- **[S1] Mesa V3D driver documentation.** Pi 5 V3D 7.1 support and separation of rendering/display drivers. `https://docs.mesa3d.org/drivers/v3d.html`
- **[S2] Linux VC4 HVS implementation.** Hardware scaling/composition and generation-specific display handling. `https://raw.githubusercontent.com/torvalds/linux/master/drivers/gpu/drm/vc4/vc4_hvs.c`
- **[S3] Linux VC4 plane implementation.** HVS scanout layers and plane-state construction. `https://raw.githubusercontent.com/torvalds/linux/master/drivers/gpu/drm/vc4/vc4_plane.c`
- **[S4] Linux V3D driver documentation.** Tiled rendering, compute, address spaces, scheduling and completion interrupts. `https://docs.kernel.org/gpu/v3d.html`
- **[S5] Official Raspberry Pi config.txt documentation.** Frequency controls, model-specific behavior and overclocking cautions. `https://www.raspberrypi.com/documentation/computers/config_txt.html`
- **[S6] Raspberry Pi Linux VC4 driver definitions.** Distinct generation-6 C/D register selection. `https://github.com/raspberrypi/linux/blob/rpi-6.18.y/drivers/gpu/drm/vc4/vc4_drv.h`

Linux source is GPL-licensed; consult applicable license requirements before copying implementation code. This report reproduces no driver code.

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
