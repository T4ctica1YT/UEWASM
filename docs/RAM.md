# Lowering peak memory

This is the memory plan the [performance report](PERF-REPORT.md) carries out: lower peak memory without changing
what the game looks like. The frame-rate side is [FPS.md](FPS.md); this page is the order of memory work and the
rule for keeping a change.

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

## Done means

- The startup recursion is fixed and a frame is presented, so `mem_peak_mb` is a real number.
- The baseline is recorded (three runs) in [PERF-REPORT.md](PERF-REPORT.md), and every kept change has a before and
  after from `--baseline`.
- No default was changed without a measured win, and any visual cut is listed with the numbers that forced it.

Status of each item today, with the measurements that exist and the ones that do not:
[PERF-REPORT.md](PERF-REPORT.md#5-ram-pass-status-of-each-item). For the frame rate, see [FPS.md](FPS.md).
