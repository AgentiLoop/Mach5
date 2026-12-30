# StrataSphere performance audit

## Conclusion and scope

**Start with attribute-equality CSS candidate indexing.** It is the strongest measured opportunity in this audit. Next priorities are module-loading responsiveness, repeated declaration/storage work, and reducing broad layout work. Optimize paint scans/copies only after representative rendering measurements justify it.

Refreshed December 30, 2026 against production commit `ca780e3`. This is a source-backed performance audit plus a controlled host microbenchmark, **not a complete end-to-end browser profile**. Measurements and unmeasured candidates are separated below. Earlier measurements and shifted references in this document are superseded.

Directly checked for this refresh: selector indexing, layout orchestration, paint/scroll paths, module loading, inline declaration operations, storage serialization, shelf maintenance, image lookup, JS video input, and host build exclusions. This refresh does not establish findings for every browser subsystem. QuickJS/JIT internals, shaders, codec internals, kernel/network/window-server behavior, native Pi drivers, and long-session memory remain unprofiled. Cryptographic internals were not assessed. No external media was fetched.

The separate resumed video task produced commit `ca780e3`; that is not an attribute-selector optimization or evidence of browser-wide speedup. No further production changes were made for this audit refresh.

## Controlled measurements

A standalone C harness linked release WebEngine, QuickJS and OpusDecoder objects. Five samples per case, median milliseconds. Synthetic local HTML, 1280×720, scale 1, one paint worker, fallback fonts from `/none`, scripts-enabled layout without script execution. Rows have equivalent class and attribute selector targets. The harness measures parsing, styling, layout, software painting, one 32-pixel scroll, and unchanged relayout (`/tmp/stratasphere-audit-bench.c:8–34`). No network, GPU, real fonts, media playback or display timing is exercised.

| Rows | Added rules | Parse | Style | First layout | Full paint | Cold-strip scroll | Unchanged relayout |
|---:|---|---:|---:|---:|---:|---:|---:|
| 100 | none | 0.071 | 0.069 | 0.097 | 0.336 | 0.337 | 0.036 |
| 1,000 | none | 0.730 | 0.151 | 1.028 | 0.349 | 0.236 | 0.330 |
| 10,000 | none | 9.132 | 0.950 | 12.421 | 0.798 | 0.840 | 7.590 |
| 100 | attribute / 200 | 0.066 | 0.484 | 0.097 | 0.336 | 0.296 | 0.032 |
| 1,000 | attribute / 200 | 0.692 | 3.630 | 1.038 | 0.378 | 0.249 | 0.347 |
| 10,000 | attribute / 200 | 9.008 | **34.000** | 13.722 | 0.993 | 0.913 | 7.269 |
| 10,000 | class / 200 | 9.045 | **3.117** | 13.244 | 1.035 | 1.028 | 6.886 |

The attribute-selector case spends approximately **10.9× as long in styling** as the equivalent class-selector case. That is a workload comparison, **not an achieved optimization speedup or a browser-wide multiplier**. This fixture also spends much more time in first layout than in painting. It does not represent graphics-heavy pages.

All 60 scroll/full-paint comparisons across both runs matched. The harness calls `forgetAhead()` after layout and before destruction, as required by the cache API (`/tmp/stratasphere-audit-bench.c:24–32`; `X51/Web/include/Web.h:819–821`). This is a narrow correctness check, not general rendering validation.

Artifacts: `/tmp/stratasphere-audit-bench.c`, `/tmp/stratasphere-audit-refresh-bench`, `/tmp/stratasphere-audit-refresh-attributes.log`, `/tmp/stratasphere-audit-refresh-classes.log`. These are temporary, not durable repository fixtures. Reproduction: compile the harness with `clang -O2`, include `X51/Web/include` and `X51/Shared`, and link `.build/release/WebEngine.o`, `.build/release/QuickJS.o`, `.build/release/OpusDecoder.o`; run normally and with `AUDIT_CLASS=1`.

The host target excludes Main.c, Fetch.c, Machine.c, GpuCard.c, CardHost.c and Jit (`Package.swift:28–29`). These timings therefore cannot establish guest loading, allocator, JIT or presentation performance.

## Prioritized findings

### 1. Index attribute-equality selector candidates — measured priority

Rules choose an ID, first class or tag key; otherwise they enter `sheet.others`. Every node visits that global list (`X51/Web/Css.c:1965–1983,2177–2187`). The controlled class-versus-attribute result above makes this the best-supported first optimization.

**Proposed change:** add an attribute name/value candidate index for eligible equality selectors. A name-only index cannot discriminate the benchmark rows because all have `data-k`. Preserve fallback matching, specificity, source order, generated-content behavior, ancestor filtering and mutation bookkeeping (`Css.c:1975–1981,2165–2173`).

**Gate:** candidate-count and timing comparisons across rule counts, matching/nonmatching/missing attributes, case handling, combined selectors, late sheets and attribute mutations; identical computed styles and pixels. Validate separately on the host and guest. No index has been implemented by this audit.

### 2. Remove synchronous module-fetch waits — responsiveness candidate

A module not yet `FileHere` calls synchronous `fetchNow`; this branch does not separately handle an already-loading file (`X51/Web/Script.c:1364–1381`). `fetchNow` polls its dedicated pipe and checks cancellation rather than dispatching the normal browser event loop (`X51/Web/Main.c:1882–1903`).

**Proposed change:** schedule dependencies early, reuse in-flight requests and resume evaluation when dependencies are ready. Preserve module linking, evaluation and error ordering; do not simply introduce arbitrary reentrant event dispatch inside the blocking wait.

**Gate:** delayed local module graphs; requests per URL; time to execution; input latency and cancellation. Source evidence establishes the wait mechanism, not its share of real-page load time.

### 3. Cache declaration work and coalesce storage serialization — local candidates

Declaration parsing performs regex/string processing, while CSSStyleDeclaration operations read a map and write updated declarations (`X51/Web/Page.js:277–309`). Profile repeated property operations, then cache parsed declarations against their source text with correct invalidation.

Changed localStorage values invoke save, whose callback serializes the entire map (`Page.js:1212–1220`). The native layer coalesces disk writes with a 500 ms timer, but receives and copies each serialized value (`X51/Web/Main.c:1939–1945`). Coalesce serialization or use incremental native updates while preserving synchronous visibility, error semantics and navigation/shutdown persistence.

**Gate:** repeated style/storage updates, direct attribute changes, cssText round trips, mutation notifications and navigation; elapsed time and allocations. Gains have not been measured.

### 4. Reduce broad layout work — measured cost, unmeasured proposed remedy

The engine retains line-generation caching, but the top-level layout path still traverses nodes, starts layout from the root and runs several item passes (`X51/Web/Layout.c:1515–1567`). Container-size changes can trigger another style/layout pass (`Layout.c:1568–1583`). Unchanged relayout measured 6.886–7.269 ms in the two 10,000-row/200-rule cases.

**Proposed change:** instrument why each layout runs and which subtrees change; then preserve subtree geometry where dependency rules permit. Avoid unconditional bypasses that break synchronous geometry reads or ancestor/sibling dependencies.

**Gate:** text/style changes, wrapping, flex/grid, floats, sticky positioning, viewport changes and container queries; compare geometry/pixels and time. The unchanged-relayout result does not by itself prove identical costs for actual mutations.

### 5. Reduce paint scans and temporary copies — profile before redesign

Scroll processing scans all items to find fixed/sticky damage (`X51/Web/Paint.c:1647–1659`). Full painting creates a temporary picture, paints, copies and frees it (`Paint.c:1385–1398`). Existing scrolling already moves pixels and repaints regions, with a full-paint fallback (`Paint.c:1631–1671`).

**Proposed change:** precompute fixed/sticky candidate lists and reuse scratch painting storage. Consider direct painting only when surface ownership prevents partially rendered content from becoming visible.

**Gate:** long pages, filters, transforms, fixed/sticky elements, resize and scale changes; bytes copied, allocation counts, warm/cold timings and pixel equivalence. Approximately 1 ms synthetic full-paint results do not justify making a renderer rewrite the first task.

### 6. Amortize cache maintenance and image lookup — secondary candidates

Shelf maintenance scans directory entries and file metadata, potentially sorts/evicts, and is invoked after successful cache-file rename (`X51/Web/Fetch.c:100–135,153–158`). Measure store latency with large shelves; consider bounded, coalesced maintenance outside latency-sensitive completion work while preserving atomic publication and cache-size control.

Image lookup linearly searches the document image list by request mode and address (`X51/Web/Images.c:25–26`). Existing node-level chosen-image caching and lazy-image flags must be preserved (`Images.c:142–195`). Consider a document-scoped lookup index only if image-heavy profiles show significant lookup cost.

Neither candidate has a measured performance gain in this audit.

### 7. Video: streaming exists; bounded fallback and presentation validation remain

The earlier whole-response-only finding is obsolete. The current JS path uses a response reader, a 262,144-byte classification probe, one outstanding read and 65,536-byte decoder append slices with partial-consumption tracking (`X51/Web/Page.js:590–621,643–672`). Recognized fragmented input can open before EOF. Ordinary input, or input not classified within the probe, accumulates parts and assembles the full body at EOF; the probe cap therefore does **not** bound total fallback memory (`Page.js:648–669`). Video `canPlayType()` still returns an empty string (`Page.js:674–677`).

**Next:** test genuinely phased delivery, backpressure, pause/resume, EOF, failure and replacement; measure retained bytes and fragment-boundary stalls. Investigate bounded ordinary-file handling and accurate capability reporting separately. Audit worker/decoder/presentation interactions before selecting pipeline optimizations.

Validation observed: all 12 release VideoScriptTests passed in 2.744 seconds (`/tmp/mach5-cycle18-video-http-fix.log`). This is regression evidence, not proof of phased streaming, actual-site compatibility, audio synchronization, seeking or sustained physical presentation. Neither 1080p60 nor 4K30 playback is established here.

## Recommended implementation order

1. Preserve the benchmark as a durable fixture and add stage/candidate/invalidation counters.
2. Implement attribute-equality candidate indexing with correctness comparisons.
3. Measure and independently improve declaration/storage work and cache maintenance.
4. Address module dependency scheduling and subtree layout with dedicated semantic tests.
5. Optimize paint scans/copies where representative profiles show a material cost.
6. Validate streaming/media compatibility and physical presentation as a separate workstream.

For each change record median and p95/p99 latency, allocations and peak memory, selector/layout work, damaged pixels, bytes copied and worker/GPU waits. Keep host, guest and physical-device results separate. Require unchanged rendering/behavior and no security-policy relaxation.

**Remaining audit coverage:** representative page traces, JS/GC/JIT profiles, font/image-heavy workloads, GPU/driver timing, network scheduling, long-session memory, and physical input-to-display/media timing. Until those are measured, this report identifies a defensible first optimization and a ranked investigation plan—not a completed full-system profile or a quantified overall browser speedup.

---

Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
