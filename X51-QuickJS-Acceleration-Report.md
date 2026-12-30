# X51 / QuickJS acceleration: top 10 candidates

## Executive recommendation

**Keep the existing QuickJS JIT as the baseline. Prioritize removing interpreter dispatch from Wasm-heavy workloads and keeping graphics work resident on the GPU. Add a stronger JavaScript optimization tier only where profiles justify it.**

This report interprets “candidates” as optimization approaches, not ten interchangeable JavaScript engines. The ranking is an engineering hypothesis about potential benefit on the named workload—not a measured X51 speed ranking. No benchmarks were run for this report, and no implementation was changed. There is not enough evidence to promise numerical speedups or a universal ordering.

The source inspection below was performed in the preceding conversation. Internet references were checked while preparing this report. File references describe that inspected snapshot; they are not a fresh audit of every source file.

## What X51 already has

Do not spend time proposing these as entirely new features:

- **Arm64 JavaScript JIT enabled in the build:** `X51/Makefile:185–195`. A failed JIT-copy compilation falls back to ordinary QuickJS. Therefore, benchmark runs should first verify which path actually built.
- **Specialization and recompilation:** `X51/Web/Jit/Jit.c:1–10,77–120`; shape/slot metadata and translation counters already exist.
- **Register-aware translation and inline-function machinery:** `X51/Web/Jit/Arm64.h:1–6,15–38,46–93`. “Add inlining” alone is not a new recommendation.
- **Page.js bytecode reused within the process:** `X51/Web/Script.c:1332–1346`. This is not evidence of a persistent native-JS cache.
- **GPU canvas and layer composition on the Mac:** `Sources/Mach5Core/Board/FacetProgram.swift:95–203`.
- **Pooled Metal command infrastructure and resident guest memory:** `Sources/Mach5Core/Board/SharedGPU.swift:15–26,35–68`.
- **Persistent compiled Metal pipeline archives:** `Sources/Mach5Core/Board/SharedGPU.swift:153–215`.
- **A Raspberry Pi 5 direct GPU command path and shared-memory slabs:** `X51/Web/GpuCard.c:1–7,21–24,130–151`. Presence of this code does not establish performance or hardware-validation coverage.
- **Wasm execution still uses a step interpreter in the inspected path:** `X51/Web/Wasm.c:996–1057`. Its header describes version 2 without vectors at `1–4`.

## Ranked candidates

**Ranking assumption:** prioritize large, sustained reductions in CPU work on browser/game workloads, then startup improvements. A CPU-only script, a Wasm emulator, and a graphics-heavy page will need different rankings. “Very high” below means potential on a matching bottleneck, not an established multiplier.

| Rank | Candidate | Conditional upside | Primary target | Main cost/risk |
|---|---|---|---|---|
| 1 | Native/AOT WebAssembly execution | Very high when interpreted Wasm dominates | Wasm games, emulators, numeric modules | Runtime integration, traps, host ABI, isolation |
| 2 | End-to-end GPU-resident rendering | Very high when CPU raster/copy/readback dominates | Graphics-heavy pages and games | Compositor integration and synchronization |
| 3 | Explicit compiled GPU kernels | Very high for large parallel kernels; possibly a loss for small jobs | Image effects, particles, bulk numeric work | Data transfer, precision, kernel API |
| 4 | Stronger optimizing tier above the current JS JIT | High for stable hot JavaScript | Loops, object access, call-heavy code | Compiler complexity and deoptimization correctness |
| 5 | Ahead-of-time native implementations of owned hot routines | High for selected routines | X51-owned application/runtime logic | Maintenance and semantic compatibility |
| 6 | Reuse encoded graphics work, not just resources | Medium–high when command encoding dominates | Repeated scenes and draw sequences | Resource lifetimes and invalidation |
| 7 | Narrow GPU barriers and reduce forced waits | Medium–high when synchronization dominates | Overlappable render/compute workloads | Data races if dependencies are wrong |
| 8 | Persistent JS artifacts and reusable compilation profiles | High for compilation-heavy startup; limited steady-state effect | Reloads, repeated application launches | Versioning, relocation, runtime-specific state |
| 9 | Retain results and invalidate only what changed | High where identical work repeats; zero if already eliminated | Static subtrees, assets, derived data | Correct dependency tracking |
| 10 | Profile-guided native builds and selective LTO | Modest-to-medium hypothesis across native hot paths | Runtime helpers and graphics frontend | Representative profiles, freestanding tooling |

### 1. Compile Wasm to native Arm64

**Proposal:** evaluate a native tier for the current Wasm implementation, using WAMR's AOT runtime as one concrete comparison candidate. WAMR documents interpreter, AOT and JIT execution options and embedded use cases [S1]. Do not assume an X51 port is turnkey.

**Why it ranks first:** the inspected Wasm loop still dispatches steps (`X51/Web/Wasm.c:1005–1057`), whereas JavaScript already has an Arm64 JIT (`X51/Makefile:185–195`). This makes Wasm a clearer interpreter-removal opportunity for workloads that spend substantial time there.

**Experiment:** compile one representative module ahead of time on the development host, preserve bounds checks/traps and import behavior, and compare total runtime including JS↔Wasm transitions. Keep the interpreter as the correctness reference. Do not substitute arbitrary native binaries for untrusted Wasm without retaining its isolation guarantees.

### 2. Keep rendering on the GPU through presentation

**Proposal:** measure and remove remaining GPU→CPU→GPU round trips. Extend the existing GPU composition path where it actually falls back, rather than building another renderer. Metal textures can be render destinations and shader inputs, allowing chained GPU stages [S2].

**Local anchor:** `GlCard.c:77–97,113–118` contains explicit transfers and CPU-use readback; `FacetProgram.swift:120–148,186–203` contains GPU composition. Neither proves how often a particular page takes a costly path.

**Experiment:** trace bytes copied, readbacks, fallback draws, CPU frame time and GPU frame time. Preserve CPU-readable semantics when an application explicitly requests pixels. On the Pi, extend and measure its own hardware path; Metal is not a Pi backend.

### 3. Move suitable bulk work into compiled GPU kernels

**Proposal:** expose a small, explicit kernel interface for measured image-processing or numeric hotspots, retain buffers between dispatches, and cache compiled kernels. Apple's compute examples demonstrate image processing and combined compute/blit work [S3].

**Boundary:** this recommendation is for explicitly selected parallel operations—not an automatic conversion of arbitrary JavaScript, DOM mutation or callbacks into GPU programs. Treat numerical equivalence and transfer overhead as acceptance tests.

**Experiment:** compare complete CPU and GPU paths, including uploads, synchronization and result consumption. Reject offload when the complete path is slower. Mac and Pi backend coverage must be assessed separately.

### 4. Improve the current JIT with a stronger optimization tier

**Proposal:** profile interpreter exits, repeated translations, helper calls and loop-boundary spills. Prototype a small SSA-based hot tier only for the patterns responsible for the largest losses. V8's Maglev is a concrete design reference for feedback-driven SSA specialization and deoptimization [S4].

**Local anchor:** the existing translator describes a one-pass approach and stack materialization at jump targets (`Arm64.h:1–6`); existing specialization metadata is at `Jit.c:77–120`.

**Experiment:** compare against the current JIT, not stock interpreted QuickJS. Require semantic regression tests and report compilation cost alongside warmed execution. A V8 replacement could be a separate benchmark comparison, but this report does not establish its porting cost, footprint or speed advantage on X51.

### 5. Compile owned hot routines ahead of time

**Proposal:** for routines X51 controls, replace repeated fine-grained JS work with coarse native operations or native-compiled Wasm. QuickJS documents native C modules [S5]; WAMR provides an AOT route [S1].

**Experiment:** choose a single measured hotspot, keep its public behavior unchanged, and pass arrays/buffers in batches rather than repeatedly crossing the language boundary. Preserve the dynamic JavaScript path where required. This is not a proposal to rewrite arbitrary downloaded web scripts.

### 6. Reuse draw commands and scene state

**Proposal:** distinguish pooling command-buffer objects from retaining already encoded work. Apple documents indirect command buffers as a way to reuse repeated commands and reduce CPU encoding overhead [S6].

**Local anchor:** command infrastructure is already pooled in `SharedGPU.swift:35–68`, and argument tables already exist there. Their existence alone does not establish whether full draw sequences are reused.

**Experiment:** capture a stable scene, update only per-frame parameters, and compare CPU submission time. Investigate Metal 4 compatibility before selecting the exact API. For the Pi, evaluate retained hardware command templates independently rather than assuming Metal features transfer directly.

### 7. Replace broad synchronization with proven dependencies

**Proposal:** investigate the all-stage/device barriers inserted at the start of every inspected compute/render encoder (`SharedGPU.swift:113–125`). Apple explains that synchronization is needed for conflicting accesses, while concurrent read-only access does not require the same serialization [S7].

**Experiment:** build a resource-dependency trace and narrow barriers only where proven safe. Separately measure blocking waits (`SharedGPU.swift:147–150`). Do not simply delete barriers: the possible speedup is a hypothesis, and incorrect synchronization can corrupt output.

### 8. Reuse JS compilation artifacts across launches

**Proposal:** first persist trusted, version-keyed bytecode and reusable profiling information. Consider native-code persistence only after designing relocation, helper binding, guard rebuilding and invalidation. The current code contains runtime pointers in JIT metadata (`Jit.c:87–114`), so dumping it to disk is not a sufficient design.

**Local anchor:** `Script.c:1334–1346` already caches Page.js bytecode in static process memory. GPU pipeline disk caching already exists (`SharedGPU.swift:153–215`).

**Important distinction:** standard QuickJS `qjsc` embeds bytecode and the runtime in generated C/executables; that does not mean every JS operation becomes optimized native machine code. QuickJS also warns that its bytecode is version-dependent and must not be accepted from untrusted sources [S5]. Verify equivalent details for the vendored QuickJS-NG build before implementation.

### 9. Avoid repeating work whose inputs have not changed

**Proposal:** audit invalidation boundaries for retained rendering, layout inputs and derived assets. Cache only results with explicit dependencies. This differs from compiling a routine: compiled code still executes whenever called.

**Local anchor:** retained GPU layer inputs are visible at `FacetProgram.swift:150–203`, and cached function/pipeline objects at `206–242`. This report does not claim the broader layout/painting system lacks caching.

**Experiment:** count identical-input recomputations first. Optimize the largest confirmed case, and test changes that must invalidate it. Reusable graphics commands are supported by Apple's ICB model [S6]; application-result caching remains an X51-specific proposal, not a measured finding.

### 10. Train the native compiler on representative workloads

**Proposal:** compare the present build with PGO, selective LTO and targeted optimization changes. The inspected common flags use `-O2` (`X51/Makefile:35–38,70`); the Arm64 target is configured at `14`. Clang documents instrumentation/sample-based PGO and warns that unrepresentative profiles can produce poor decisions [S8].

**Experiment:** train on multiple real workloads, reserve separate validation cases, and measure executable size and cold start as well as throughput. Freestanding profile collection requires deliberate integration. Do not blindly apply fast-math to JavaScript semantics or assume `-O3` must beat `-O2`.

## How to turn this into a defensible speed ranking

1. Establish separate baselines for Mac-hosted Arm64 and real Raspberry Pi hardware. Do not transfer results between them.
2. Measure cold load, warm load, sustained frame time, CPU time, GPU time, memory, compilation time, readback bytes and fallback counts.
3. Split workload time into JS, Wasm, native helpers, layout/paint, command encoding, waits and GPU execution.
4. Test one candidate at a time; include compilation and transfer costs in end-to-end results.
5. Use representative pages/games plus focused tests. Existing `Tests/Jit/speed.js:1–14` covers several microbenchmarks, but its minimum-of-five timing is not a substitute for frame-time distributions or real application measurements.
6. Reject changes that break correctness, increase tail latency materially, or merely shift unmeasured work elsewhere.

A useful illustrative bound: if a component accounts for 60% of elapsed time and becomes four times faster, total speedup is only `1 / (0.40 + 0.60 / 4) ≈ 1.82×`. Those numbers are hypothetical, not X51 measurements. Candidate gains overlap and must not be added together.

**Suggested first experiments:** native Wasm for a Wasm-heavy game; transfer/fallback tracing for a graphics-heavy page; JIT exit/recompilation profiling for a JS-heavy application. Choose the first implementation from those measurements.

## Primary internet references

These sources establish mechanisms and design examples, not measured speedups for X51. Review exact component and dependency licenses before importing code; preserve the project's no-GPL constraint. No replacement-engine release/version claim is made here.

- **[S1] WAMR upstream repository:** execution modes, AOT compiler and embedded runtime. `https://github.com/wasm-micro-runtime/wasm-micro-runtime`
- **[S2] Apple, Textures:** GPU shader inputs/outputs and render destinations. `https://developer.apple.com/documentation/metal/textures`
- **[S3] Apple, Combining blit and compute operations in a single pass:** Metal 4 compute example. `https://developer.apple.com/documentation/metal/combining-blit-and-compute-operations-in-a-single-pass`
- **[S4] V8, Maglev:** SSA-based optimizing-JIT design and specialization. `https://v8.dev/blog/maglev`
- **[S5] QuickJS documentation, sections 3.4.5, 3.4.7 and 4.2.1:** bytecode loading, native modules and executable generation. This describes upstream QuickJS, not every QuickJS-NG extension. `https://www.bellard.org/quickjs/quickjs.html`
- **[S6] Apple, Encoding indirect command buffers on the CPU:** reuse of repeated commands. `https://developer.apple.com/documentation/metal/encoding-indirect-command-buffers-on-the-cpu`
- **[S7] Apple, Resource synchronization:** resource hazards and synchronization requirements. `https://developer.apple.com/documentation/metal/resource-synchronization`
- **[S8] Clang 18.1.4 User's Manual:** profile-guided optimization and compiler options. `https://releases.llvm.org/18.1.4/tools/clang/docs/UsersManual.html`

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
