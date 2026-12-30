# StrataSphere performance audit

## Result and scope

**First optimization: index attribute-equality CSS rules.** This is the strongest measured engine-level opportunity in this audit. Next, reduce main-thread module-loading stalls and repeated DOM/style work; then reduce broad layout and paint invalidation. For the separate video goal, complete actual streaming delivery and bounded fragment prefetch before treating decoder FPS as browser playback performance.

This is a broad source audit with a controlled host microbenchmark, **not an exhaustive browser profile or proof of sustained YouTube playback**. Findings below distinguish measurements from source-derived candidates. No production optimization was applied. Snapshot: HEAD `77c3fbc`, with the existing uncommitted `X51/Web/Main.c` streaming bridge preserved. References describe that working tree; Main.c line numbers may move.

Reviewed areas: CSS matching/invalidation, layout/text/font paths, paint/scroll caches, worker scheduling, canvas-overlay/GPU transfer interfaces, JavaScript DOM/API plumbing, module loading, fetch/cache scheduling, allocator/bytecode-cache paths, and worker-side video buffering. Independent read-only reviews supplied additional source coverage; important priority mechanisms were checked directly.

Not comprehensively audited: QuickJS/JIT compiler internals, WebGL/shader execution, every image/audio codec, kernel networking/window server, native Raspberry Pi drivers, or long-session memory behavior. Cryptographic internals were not assessed. No external media was fetched.

## Controlled measurements

Host: Apple M4, 16 GiB, macOS 27.3.1. `swift build -c release --target WebEngine` passed. Standalone C harness linked release WebEngine, QuickJS and OpusDecoder objects. Five samples per case; median milliseconds. Synthetic local HTML, 1280x720, scale 1, one painting worker, fallback font folder `/none`, scripts-enabled layout but no script execution. Each row has both `class='row kN'` and `data-k='N'`, allowing equivalent class versus attribute selectors. No images, filters, network, canvas, GPU presentation or physical display measurement.

| Rows | Added rule kind/count | Parse | Style | First layout | Full paint | Cold-strip scroll | Unchanged relayout |
|---:|---|---:|---:|---:|---:|---:|---:|
| 100 | none | 0.073 | 0.060 | 0.101 | 0.306 | 0.292 | 0.032 |
| 1,000 | none | 0.724 | 0.142 | 1.019 | 0.354 | 0.230 | 0.328 |
| 10,000 | none | 8.858 | 0.998 | 11.538 | 0.813 | 0.837 | 5.118 |
| 100 | attribute / 200 | 0.069 | 0.466 | 0.100 | 0.307 | 0.294 | 0.032 |
| 1,000 | attribute / 200 | 0.686 | 3.265 | 1.026 | 0.344 | 0.239 | 0.348 |
| 10,000 | attribute / 200 | 8.935 | 31.660 | 13.072 | 0.985 | 0.928 | 6.516 |
| 10,000 | class / 200 | 8.575 | 3.034 | 12.744 | 0.971 | 0.932 | 6.590 |

Attribute selectors cost about **10.4 times the styling stage** of equivalent class selectors in this fixture. This is not a measured optimization speedup or a browser-wide multiplier. First layout also exceeds paint time substantially in this fixture; do not extrapolate to graphics-heavy pages.

Artifacts: `/tmp/stratasphere-audit-bench.c`, `/tmp/stratasphere-audit-final-attributes.log`, `/tmp/stratasphere-audit-final-classes.log`, `/tmp/stratasphere-audit-build.log`. Reproduce by linking the harness with `clang -O2 -I X51/Web/include -I X51/Shared`, `.build/release/WebEngine.o`, `.build/release/QuickJS.o`, and `.build/release/OpusDecoder.o`; run normally for attributes and with `AUDIT_CLASS=1` for classes. Temporary artifacts are not durable repository fixtures.

### Benchmark correctness correction

Initial scroll comparisons failed because the harness did not invalidate process-global strip caches between documents. The API explicitly requires `forgetAhead()` after page changes (`X51/Web/include/Web.h:819–821`); strips are global and looked up by strip number (`X51/Web/Paint.c:1464–1466,1489–1492`). Adding the invalidation after layout and before destruction produced **zero mismatches across all 60 comparisons**. Earlier scroll timings are superseded. The extra NUL in the generated HTML was also removed. This investigation did **not** establish a production rendering bug.

The host WebEngine target excludes Main.c, Fetch.c, Machine.c, CardHost.c, GpuCard.c and Jit (`Package.swift:28–29`), so these timings cannot validate guest network, allocator, JIT or presentation performance.

## Prioritized changes

### 1. Attribute-selector candidate indexing — highest measured priority

Rules are bucketed by ID, first class or tag; attribute-only selectors enter `sheet.others`, which every node visits (`X51/Web/Css.c:1965–1983,2177–2187`). Matching then performs attribute lookup and string comparisons (`Css.c:380–387`).

**Change:** add a dedicated name/value index for equality selectors and a name index for other attribute tests. A name-only index will not help this fixture because every row has the same attribute name. Preserve specificity/order, case behavior for `type`, generated content and mutation invalidation. Do not simply replace `rule->key`: it also feeds invalidation bookkeeping (`Css.c:1979–1981`).

**Acceptance:** identical computed styles and pixels; candidate counts across 0/50/200/800 rules; absent, unmatched and matched attributes; class/tag combinations; late sheets and setAttribute; host and guest timing. The class result demonstrates opportunity, not the speed of an unimplemented index.

### 2. Eliminate blocking module-fetch dependencies — high-impact loading candidate

Missing module imports synchronously call `fetchNow` even when the file is not yet `FileHere`; the loader does not special-case an already loading file (`X51/Web/Script.c:1363–1375`). `fetchNow` waits on its own pipe, checking navigation cancellation but not running the normal browser loop (`X51/Web/Main.c:1831–1852`).

**Change:** discover and queue module dependencies early, reuse in-flight loads, and resume module evaluation once dependencies are ready. Preserve module evaluation/error order. This is more substantial than increasing the six-fetcher limit.

**Acceptance:** local delayed module graph, requests per URL, maximum input latency, time to first script execution and page completion. No measured gain established here.

### 3. Cache inline declarations; avoid repeated storage serialization — smaller local changes

CSSStyleDeclaration operations read a map, change it, and write it back; declaration parsing uses regex/string processing (`X51/Web/Page.js:277–309`). Cache the parsed representation against the current attribute text, invalidating on direct attribute/cssText writes.

Every changed localStorage value calls save, and the save callback serializes the entire map (`Page.js:1120–1128`). Only the native disk write is coalesced by the 500 ms timer (`X51/Web/Main.c:1889–1895`). Coalesce serialization too, preserving synchronous reads, quota/error behavior and navigation/shutdown flushing.

**Acceptance:** repeated style-property and storage updates, mutation observers, round-trip cssText, script-driven navigation; allocation and elapsed-time measurements. Historical comparison numbers in project memory were not rerun and are intentionally not used as current evidence.

### 4. Reduce whole-document restyle/layout work — high potential, higher correctness risk

Layout traverses all nodes, lays out from the root and runs several item passes (`X51/Web/Layout.c:1521–1566`). Unchanged relayout still costs 5–7 ms for the 10,000-row fixture, despite useful existing caches. Full styling empties the style pool and increments the layout generation; viewport-size changes invalidate sheet reuse (`X51/Web/Css.c:2756–2779`). Mutation queue overflow falls back to ChangedAll (`X51/Web/Html.c:604–613`).

**Change:** instrument invalidation reasons first; avoid full stylesheet reparsing when viewport changes do not alter relevant conditions; retain cached subtree geometry only where dependencies permit. Do not remove layout required by synchronous geometry reads. Existing paint-only changes already bypass layout (`X51/Web/Main.c:381–399`).

**Acceptance:** single text/style changes in large pages, flex/grid, wrapping, floats, sticky positioning, viewport/media changes. Compare geometry and pixels, not timing alone.

### 5. Reduce per-frame scans and temporary paint copies — rendering candidates

Scroll processing scans every item for fixed/sticky content (`X51/Web/Paint.c:1647–1659`). Full painting allocates an intermediate picture, paints it, copies it and frees it (`Paint.c:1385–1398`). Switching shared picture surfaces forces a whole repaint (`X51/Web/Main.c:1112–1126`).

**Change:** precompute fixed/sticky lists and filter-presence metadata; consider order-preserving visibility buckets. Reuse temporary paint storage. Only paint directly into a spare surface when ownership guarantees it cannot be displayed partially. Buffer-age/damage tracking must respect rotating-surface lifetime.

**Acceptance:** long pages at fixed viewport, filters, transforms, sticky/fixed content, buffer rotation, resize and scale changes; cold/warm strip timing and pixel equivalence. Current synthetic paint times do not justify a renderer rewrite.

### 6. Move cache maintenance off response completion — small scheduling candidate

`tidyShelf` scans entries and stats files; its per-process counter causes the first eligible store to run it (`X51/Web/Fetch.c:100–123`). It runs after rename (`Fetch.c:153–158`) through `endKeeping`, before the fetch response completion marker (`Fetch.c:745–749,807,876–879`). Cookie loading also precedes the shelf-hit check (`Fetch.c:775–778,876–877`).

**Change:** keep atomic cache publication before completion, defer/coalesce eviction bookkeeping afterward, and avoid unnecessary cookie parsing on eligible cache hits. Bound deferred maintenance so it cannot starve or permit unbounded cache growth.

**Acceptance:** large populated shelf, cold/warm fetchers, simultaneous stores, immediate refetch, eviction and cookie-dependent requests. Moving work may improve current response latency while still delaying the next request; measure both.

### 7. Improve DOM queries and timer scheduling — workload-dependent

Identity lookup walks the document and then searches named anchors (`X51/Web/Html.c:160–167`). Timer dispatch searches all timers and executes one due timer or one frame batch (`X51/Web/Page.js:962–974`), after which the native loop revisits resource and event work (`X51/Web/Main.c:2278–2311`). Sibling-position matching walks siblings (`X51/Web/Css.c:364–369`).

**Change:** maintain an ID index with duplicate-ID/tree-order handling; cache parsed selectors with bounded memory; cache sibling positions with structural invalidation. Use a timer heap and bounded task batching only if profiling shows queue cost; preserve microtask checkpoints, input priority and frame deadlines.

**Acceptance:** misses, duplicate IDs, detach/adopt/reorder, large sibling lists, thousands of timers and cancellation, promise ordering and input responsiveness.

### 8. Finish streaming video, then reduce pipeline bubbles — separate from general browsing

The JS loader currently waits for `response.arrayBuffer()` and opens the whole result; video `canPlayType()` returns an empty string (`X51/Web/Page.js:572–601`). Native response delivery copies bytes into JS (`X51/Web/Script.c:1624–1628`). The worker has a bounded copied mailbox but consumes streaming bytes only when no current fragment is active (`X51/Web/VideoWorker.h:87–108,197–220`). The player retains a fragment until presentation completes and drains at fragment boundaries (`X51/Web/VideoPlayer.h:128–143,198–200,233–237`).

**Change:** connect browser response streaming to the mailbox with real backpressure; add bounded next-fragment prefetch; measure boundary stalls. Preserve texture leases and cancellation. Later replace fixed polling with deadline/event-based wakeups where supported; native video polling currently requests 4 ms turns (`X51/Web/Main.c:2174–2182`). Honest capability reporting and actual-site media API support remain separate requirements.

**Acceptance:** bounded memory, partial acceptance, abort/navigation, input starvation, presentation ordering, audio synchronization and seeking, long authorized playback. Do not infer sustained FPS from decoder throughput or framebuffer notifications.

## Existing optimizations to retain

- ID/class/tag rule buckets and ancestor rejection: `X51/Web/Css.c:2165–2187`.
- Saved line generations and cached relayout work: `X51/Web/Layout.c:1515–1519`; the unchanged-relayout measurements demonstrate some reuse.
- Paint-only style changes: `X51/Web/Main.c:386–390`.
- Pixel-moving scroll and regional repaint with whole-paint fallback: `X51/Web/Paint.c:1632–1671`.
- Bounded strip cache: `X51/Web/Paint.c:1460–1466,1494–1496`.
- Worker-owned decoding outside the mailbox lock, leased/adopted textures: `X51/Web/VideoWorker.h:110–145,240–254`.

## Recommended execution order and measurement gates

1. Commit a durable, correctness-checked benchmark suite and stage counters; retain cold/warm cases separately.
2. Implement attribute-selector indexing, then validate on guest builds and representative local pages.
3. Implement small declaration/storage/cache-completion changes independently, measuring each.
4. Tackle module dependency scheduling and broad layout invalidation with dedicated semantic tests.
5. Optimize paint scans/copies only after representative rendering profiles justify them.
6. Complete streaming media functionality and independently validate sustained presentation.

For each change capture median and p95/p99 load/input/frame latency, allocations and peak memory, selector/layout counts, damage area, bytes copied and worker/GPU wait time. Use native host, Arm64 guest and native Pi measurements separately. Require identical rendering/behavior and no security-policy relaxation.

The existing page measurement helper counts `pictureState` changes and guest-loop deadlines (`Sources/Measure/Page.swift:78–104`); it does not prove physical scanout or unique video-frame delivery. This audit does not establish a browser-wide speedup, Chrome parity, sustained 1080p60/4K30 playback, or completion of every subsystem review. No production files or running system volumes were changed for this audit.
