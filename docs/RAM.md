# Lowering peak memory

This is the memory plan the [performance report](PERF-REPORT.md) carries out: lower peak memory without changing
what the game looks like. The frame-rate side is [FPS.md](FPS.md); this page is the order of memory work and the
rule for keeping a change.

## Best ways to cut RAM in a recompiled Unreal game

A recompiled game keeps the shipped engine and its allocator, so the build can't resize an engine pool: only the
game's own settings, `?gpumb` and the build flags reach it. WebAssembly memory only grows, so the **peak** is what
the tab keeps. In order of expected payoff (all still need the baseline run below to count):

1. **Shrink the engine's pools from outside.** Unreal sizes its texture and render pools from the video memory it is
   told about, so `?gpumb=2048` (Direct3D 11 builds) is the quickest cut and needs no relink. Then lower the texture
   pool and mips with game settings, passed with `--game-arg=-ExecCmds="..."`: `r.Streaming.PoolSize` (the largest
   single tunable), `r.Streaming.MipBias`, `r.Streaming.MaxEffectiveScreenSize`, `sg.TextureQuality`,
   `r.Shadow.MaxResolution`. Check each exists in the game's engine version. The pool is a reservation, so lowering it
   cuts the number even when use is lower, at the cost of texture pop-in when it is too small.
2. **Stay out of `--mem64` unless the game needs it.** Past 3.5 GB of game memory the module needs 64-bit memory, which
   is slower and needs about 10 GB of RAM for Rocket League. If a game's peak can be brought under 3.5 GB with
   item 1, a normal build saves RAM and speed.
3. **Flatten load spikes.** A game that reads a huge buffer, uses it and frees it (Rocket League's 3.95 GB shader
   cache, 2.6 GB freed after load) leaves its peak in RAM for the session. Game-specific fix: an HLE shim that
   serves such a buffer in smaller reads or lazily. Zero-on-free already makes the freed pages compress to almost
   nothing when the OS trims the tab.
4. **Lower the render resolution.** Full-screen buffers are hundreds of MB at 1440p and a quarter of that at 720p:
   `r.ScreenPercentage 70` first (keeps the UI sharp), then `--resolution 1280x720`.
5. **Shrink the module.** Compiled code is RAM too: V8 compiles a baseline version, then recompiles hot functions,
   and can hold both at once ([Liftoff](https://v8.dev/blog/liftoff)). A 300 MB module can cost a gigabyte or more of
   machine code. Use `--wasm-opt`, release builds (`--no-debug-panel`), drop unused DLLs (`--no-system-dlls`,
   `--game-dlls`), and try `--opt -Os`/`-Oz`. `[mem]` does not show code memory: compare the browser task manager
   (**Shift+Esc**) before and during play.
6. **Make the second launch cheap.** V8 caches compiled code only for streaming compilation from a cacheable URL
   ([pipeline](https://v8.dev/docs/wasm-compilation-pipeline)). Test serving the module as one file with
   `Content-Encoding` and `compileStreaming` against the gzip parts decoded in script.
7. **Tune the tab limit last.** `--mem-limit-gb` (which also sets the download cache and video memory) only helps
   when the tab, not the game, is the limit; the cache is a ceiling and a boot rarely fills it.

Check GPU memory separately: the page requests BC texture compression, and an adapter without it would decode
textures to RGBA8, 4–8 times larger. `[mem]` excludes GPU and code memory, so also record the task manager's tab and GPU
process figures.

## Goals and rules

- **Visuals first.** Resolution, effects and content are only cut after the memory work has been measured and is
  still not enough, and every cut is recorded with the numbers that justified it.
- **Fix correctness before performance.** A build that crashes or recurses has no baseline to improve, and a bad
  pointer that corrupts the heap is a memory bug before it is anything else.
- **Keep only measured wins.** Every change is compared against the same baseline run: it stays only if the memory
  metric it targets improves and no other measured metric regresses.
- **No shortcuts.** No lz4 packages, no Closure or minification, no game-content cooking, and no engine-level
  rewrites.

## Step 0: the startup trap

`[trap] call to 4000000 from 10c06f08` is handled and is not the blocker. The real stop is an unbounded recursion in
`core.dll` that overflows the guest stack before the first frame, and `native.exe` dies with the same stack; that
makes it a recompiler or loaded-data bug, not a browser one. It is this plan's priority 1 ("fix memory bugs and bad
pointers before blaming the web") and has to be fixed before a normal build produces a memory baseline. Evidence and
tooling: [PERF-REPORT.md](PERF-REPORT.md#2-the-target-build-cannot-produce-a-baseline-yet).

## Baseline first

No change is made until there is a run to compare it with. `uewasm-cli test` writes the debug panel's numbers to
`report.json`:

```
uewasm-cli test builds\MyGame\web --seconds 60 --report perf\base
uewasm-cli test builds\MyGame\web --seconds 60 --report perf\after --baseline perf\base\report.json
```

Run the baseline three times (memory moves between runs) and keep the middle or the worst, not the best. The second
command prints every metric that moved and whether it moved the right way. A run that never presents a frame reports
`first_present_s: null` and has no memory figures: `mem_used_mb` and `mem_peak_mb` stay null until 600 frames have
been presented, because the `[mem]` line comes every 600 frames. Treat a null as "not measured", never as an
improvement.

| Metric | What the plan uses it for |
|---|---|
| `mem_used_mb`, `mem_peak_mb` | Guest memory now and at its worst; the peak is guest only, and the runtime's share sits on top |
| `cache_max_mb`, `refetched_mb` | The cache's peak, and the bytes eviction made the game download again |
| `module_mb`, `package_mb` | Module size and the whole download |

The full report field list is in [PERF-REPORT.md](PERF-REPORT.md#4-what-changed-in-the-code).

## RAM pass, in order

1. **Memory bugs, bad pointers and leaks.** The current blocker (Step 0). The tools are
   `?tracering=1`, `?memdebug=1`, `?watch=<hex>`, `-DUEW_STORE_CHECK` and `--names`; see
   [DEBUGGING.md](DEBUGGING.md#running-out-of-memory). A pool or cache change can be tried before this is fixed only
   on a diagnostic relink (as the cache figures below were), so it does not become a default until a build that
   presents a frame shows the win.
2. **Video memory and runtime pools.** `?gpumb=N` changes the video memory reported to the game (Direct3D 11 builds:
   UE4/UE5 and UE3's D3D11 renderer; UE2's D3D8/9 path reports its own fixed value), so the engine's texture and
   render pools can be tried smaller without relinking. `?ringmb=N` resizes the upload ring (4–256 MB, 32 MB by
   default); a smaller ring saves RAM but splits render passes once a frame writes more than it holds, so watch the
   per-frame `[webgpu]` passes and ring copies.
3. **Download cache.** `?cachemb=N` caps the file cache. It is a ceiling, not a reservation: a game that reads
   200 MB holds 200 MB however large the cap is. Measured on a diagnostic relink (see
   [PERF-REPORT.md](PERF-REPORT.md#3-what-the-build-measures-today)), a boot peaked at 204 MB of this build's 682 MB
   cap (the page default is 640 MB; a build's number comes from `--mem-limit-gb`) with no re-downloads; a 64 MB cap
   re-downloaded 163 MB, and 256 MB re-downloaded nothing. The default stays until a game streams more than it
   holds.
4. **Dead code and module size.** `--wasm-opt` is the supported size lever (measured: 51.3 -> 48.6 MB, 5% on one UE2
   build, before the link's other passes). `--opt -Os` and `--opt -Oz` trade speed for a smaller module;
   `--lto` (experimental) can inline across the lifted code and the runtime. `--opt -Oz` and `--lto` rebuild every
   lifted source, so they are A/B tests for the baseline, not defaults; minification does not apply.
5. **Allocator and initial memory.** The guest heap is the runtime's own 64 KB-unit allocator, not dlmalloc, so
   `-sMALLOC=` would only change the host heap. `INITIAL_MEMORY` is 64 MB and grows as needed; raising it reserves
   address space and buys nothing on web. `--mem-mb` sets the guest limit (a normal build holds up to 3584 MB, since
   the whole module gets 4 GB) and `--mem-limit-gb` caps the game including the cache and video memory; lower
   `--mem-limit-gb` when the tab, not the game, is the problem (on an 8 GB machine, for example).
6. **Package compression.** `--compress` deflates the parts in 1 MiB blocks so reads stay random access (audio is
   left alone). Blocks are decoded with the browser's `DecompressionStream("deflate-raw")`; there is no lz4 decoder
   on the page, so lz4 is out of scope.
7. **Unused systems.** Already switchable: `--no-debug-panel` for release (it also removes the debug hooks),
   `--game-dlls`, `--no-system-dlls` and `--backend`.
8. **Cook only the shaders in use.** Does not apply: UEWASM ships the game's own shader cache and paks without
   cooking. Identical bytecode already shares one translation, and a shader is reflected only when first drawn, so
   the levers are the game's own quality settings and the page's background shader compile.
9. **Lower resolution or simpler render modes.** The last lever, and only after 1–8 have been measured:
   `r.ScreenPercentage 70` first (it keeps the UI sharp), then `--resolution` or `?res=`.

### More than 3.5 GB of game memory: `--mem64`

Some games need more than a normal build can hold. Rocket League, for example, loads its whole shader cache
(about 3.95 GB unpacked) when it starts. `--mem64` builds the module with 64-bit WebAssembly memory, which browsers
allow up to 16 GB, so `--mem-mb` can go up to 15360. Asking for more than 3584 MB turns it on by itself, and the
build says so.

- **It costs speed.** Every guest memory access uses 64-bit addresses and a bounds check that a normal build mostly
  gets for free. Use it only for games that run out of memory without it.
- **It needs WebAssembly memory64**: current Chrome, Edge or Brave. Other browsers get a message on the page
  instead of the game.
- **Raise `--mem-limit-gb` too.** The limit includes the game memory: at the default of 8, video memory shrinks as
  `--mem-mb` grows, down to its 512 MB minimum from about 6800 MB.
- It compiles into its own object folders (`wobj_m64…`, and `obj_m64` for `--native`), so a normal build of the
  same game keeps its compiled files.

A 64-bit UE3 game with a large shader cache (Rocket League) needs about 7 GB of game memory (`--mem-mb 7168`, which
turns on `--mem64`). Each running copy then uses about 10 GB of RAM: close other copies, and close the tab rather
than reloading it, because a reload doesn't free the old copy right away.

## Optimization catalogue

Every optimization for Unreal Engine games on desktop and in the browser appears once, under one ID, in the page whose
metric it mainly moves. Memory, loading, download and startup items are here; CPU, GPU, frame-pacing and rendering items
are in [FPS.md](FPS.md#optimization-catalogue). The rankings, checklists and benchmark tables refer to items by ID, and an
ID that is not on this page is on the other one.

### How to read the catalogue

**Evidence labels.** Impact claims are only as good as their source, so every item carries one:

| Label | Meaning |
|---|---|
| **B** | Benchmarked in this project (numbers in [FPS.md](FPS.md), [RAM.md](RAM.md), [PERF-REPORT.md](PERF-REPORT.md)) |
| **D** | The mechanism is documented by Epic, Emscripten, V8, W3C or similar, but no number is given for a typical game |
| **T** | Theoretical or community-reported: it follows from how the system works, and has not been measured here |

**Impact bands** are rough, per-scene and not guarantees: Low is under about 5%, Medium about 5–20%, High over about
20% of the metric the item affects. They are an ordering aid, not a promise. Only items labelled **B** have a measured
number.

**Who can apply it.** A static recompile ships the game exactly as released, so the person porting it cannot re-cook
content, change engine code or change the game's compile flags. Each item says which applies:

- **Dev** needs the project source or content (re-cook, change assets, engine or project settings baked into the build).
- **Port** can be done on a finished game: console variables through `--game-arg=-ExecCmds="..."`, config in the save
  folder, UEWASM build flags, hosting, or runtime changes in `runtime/`.

Cvar names are the standard Unreal ones. They change between engine versions, and a shipped game may have stripped
some, so check each exists (type it in the game console) before relying on it.

**Method.** Measure first, change one thing, keep it only if the target metric improves and nothing else regresses
([FPS.md](FPS.md#a-repeatable-baseline), [RAM.md](RAM.md#baseline-first)). Profile packaged builds: editor numbers
mislead (Epic's GC debugging notes say the same).

### Universal optimizations (native and WASM)

Each entry: what it is and why it helps, then a line of facts. `UE` is 4, 5 or both; UE3 is not covered by the tags (see the UE3 note at the end of [Sources](#sources)).

#### U1. Texture streaming
Textures load only the mip levels the camera needs, inside a fixed pool, so a scene with 10 GB of textures can run in
a few hundred MB. It cuts RAM and GPU memory and loading time, and costs blurry textures (pop-in) when the pool is too
small.
- Affects RAM, GPU memory, loading · Impact **High** · Production safe · UE both · Evidence **D** · Applies **Port**
- Cvars `r.Streaming.PoolSize` (a reservation, not measured use), `r.Streaming.MipBias`,
  `r.Streaming.MaxEffectiveScreenSize`, `r.Streaming.UseFixedPoolSize`, `r.Streaming.LimitPoolSizeToVRAM`.
  Project side: texture group LOD bias, Max Texture Size.

#### U2. Virtual textures
Streams textures in tiles through a fixed physical pool and one indirection, so memory is bounded by the pool and not the
texture count. Best for large texture sets (landscape, big atlases). Costs a shader indirection and a pool that must be
sized to the working set; an oversubscribed pool drops visible tiles and causes IO and flicker.
- Affects RAM, GPU memory · Impact **Medium** · Safe with sizing · UE both (more complete in 5) · Evidence **D** · Applies **Dev** (content setting), pool size by **Port**
- Cvars `r.VT.PoolSizeScale` (pools must allow scaling and the change may only apply at startup), `r.VT.Residency.Notify 1`,
  and the console command `r.VT.DumpPoolUsage` (a command, not a variable). UE4.27's cvar list has `r.VT.PoolSizeScale`
  but not `r.VT.Residency.Notify`, so the residency warning is UE5-only.

#### U3. Texture compression and size
GPU block-compressed formats (BC1/BC3/BC7 on desktop, ASTC on mobile) are 4–8 times smaller than RGBA8 in memory and
bandwidth, and the hardware samples them directly. Lower max size and mip bias help further. Costs some quality in BC
artefacts. In a browser it only holds if the adapter exposes the matching WebGPU texture-compression feature; without it
the textures are decoded to a larger format (see W15).
- Affects RAM, GPU memory, download, bandwidth · Impact **High** · Safe · UE both · Evidence **D** · Applies **Dev** to change, **Port** to keep (check adapter support)

#### U4. Async loading and asset streaming
Loads packages on another thread in time slices so the game thread never waits on IO. Cuts load hitches, not total load
time. Costs higher peak memory while data is in flight, and objects that appear late.
- Affects loading, frame pacing · Impact **High** (hitches) · Safe · UE both · Evidence **D** · Applies **Dev**, partly **Port**
- Whether the async loading thread runs is a project setting (Streaming), not something to flip at run time: Epic's
  console variable reference describes `s.AsyncLoadingThreadEnabled` as a placeholder that is not used at runtime. Time
  budgets, all in that reference: `s.AsyncLoadingTimeLimit` (default 5 ms per frame), `s.AsyncLoadingUseFullTimeLimit`
  (default 0: use the whole limit even when blocked on IO), `s.PriorityAsyncLoadingExtraTime` (default 15 ms extra during
  a high-priority load) and `s.LevelStreamingActorsUpdateTimeLimit` (default 5 ms). `s.AdaptiveAddToWorld.Enabled`
  (default off) replaces the last one with an adaptive time slice. Epic's level streaming hitching guide also describes an
  experimental `s.UseUnifiedTimeBudgetForStreaming 1` (UE 5.6) that lets either budget use the other's spare time; that
  name is not in the 5.9 reference, so check it exists in your version. Soft references and the Asset Manager keep heavy
  assets out of memory until needed.

#### U5. Loading spike reduction
Hitches at level load and unload come from many things finishing in one frame: component registration, actor
construction, GC after unload, shader compile. Spread them with time limits, stream levels in smaller pieces, prestream
before the player arrives, and keep `s.ForceGCAfterLevelStreamedOut 0` where an incremental purge is enough. Costs a
longer total time to a fully loaded area.
- Affects frame pacing, loading · Impact **High** (perceived) · Safe · UE both · Evidence **D** · Applies **Dev**, cvars by **Port**
- Cvars `s.LevelStreamingActorsUpdateTimeLimit`, `s.UnregisterComponentsTimeLimit` (default 1 ms per frame for actor
  unregistration during streaming; 0 turns time slicing off) and `s.ForceGCAfterLevelStreamedOut` (default on: forces a GC
  after levels stream out to reclaim memory at the cost of a hitch; World Partition turns it off itself).

#### U6. Large world streaming
World Partition (UE5) or World Composition and streaming volumes (UE4) load only cells near the player, with Data Layers
for optional content and HLODs for the distance. Memory and load time then scale with the loading range and not world
size. Costs cell-boundary hitches if the range or budgets are wrong, and authoring work.
- Affects RAM, loading, CPU · Impact **High** for large maps · Production safe · UE both (World Partition is 5) · Evidence **D** · Applies **Dev**
- Settings World Partition cell size and loading range, HLOD layers. Cvars `wp.Runtime.OverrideRuntimeSpatialHashLoadingRange`
  (`-grid=<index> -range=<value>`; only for a world whose runtime hash is Spatial Hash) and the HLOD cvars `wp.Runtime.HLOD.ForceDisableShadows`
  (HLOD actors stop casting shadows) and `wp.Runtime.HLOD.WarmupEnabled` / `wp.Runtime.HLOD.WarmupNumFrames`
  (delays cell unload a few frames so HLOD assets are ready; costs a little memory for those frames).

#### U7. Garbage collection tuning
Reachability analysis walks every UObject, so cost grows with object count and shows as a periodic hitch. Options: raise
the purge interval, use the "disregard for GC" pool for permanent objects, and (UE 5.4+, experimental) spread
reachability across frames. Costs memory held longer, and incremental analysis needs `TObjectPtr` and is documented as
not fully thread safe.
- Affects CPU, frame pacing, RAM · Impact **Medium** · Safe except incremental mode · UE both for the purge interval, UE5 only for the incremental `gc.*` cvars (absent from 4.27's cvar list; a secondary source says 5.4+, Epic's page names no version) · Evidence **D** · Applies **Dev**, cvars by **Port**
- Cvars `gc.TimeBetweenPurgingPendingKillObjects` (game-time seconds between purges; default 61.1 in the 5.9 reference,
  also the project setting "Time Between Purging Pending Kill Objects"), `gc.AllowIncrementalReachability` and `gc.IncrementalReachabilityTimeLimit` (both on Epic's incremental GC page,
  which sets them to 1 and 0.002 in `DefaultEngine.ini` `[ConsoleVariables]`, labels the feature Experimental, and also
  names `gc.AllowIncrementalGather` and `gc.ContinuousIncrementalGC`). Project setting: Size of the disregard-for-GC pool.

#### U8. Reduce UObject count
Every actor, component and widget is a UObject that the GC, tick and replication must visit. Fewer, larger things cost
less: merge static actors, replace many small components with one instanced component, avoid per-item widgets in big
lists (use virtualised list views). Costs authoring effort.
- Affects CPU, RAM, GC · Impact **Medium to High** · Safe · UE both · Evidence **T** · Applies **Dev**
- Tools `obj list`, `stat uobjects`-style listings, `memreport -full`, the Low Level Memory Tracker (`-llm`).

#### U9. Object pooling
Reuses actors or components instead of spawn and destroy, which avoids construction cost, allocator churn and GC
pressure. Costs memory held while idle and the bug risk of stale state on reuse.
- Affects CPU, frame pacing, RAM fragmentation · Impact **Medium** (spawn-heavy games) · Safe if state is reset · UE both · Evidence **T** · Applies **Dev**

#### U10. Memory fragmentation reduction
Long sessions fragment the heap, leaving free memory that cannot satisfy a large request. Reduce by pooling, avoiding
per-frame large allocations, using the engine's size-class allocator (Binned) and allocating long-lived data together.
Costs a little overhead per size class. For a browser the effect is stronger because linear memory never shrinks (W3).
- Affects RAM · Impact **Medium** · Safe · UE both · Evidence **T** · Applies **Dev**

#### U19. Shader optimization and permutation control
Fewer shader permutations means less shader memory, shorter compile and cooking time, and fewer pipeline stalls.
Drop unused features and vertex factories, share material shader code, and keep the shader cache to what ships. Costs
feature loss if over-trimmed.
- Affects RAM, startup, compile time, hitches · Impact **Medium** · Safe · UE both · Evidence **D** · Applies **Dev** (cooker); no effect on a finished game ([PERF-REPORT.md](PERF-REPORT.md#1-checklist-items-that-do-not-apply))

#### U26. Audio streaming and memory
Decoded audio is large. Stream long sounds from disk, keep short effects in memory compressed (decoded on play), cap
concurrent voices and sound quality per platform. Costs IO and a decode on play. Saves RAM, not FPS.
- Affects RAM, loading · Impact **Medium** · Safe · UE both · Evidence **D** · Applies **Dev**, voice caps by **Port** if exposed
- Settings Audio Quality Settings (max channels), per-sound loading behavior. Stream caching cvars from Epic's audio
  stream caching pages: `au.streamcaching.TrimCacheWhenOverBudget`, `au.streamcaching.MinimumCacheUsage` (read before
  the streaming manager starts, so it only applies at startup) and `au.streamcache.SoundWaveDefaultLoadingBehavior`
  (default behavior when a sound wave loads; the reference spells it `streamcache`, without `ing`, and an earlier
  version of this guide had the words in the wrong order).

### Native-only optimizations

These need a source build or a custom target, or only exist on desktop. None applies to a finished recompiled game.
The rest are in [FPS.md](FPS.md#native-only-optimizations).

#### N4. Native memory allocators
Unreal's default Binned allocators use size-class pools to keep fragmentation and lock contention low; alternatives
(for example the ANSI allocator, or a third-party one built into the engine) trade throughput, memory and fragmentation
differently. Epic's 5.9 command-line reference lists no allocator-selection switch (only unrelated
`mallocframeprofiler`, `poisonmallocproxy` and `purgatorymallocproxy`; part of that page was read second-hand), so the
choice is made in the engine build, not at launch. Test on a long session, not a short one. Impact **Low to Medium** · Safe with testing · Evidence **T**.

#### N5. Async IO, IoStore and compression
IoStore with the async loader reads packages in large aligned chunks and decompresses them on worker threads; Oodle
compression (Kraken, Mermaid, Selkie in the engine) trades load time against package size. DirectStorage reads and
decompresses on the GPU path to cut CPU decompression cost; a first-party Unreal integration is not confirmed in the
sources found, so treat it as not available unless Epic's release notes say otherwise. Impact **Medium to High** for
load time · Safe · Evidence **D** for IoStore and Oodle, **T** for DirectStorage.
- Packaging `-iostore`, `-compressed`, pak chunking.

### WASM-specific optimizations

For UEWASM, the game is a recompiled Windows binary, so most items here are build flags, hosting and runtime changes.
Browser support notes come from the sources at the end; verify against current release notes (caniuse, Chrome Platform
Status, Mozilla and WebKit trackers) before shipping. The rest are in [FPS.md](FPS.md#wasm-specific-optimizations).

#### W1. wasm32 versus Memory64
A normal build has 32-bit addresses and a 4 GB ceiling; Memory64 (spec feature, Wasm 3.0) uses 64-bit addresses up to 16 GB.
Guard pages cheaply catch out-of-bounds in 32-bit memory, but not in 64-bit, so engines use explicit bounds checks and
every guest access costs more; one study of V8 and others measured software checks more than doubling run time on
memory-heavy code ([Döllerer and Engelke](https://dl.acm.org/doi/10.1145/3689490.3690400)), while a two-level guard-page
scheme cut that to about 13%. Emscripten with Memory64 also passes pointers to JavaScript as BigInt, which is slower on
hot glue calls. Use it only for games over about 3.5 GB (`--mem64`).
- Browser support Chrome 133+; Firefox recent but sources disagree on version and flag; Safari is the laggard (preview at best). Feature-detect and keep a 32-bit path.
- Tradeoffs speed, compatibility. Evidence **T** for the factor, **B** for RAM use (a Rocket League copy uses about 10 GB).

#### W2. Initial heap sizing and memory growth
`INITIAL_MEMORY` reserves a starting size, and `ALLOW_MEMORY_GROWTH` grows it on demand (geometric overgrowth is the
default; a linear step is optional). Growing is not free: the engine may have to reserve and map a new region, and shared
memory (pthreads) makes growth costlier because every thread's views must refresh. Starting too large only reserves
address space; starting too small causes repeated growth during loading. UEWASM uses 64 MB initial. Costs: none large.
- Browser support all. Evidence **D**. Flags `-sINITIAL_MEMORY`, `-sALLOW_MEMORY_GROWTH`, `-sMEMORY_GROWTH_GEOMETRIC_STEP`, `-sMAXIMUM_MEMORY`.

#### W3. Linear memory never shrinks
WebAssembly memory can grow but cannot give pages back to the host; a proposed `memory.discard` would zero a range and
hint the OS to drop it, but it is not widely available. So the peak is permanent, and loading spikes become the tab's
steady cost. Mitigate by lowering peaks (U1, U5, E2), zeroing freed blocks so the OS can compress them (UEWASM does,
[RAM.md](RAM.md)), and pooling (U10). Source [memory-control proposal](https://github.com/WebAssembly/memory-control/blob/main/proposals/memory-control/discard.md).
Evidence **D**.

#### W5. Module size, dead code elimination and link-time optimization
Smaller modules download faster, compile faster and hold less machine code in RAM. Levers: `--gc-sections` (default),
`-Os`/`-Oz` for cold code, `-sFILESYSTEM=0` and a tight `-sENVIRONMENT` for hand-written ports, dropping unused system DLLs
in a recompile (`--no-system-dlls`), and thin LTO (`-flto=thin`, UEWASM `--lto`) to inline across the lifted code and
runtime. Cold-code policy (build never-executed functions at `-Oz`) is in E1. Costs: LTO makes links slow. Evidence **B**
for `--wasm-opt`, **T** for the rest.

#### W7. Browser compile cache and startup compile
V8 compiles WebAssembly in two tiers: a fast baseline first, then optimised code for hot functions in the background. It
caches optimised code only for streaming compilation (`compileStreaming`/`instantiateStreaming`) of a resource over about
128 kB, keyed by URL and invalidated when the file or V8 changes (about every six weeks); baseline code is not cached.
A module decompressed in script and compiled from a buffer therefore skips the cache. Serve one module with
`Content-Encoding` (brotli or gzip) and compile it with streaming so the second launch skips optimised compilation.
Lazy compilation exists as an opt-in V8 mode and is not something a page can turn on. Costs hosting changes. Evidence **D**
(Chrome/V8 docs), not yet measured here ([RAM.md](RAM.md)).

#### W8. Asset caching: HTTP cache, IndexedDB and the Cache API
Game data is hundreds of MB. The HTTP cache and Cache Storage keep whole responses; IndexedDB stores blobs and
suits keyed chunks; the Origin Private File System offers fast random access from workers. UEWASM serves reads from a
block cache, remembers what startup read and prefetches it next time, and uses IndexedDB for saves. Browser storage quotas
are per origin and the browser may evict under pressure, so ask for persistent storage (`navigator.storage.persist()`) for
large caches. Costs: quota and eviction risk. Evidence **B** for prefetch behaviour ([FPS.md](FPS.md)).

#### W10. Streaming downloads and streaming decompression
`fetch` returns a stream, so data can be consumed while downloading, decompressed with `DecompressionStream`, and
handed to the game without a full buffer. `DecompressionStream` supports gzip, deflate and deflate-raw (UEWASM uses
deflate-raw in 1 MiB blocks for random access); brotli and zstd are not available there, so brotli is a hosting-level
choice (`Content-Encoding: br`). HTTP Range requests let the page fetch only the part a read needs. UEWASM `--compress`
cut Rocket League's code download from 311 MB to 59 MB with gzip parts. Costs: CPU for decode, no random access in a
single compressed stream. Evidence **B**.

#### W16. Startup, progressive loading and lazy initialization
Time to first frame is download, compile, then engine init. Download module parts in parallel, compile with streaming,
show a loading UI at once, and start before all data arrives by prefetching what the first level reads. Defer what is not
needed to start: audio devices, network clients, online services, optional shader warm-up. The browser's own first-minute
slowness (baseline code before tier-up) is separate: judge frame rate after warm-up. Costs: first-use latency of deferred
parts. Evidence **B** (prefetch, 30 s to first frame on one build) and **D**.

#### W17. Browser memory limits and differences
Each tab has an address-space and memory limit well below the machine's RAM, tighter on mobile and on Safari. 32-bit
modules cap at 4 GB; Memory64 raises that only where supported. Chrome and Edge have the most complete WebGPU, threads and
Memory64 support, Firefox ships WebGPU on some platforms and needs isolation for threads, and Safari trails on Memory64 and
module-size tolerance. Epic's own experimental web target (UE 5.9 Preview, per secondary sources) targets desktop WebGPU
browsers, uses the mobile renderer without Nanite or Lumen, and reports about 2 GB as the practical memory ceiling.
Always feature-detect (WebGPU, Memory64, `crossOriginIsolated`, `DecompressionStream`) and give a clear message when
missing. Evidence **D**/**T**.

### RAM optimization ranking

Highest expected savings first, for a large Unreal game in a browser. Per item: expected savings, typical scenario, risk,
and whether numbers are observed. "Observed" means measured in this project; "theoretical" means reasoned from how the
system works.

| # | Item | Expected savings | Typical scenario | Risk | Numbers |
|---|---|---|---|---|---|
| 1 | W1 avoid Memory64, with E2 peak flattening | Up to several GB of peak; a Rocket League copy is about 10 GB | Game that loads a huge cache then frees it | Game may not fit | Observed (RAM use), theoretical (savings) |
| 2 | U1 texture pool and mip cuts (`r.Streaming.*`, `?gpumb`) | Hundreds of MB to GB, guest and GPU | Open worlds, large texture sets | Pop-in | Theoretical here, documented mechanism |
| 3 | U17 resolution scale | Hundreds of MB of GPU memory at 1440p | GPU-bound, integrated GPU | Softer image | Theoretical |
| 4 | U3 / W15 keep textures compressed | 4–8x on textures if the adapter lacks BC | Adapters without BC support | None | Documented |
| 5 | W5 / E1 smaller module and cold code | Hundreds of MB of machine code | 300 MB modules | Slower rare paths | Observed (5% `--wasm-opt`), rest theoretical |
| 6 | U6 / U4 streaming and world partition | Memory scales with range, not world | Large maps | Hitches at borders | Documented |
| 7 | U15 shadow resolution and cascades | Tens to hundreds of MB VRAM | Shadow-heavy scenes | Lower quality | Documented |
| 8 | U7 GC / U8 object count / U9 pooling | Tens of MB, plus fewer spikes | Long sessions | Stale-state bugs | Theoretical |
| 9 | W8 cache cap (`?cachemb`) | Up to the cap | Games that stream more than they hold | Re-downloads | Observed (204 MB boot peak; 64 MB cap refetched 163 MB) |
| 10 | U26 audio streaming | Tens to hundreds of MB | Games decoding audio into memory | IO and decode on play | Documented |
| 11 | E6 drop shader bytecode after pipeline creation | Tens of MB (45 MB bytecode in Rocket League) | Many shaders | Hash-keyed cache needed | Theoretical |

### Experimental optimizations (memory and loading)

These need engine changes, new runtime code or custom allocators, and are not widely benchmarked. All are
**experimental**. Items marked UEWASM apply to the static recompile. More are in
[FPS.md](FPS.md#experimental-optimizations-cpu-and-rendering).

- **E1. Cold-code policy (UEWASM).** Record which lifted functions run in a normal session; build never-run functions
  at `-Oz`, or leave them to the slow path. Aims at module size, machine-code RAM and startup. Risk: a rare path runs
  slowly.
- **E2. Load-spike shim for a specific game (UEWASM).** A game that reads a huge buffer, uses it and frees it leaves its
  peak resident. A runtime shim serves such reads in smaller pieces or lazily, which may also avoid Memory64. Highest
  expected value for the largest games (Rocket League's 3.95 GB cache).
- **E6. Drop shader bytecode after pipeline creation (UEWASM).** Keep a hash, not the bytes. Small but cheap.
- **E7. Lazy mapped-file views (UEWASM).** If `CreateFileMapping` views copy the whole file into the guest heap, a mapped
  pak costs twice; filling pages on first touch caps it at what the game reads.
- **E12. Custom native allocator or engine-level pooling (native, source build).** Tune size classes to the game's actual
  allocation profile; needs a long-session fragmentation measurement to justify.

### Checklist: memory, loading and packaging

##### RAM
- [ ] Texture streaming pool sized for the target (U1)
- [ ] Virtual texture pools sized to the working set (U2)
- [ ] Peak memory, not only average, recorded (W3)
- [ ] Audio streamed or capped (U26)
- [ ] Fragmentation checked in a long session (U10)

##### Asset loading
- [ ] Async loading with time limits (U4)
- [ ] Load and unload spikes spread (U5)
- [ ] World streaming range and budgets set (U6)
- [ ] First-visit hitches checked, with PSO precaching or pre-warming (U20, W11)

##### Audio
- [ ] Voice limit and quality set per platform (U26)
- [ ] Long sounds streamed (U26)

##### Packaging
- [ ] Shipping configuration, logging and checks stripped (N1)
- [ ] Packages compressed and chunked sensibly (N5, W10)
- [ ] Shader cache limited to what ships (U19)

##### Native-only
- [ ] Allocator tested on a long session (N4)
- [ ] IoStore and compression settings measured for load time (N5)

##### WASM-only
- [ ] Memory64 only if the game needs it (W1)
- [ ] Heap sizing and growth reviewed (W2)
- [ ] Module size reduced, unused DLLs dropped (W5)
- [ ] Module served for streaming compile and code cache (W7)
- [ ] Asset cache, prefetch and storage persistence set (W8)
- [ ] Streaming download and decompression verified (W10)
- [ ] Startup deferred for audio, network and optional systems (W16)
- [ ] Chrome, Firefox and Safari feature detection and messages in place (W17)

### Benchmark expectations: memory, loading and startup

Cells use the bands defined above, or a measured number with its source. A dash means no meaningful effect. Everything
not marked **B** is an expectation, not a measurement, and should be checked with the baseline command before it is
kept. Rows for CPU and rendering items are in [FPS.md](FPS.md#benchmark-expectations-cpu-gpu-and-rendering).

| ID | RAM | FPS | CPU | GPU | Startup | Loading | Difficulty | Risk | Evidence |
|---|---|---|---|---|---|---|---|---|---|
| U1 texture streaming | High | Low | — | Low | — | Medium | Low | Low | D |
| U3 compression | High | Low | — | Medium | — | Medium | Low (Dev) | Low | D |
| U4 async loading | Low | Medium (hitches) | Low | — | — | High | Medium | Low | D |
| U6 world streaming | High | Medium | Medium | Medium | Low | High | High | Medium | D |
| U7 GC tuning | Low | Low | Medium (spikes) | — | — | — | Low | Medium | D |
| W1 avoid Memory64 | High | Medium | Medium | — | — | — | Low | Medium | B (RAM), T (speed) |
| W5 module size | Medium | — | — | — | Medium | — | Medium | Low | B (5%), T |
| W7 compile cache | Low | — | — | — | High (second launch) | — | Low | Low | D |
| W8 asset cache, prefetch | — | — | — | — | Medium | High | Medium | Low | B (prefetch) |
| W10 streaming and compression | — | — | — | — | Medium | High | Low | Low | B (311 to 59 MB) |
| E2 load-spike shim | High | — | — | — | — | Medium | High | Medium | T |

### Large AAA games ported to WebAssembly

A large game exposes four limits at once: the 4 GB address space, the permanent memory peak, the size of the compiled
module, and the CPU cost of draw calls through a translation layer. In order of leverage:

1. **Get under the Memory64 line (W1, E2, U1).** Pool cuts and load-spike control decide whether a game needs 64-bit
   memory at all, which affects both RAM and speed.
2. **Keep the second launch cheap (W7, W8, W10).** A 300 MB module and hundreds of MB of data make startup the first
   impression; compile caching, streaming and prefetch matter more here than in small games.
3. **Spend the cores (W6, U24).** Heavy games gain the most from real threads.
4. **Cut draw calls and passes (U12, U16, W12).** These are the CPU's biggest line item in a translated renderer.
5. **Measure the whole tab.** `[mem]` excludes compiled code and GPU memory; add the browser task manager or
   `performance.measureUserAgentSpecificMemory()` (isolated pages) to every RAM comparison.

### Sources

- Epic Games: [texture streaming configuration](https://dev.epicgames.com/documentation/en-us/unreal-engine/texture-streaming-configuration-in-unreal-engine),
  [virtual texture memory pools](https://dev.epicgames.com/documentation/unreal-engine/virtual-texture-memory-pools-in-unreal-engine),
  [incremental garbage collection](https://dev.epicgames.com/documentation/en-us/unreal-engine/incremental-garbage-collection-in-unreal-engine),
  [garbage collector internals](https://dev.epicgames.com/community/learning/knowledge-base/ePKR/unreal-engine-garbage-collector-internals).
- Emscripten: [pthreads support](https://emscripten.org/docs/porting/pthreads.html),
  [optimizing code](https://emscripten.org/docs/optimizing/Optimizing-Code.html),
  [settings reference](https://emscripten.org/docs/tools_reference/settings_reference.html).
- V8 and Chromium: [WebAssembly compilation pipeline](https://v8.dev/docs/wasm-compilation-pipeline),
  [Liftoff](https://v8.dev/blog/liftoff), [code caching for WebAssembly](https://v8.dev/blog/wasm-code-caching).
- WebAssembly: [memory-control proposal](https://github.com/WebAssembly/memory-control/blob/main/proposals/memory-control/discard.md),
  [Wasm 3.0](https://webassembly.org/news/2025-09-17-wasm-3.0/), [Memory64 on caniuse](https://caniuse.com/wf-wasm-memory64),
  [WebKit Memory64 bug](https://bugs.webkit.org/show_bug.cgi?id=300538),
  [Performant Bounds Checking for 64-Bit WebAssembly](https://dl.acm.org/doi/10.1145/3689490.3690400).
- Secondary, treat with care: write-ups on the UE 5.9 web target
  ([vbgnt](https://vbgnt.com/blog/unreal-engine-5-9-web-builds/), [SimplyStream](https://simplystream.com/guides/unreal-engine-in-browser)),
  and Memory64 browser-status blogs, which disagree on Firefox and Safari.

Items marked **T** have no source beyond how the systems work.

**Cvar and setting names.** Every cvar named in this page and in [FPS.md](FPS.md) was checked against Epic's own UE 5.9
documentation. The [Console Variables Reference](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-console-variables-reference)
is a single page of about one million characters; it was searched in full in a browser, and these names are in its tables:
`a.URO.Enable`, `a.URO.ForceAnimRate`, `a.ParallelAnimUpdate`, `au.streamcaching.*`,
`au.streamcache.SoundWaveDefaultLoadingBehavior`, `fx.Niagara.QualityLevel`, `gc.AllowIncrementalReachability`,
`gc.IncrementalReachabilityTimeLimit`, `gc.TimeBetweenPurgingPendingKillObjects` (default 61.1 s there),
`r.AllowOcclusionQueries`, `r.AllowSubPrimitiveQueries`, `r.AmbientOcclusionLevels`, `r.BloomQuality`,
`r.DepthOfFieldQuality`, `r.GTSyncType`, `r.HZBOcclusion`, `r.LightShaftQuality`, `r.Lumen.DiffuseIndirect.Allow`,
`r.Lumen.Reflections.Allow`, `r.MaterialQualityLevel`, `r.MeshDrawCommands.DynamicInstancing`, `r.MotionBlurQuality`,
`r.OneFrameThreadLag`, `r.PSO.RuntimeCreationHitchThreshold`, `r.PSOPrecaching`, `r.PSOPrecache.ProxyCreationDelayStrategy`,
`r.ScreenPercentage`, `r.Shadow.CSM.MaxCascades`, `r.Shadow.DistanceScale`, `r.Shadow.MaxCSMResolution`,
`r.Shadow.MaxResolution`, `r.Shadow.RadiusThreshold`, `r.Shadow.Virtual.Enable`, `r.SkeletalMeshLODBias`, `r.SSR.Quality`,
`r.StaticMeshLODDistanceScale`, `r.Streaming.LimitPoolSizeToVRAM`, `r.Streaming.MaxEffectiveScreenSize`,
`r.Streaming.MipBias`, `r.Streaming.PoolSize`, `r.Streaming.UseFixedPoolSize`, `r.TemporalAA.Upsampling`,
`r.ViewDistanceScale`, `r.VolumetricFog`, `r.VSync`, `r.VT.PoolSizeScale`, `r.VT.Residency.Notify`, `rhi.SyncInterval`,
`rhi.SyncSlackMS`, `s.AdaptiveAddToWorld.Enabled`, `s.AsyncLoadingThreadEnabled`, `s.AsyncLoadingTimeLimit`,
`s.AsyncLoadingUseFullTimeLimit`, `s.ForceGCAfterLevelStreamedOut`, `s.LevelStreamingActorsUpdateTimeLimit`,
`s.PriorityAsyncLoadingExtraTime`, `s.UnregisterComponentsTimeLimit`, the four `sg.*Quality` groups, `t.MaxFPS` and
`wp.Runtime.HLOD.ForceDisableShadows` / `wp.Runtime.HLOD.WarmupEnabled` / `wp.Runtime.HLOD.WarmupNumFrames`. (An earlier
draft named `wp.Runtime.HLOD.ForceDisable`, which is not a variable; it came from a third-party post and was a prefix of
`ForceDisableShadows`.)

Confirmed on other Epic pages because they are not in that table: the other `r.PSOPrecache.*` names and
`r.PSOPrecache.Validation` (PSO precaching page); `r.RHIThread.Enable` (parallel rendering overview, spelled lowercase);
`a.Budget.Enabled` and `a.Budget.BudgetMs` (animation budget allocator page; plugin cvars); `bAllowLTCG`, `bPGOProfile`,
`bPGOOptimize` and `MinCpuArchX64` (Build Tool target reference); `wp.Runtime.OverrideRuntimeSpatialHashLoadingRange`
(World Partition page); `-USEALLAVAILABLECORES` and `-onethread` (command-line reference). `r.VT.DumpPoolUsage` is a
console command, not a variable, so it is not in the table. `s.UseUnifiedTimeBudgetForStreaming` is named only in Epic's
level streaming hitching guide and is absent from the 5.9 reference. No allocator-selection switch is listed in the
command-line reference. The "default" values in the reference are what the documentation generator captured, not
necessarily what a shipped game uses. The checks above cover UE 5.9.

**UE4.27.** Epic publishes no console variable reference for UE4 (its 4.27 URL redirects to a C++ page), so UE4 was
checked against [framedsc's UE 4.27 listing](https://framedsc.com/GeneralGuides/ue4_commands.htm), a third-party dump of
the engine's own `Help` output (4,595 entries, read in full). Present by exact name: `a.ParallelAnimUpdate`,
`a.URO.Enable`, `a.URO.ForceAnimRate`, `au.streamcaching.MinimumCacheUsage`, `au.streamcaching.TrimCacheWhenOverBudget`,
`au.streamcache.SoundWaveDefaultLoadingBehavior`, `fx.Niagara.QualityLevel`, `gc.TimeBetweenPurgingPendingKillObjects`,
`r.AllowOcclusionQueries`, `r.AllowSubPrimitiveQueries`, `r.AmbientOcclusionLevels`, `r.BloomQuality`,
`r.DepthOfFieldQuality`, `r.GTSyncType`, `r.HZBOcclusion`, `r.LightShaftQuality`, `r.MaterialQualityLevel`,
`r.MeshDrawCommands.DynamicInstancing`, `r.MeshDrawCommands.LogDynamicInstancingStats`, `r.MotionBlurQuality`,
`r.OneFrameThreadLag`, `r.RHIThread.Enable`, `r.ScreenPercentage`, `r.Shadow.CSM.MaxCascades`, `r.Shadow.DistanceScale`,
`r.Shadow.MaxCSMResolution`, `r.Shadow.MaxResolution`, `r.Shadow.RadiusThreshold`, `r.SkeletalMeshLODBias`, `r.SSR.Quality`,
`r.StaticMeshLODDistanceScale`, `r.Streaming.*` (all five used here), `r.TemporalAA.Upsampling`, `r.ViewDistanceScale`,
`r.VolumetricFog`, `r.VSync`, `r.VT.PoolSizeScale`, `rhi.SyncInterval`, `rhi.SyncSlackMS`, `s.AsyncLoadingThreadEnabled`,
`s.AsyncLoadingTimeLimit`, `s.AsyncLoadingUseFullTimeLimit`, `s.ForceGCAfterLevelStreamedOut`,
`s.LevelStreamingActorsUpdateTimeLimit`, `s.PriorityAsyncLoadingExtraTime`, `s.UnregisterComponentsTimeLimit`, the four
`sg.*Quality` groups and `t.MaxFPS`.

**Not in UE4.27's list, so UE5-only or plugin-only:** the incremental GC cvars (`gc.AllowIncrementalReachability`,
`gc.IncrementalReachabilityTimeLimit`, `gc.AllowIncrementalGather`, `gc.ContinuousIncrementalGC`); the Lumen cvars; the
whole PSO precaching family (`r.PSOPrecaching`, `r.PSOPrecache.*`) and `r.PSO.RuntimeCreationHitchThreshold` (UE4 has no
runtime precaching, only a bundled PSO cache); `r.Shadow.Virtual.Enable` (Virtual Shadow Maps); `r.VT.Residency.Notify`;
`s.AdaptiveAddToWorld.Enabled` and `s.UseUnifiedTimeBudgetForStreaming`; and every `wp.*` cvar (World Partition).
`a.Budget.Enabled` and `a.Budget.BudgetMs` are also missing from that list because the Animation Budget Allocator plugin
registers them. They are confirmed on Epic's own
[UE 4.27 Animation Budget Allocator page](https://dev.epicgames.com/documentation/unreal-engine/animation-budget-allocator?application_version=4.27),
which enables the system with `a.Budget.Enabled 1`, documents `a.Budget.BudgetMs`, and lists about two dozen more
`a.Budget.*` tuning cvars. They exist only while the plugin is loaded. `r.VT.DumpPoolUsage` is a command and was not
matched by name. A UE4 game earlier than 4.27 may differ again. Type a name in the game's console to see whether a
shipped game still has it.

**UE3.** None of the cvars above appear in Epic's UE3 documentation, which describes configuration through `.ini` files
and a smaller set of console commands (the console variable manager is a UE4 feature). I checked the UDK command list and
settings pages only, not a UE3 engine dump, so a licensee build could differ. The catalogue's `UE` tags mean UE4 and UE5 only, and items
for Virtual Textures, World Partition, PSO precaching, Niagara and the Animation Budget Allocator have no UE3
counterpart. Epic's own UDK documentation (the UE3 docs, read in a browser) confirms these UE3 equivalents:
- `[TextureStreaming]` in the engine ini: `PoolSize` (texture pool in MB; Gears of War is cited at 145 MB) and
  `MemoryMargin` ([Texture Streaming](https://docs.unrealengine.com/udk/Three/TextureStreaming.html)). This is the UE3
  counterpart of `r.Streaming.PoolSize`; per-texture-group LOD bias is set with `TEXTUREGROUP_*` entries.
- System settings ([System Settings](https://docs.unrealengine.com/udk/Three/SystemSettings.html)): `DetailMode` (1–3),
  `DynamicShadows`, `LightEnvironmentShadows`, `MinShadowResolution`, `MaxShadowResolution`, `ShadowTexelsPerPixel`,
  `MaxAnisotropy`, `OnlyStreamInTextures`, `UseVSync`, `ScreenPercentage`, `UpscaleScreenPercentage`, `ResX`, `ResY`,
  `Fullscreen`, `MaxMultiSamples`, `SkeletalMeshLODBias`, `ParticleLODBias`, `Bloom`, `DepthOfField`, `MotionBlur`,
  `AmbientOcclusion`. These are the counterparts of the `r.Shadow.*`, `r.ScreenPercentage`, `r.VSync`, LOD-bias and
  post-process cvars.
- Console commands ([UE3 Console Commands](https://docs.unrealengine.com/udk/Three/ConsoleCommands.html)): `GC`,
  `FPS`, `STREAMING`, `FREEZESTREAMING`, `NUMSTREAMEDMIPS`, `LISTTEXTURES`, `AVAILABLETEXMEM`, `TOGGLERENDERINGTHREAD`,
  `TOGGLEAO`, `FULLMOTIONBLUR`, `SETRES`, `SHADOWMAPSTREAMINGFACTOR` and `LIGHTMAPSTREAMINGFACTOR` (smaller values stream
  out more aggressively).
Not found on those pages: any frame-rate cap equivalent to `t.MaxFPS`, and the frame-smoothing keys
(`bSmoothFrameRate` and related, which appear only in community ini files). Whether a given shipped UE3 game accepts
`-ExecCmds` on its command line was not checked.

**UE2.** UE2 has even less. None of the cvars above appear in Epic's UE2 documentation, which has no ini reference for
rendering or streaming settings, only a console command list
([UE2 Console Commands](https://docs.unrealengine.com/udk/Two/ConsoleCommands.html), read in full in a browser).
Commands confirmed there: `FPS`, `FIXEDFPS [value]` (sets a fixed frame rate), `GARBAGE` (forces a garbage collection),
`FLUSH` (flushes engine caches), `MEM`, `MEMSTAT` and `TEXSTATS` (memory and texture statistics), `STAT`,
`SETRES` / `TEMPSETRES` / `GETCURRENTRES`, `TOGGLEFULLSCREEN`, `BRIGHTNESS` / `CONTRAST` / `GAMMA`, `RENDER`, `RMODE`,
`FIRSTCOLOREDMIP` (D3D), `CORONAS`, `PARTICLES` and `TERRAIN` display toggles. Nothing there sets a texture pool, shadow
resolution, LOD bias or screen percentage. Community sources (not Epic) show the renderer options in a UT2004 ini:
`UseVSync`, `DesiredRefreshRate`, `LevelOfAnisotropy` and `ReduceMouseLag` under `[D3DDrv.D3DRenderDevice]`, and
`MaxClientFrameRate` under `[Engine.LevelInfo]`; these are UT2004-specific, were not confirmed on an Epic page, and a
different UE2 game may use other sections. UEWASM's own UE2 path uses its D3D8/D3D9 renderers
([ARCHITECTURE.md](ARCHITECTURE.md#the-runtime)), so those ini options may not apply there. For UE2 the RAM and FPS
levers in the catalogue are mostly build-side (`--wasm-opt`, `--opt`, module size, caching) and in-game video options,
not cvars.

## Done means

- The startup recursion is fixed and a frame is presented, so `mem_peak_mb` is a real number.
- The baseline is recorded (three runs) in [PERF-REPORT.md](PERF-REPORT.md), and every kept change has a before and
  after from `--baseline`.
- No default was changed without a measured win, and any visual cut is listed with the numbers that forced it.

Status of each item today, with the measurements that exist and the ones that do not:
[PERF-REPORT.md](PERF-REPORT.md#5-ram-pass-status-of-each-item). For the frame rate, see [FPS.md](FPS.md).
