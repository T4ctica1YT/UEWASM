# RAM and frame rate: what was measured and what changed

This is the report the [memory plan](RAM.md) and the [frame-rate guide](FPS.md) ask for. It covers the only build
in this checkout (`builds/Shrek2`, an Unreal Engine 2 game) and the build/runtime changes that came out of the pass.
The material behind the two plans is in [FPS.md](FPS.md) (CPU, GPU, shader and download levers, with the
measurements behind them), [RAM.md](RAM.md) (memory levers, the download cache and `--mem64`) and
[DEBUGGING.md](DEBUGGING.md#running-out-of-memory) (`[mem]`, `[memline]`, `?memdebug=1`, `?nozerofree=1`,
`?cachemb`, `?cachetrace`).

## 1. Checklist items that do not apply

| Checklist item | Reality here |
|---|---|
| Cook only used shaders | UEWASM does not cook anything: the game's own shader cache and paks are shipped as they are. The runtime already shares identical bytecode and only reflects a shader when it is first drawn, so there are no permutations to trim in the build. The real levers are the game's own settings (`--quality`) and the page's background shader compile. |
| Lz4 packages | Blocks are decompressed with the browser's `DecompressionStream("deflate-raw")` (`runtime/web/uew_files.js`). It has no lz4; that would need a wasm decoder and would not beat HTTP-level br/zstd. `--compress` (deflate) is the supported switch. |
| emmalloc | The guest heap is the runtime's own 64 KB-unit allocator (`runtime/rt.c`), not dlmalloc. `-sMALLOC=` would only change the host heap (tens of MB), so it stays an experiment. |
| Closure / minify | Removed from current Emscripten, and `game.js` is ~415 KB against 52 MB of module and 624 MB of data. Not where size goes. |
| `-Oz` | Now accepted as `--opt -Oz` (size over speed). |
| LTO | Existed only as `UEW_LTO=thin`; now also `--lto` (opt-in, experimental). |

## 2. The target build cannot produce a baseline yet

`builds/Shrek2` never presents a frame, so the baseline numbers (peak RAM, average FPS, stalling) cannot be
produced for it. What the logs show, in order:

- **A trap that is handled.** `[trap] call to 4000000 from 10c06f08` is an indirect call through a 12-byte-entry
  table inside `msvcr70.dll` (`F_10c06ebd`, `call dword ptr [edi+ecx*4+4]`). The guest reports it, then carries
  on: Direct3D 9 and the Direct3D 8 compatibility layer come up about a second later, window classes register,
  and the first map's packages (`The_Hunt`, `2_Carriage_Hijack_SM`, `1_Shreks_Swamp_SM`, `SH2_Preamble`) load.
- **The real stop is unbounded recursion.** With function names kept in the module, the browser reports
  `RangeError: Maximum call stack size exceeded` with a repeating virtual-call cycle in `core.dll`:

  ```
  F_10a4e830 -> F_10a1c060 -> F_10a5cb50 -> rt_call_ic -> F_10a4e830 -> ...
  ```

  This is not "web being web": the native verification build (`native.exe`) dies with the same guest stack
  (`10a90210 10a90210 10c1b78d ...`) in a host access violation at `strncat`. A 64 MB guest stack (four times
  the default `-sSTACK_SIZE=16MB`) and a name-carrying relink were both tried; the recursion still runs the stack
  out, which is what an unbounded cycle does. Disassembling it (`uewasm-cli disasm`) shows ordinary C++ calling
  through a valid object's vtable (`mov eax,[edi]; call dword ptr [eax+18h]` in `10a1c060`, `call dword ptr
  [edx+1Ch]` in `10a5cb50`), not a lifted-code stub and not the `0x04000000` value from the earlier trap: the guest
  keeps re-entering the same methods through its own object links and never reaches a base case. Both backends
  failing rules out the browser, but not the lifter (native.exe runs the same lifted code), so whether the object
  graph is bad game data or was corrupted by a lifted memory operation is still open.
- **No frame, so no numbers.** `fps_avg` is the browser's animation-frame rate (roughly 50–140 depending on how
  long the run lasts), not a game frame rate;
  `game_fps` is absent because the runtime needs 600 presents before it logs one; `first_present_s` is null;
  `screen_variance` is 0 (blank).

This is a porting bug or bad data (a bad function pointer, or a corrupt object graph that UE2's serialization then
walks), not a performance lever, and it is the memory plan's priority 1 ("fix memory bugs / bad pointers" before
blaming the web). It has to be fixed before any of the numbers below can be filled in.

## 3. What the build measures today

Measured on the build as it stands in the checkout, with `uewasm-cli test builds/Shrek2/web --seconds 10
--report <dir>` (the baseline surface described below; the report directory is not kept):

| Metric | Value |
|---|---|
| package | 674.1 MB (module 51.3 MB; the rest is the game's data) |
| module parts | 3: 24 MiB, 24 MiB, 3.3 MiB |
| graphics context | WebGPU |
| browser frame rate (`fps_avg`) | 50–140 depending on run length (the page's animation frames, not a game frame) |
| game frame rate (`game_fps`) | none: no 600-frame line (never presents) |
| first frame (`first_present_s`) | none |
| peak guest memory (`mem_peak_mb`) | none: the `[mem]` line is every 600 frames |
| file cache (`[files]`, diagnostic relink) | 204 MB peak against the 682 MB cap, 0 MB re-downloaded |
| hitches | none logged |
| startup milestones (server log) | D3D9 + D3D8 ready at about 1.2 s; the first map's packages load after that |
| failure | `RangeError: Maximum call stack size exceeded` before the first frame |

The file-cache figures come from the same build relinked with `--names` and a 64 MB stack (which survives long
enough to load the map packages), run for 40 s at `?cachemb=64`, `?cachemb=256` and the 682 MB cap. Both
larger caps peaked at 204 MB with 0 MB re-downloaded; 64 MB had re-downloaded 163 MB by the time 849 MB had been
fetched. The cap is a ceiling, not a reservation, so it costs only what the game reads.

## 4. What changed in the code

Nothing about the defaults was changed on a hunch. The one RAM item that could be measured without a frame, the
download cache, was measured and did not justify a change (section 3); the upload ring and the video-memory
budget stay as they were until a build renders and the new baseline can show what a change is worth. What was
added is the ability to run those A/B tests and to compare them.

**Runtime (`runtime/`)**

- `?gpumb=N` overrides the video memory reported to the game (`d3d11.c`; Direct3D 11 only, so UE2's D3D8/9 path
  does not read it). The engine sizes its texture and render pools from that number, so this is the "shrink
  runtime pools" lever without lowering resolution.
- `?ringmb=N` resizes the upload ring (`gpu_wgpu.c`), 4–256 MB, for testing the 32 MB default against pass splits
  and ring copies in the per-frame `[webgpu]` line.
- `[frame] first present at N s` is logged once at the first presented frame, and `[fps] N frames: N fps` every
  600 presents, so load time and steady-state frame rate come from the engine rather than the browser's rAF.
- `[files] cache N MB of N MB; N MB downloaded, N MB refetched` every 128 blocks (`uew_files.js`) reports what the
  file cache actually holds and what eviction makes the game download again.

**Harness (`rustlift/src/bin/uewasm-cli/` and the page)**

- `uewasm-cli test` now copies the runtime's `[mem]`, `[fps]`, `[frame]` and `[webgpu] per frame` numbers and the
  build's package/module sizes into `report.json` (`mem_used_mb`, `mem_peak_mb`, `wasm_mb`, `runtime_heap_mb`,
  `shaders`, `game_fps`, `first_present_s`, `hitches`, `draws_max`, `module_mb`, `package_mb`, `cache_mb`,
  `cache_max_mb`, `downloaded_mb`, `refetched_mb`).
- `--baseline <report.json>` prints a per-metric diff and whether it moved the right way, which is the
  "keep only changes that improve" rule as a command.
- `--opt -Oz` and `--lto` are now accepted by the CLI (and `-Oz` in the desktop app's list). Both are opt-in and
  unmeasured here: each changes the compile flags, so it rebuilds every lifted source (hours) and needs a frame
  rate to judge; `--lto` is marked experimental. They are exposed so the next pass can A/B them.

Both new page switches, the report fields and the baseline command are documented in
[FPS.md](FPS.md) and [RAM.md](RAM.md).

## 5. RAM pass: status of each item

Items from the [memory plan](RAM.md):

| Plan item | Status |
|---|---|
| Cook only used shaders | Does not apply (no cooker). Shader dedupe and lazy reflection already exist; `--quality` reduces the game's own permutations. |
| Strip dead code, `-Os`/`-Oz`, LTO, minify | `-Oz` and `--lto` are now available; `--wasm-opt` already exists. `--wasm-opt` measured: a direct binaryen `-O2` pass (what the link asks for) took the module from 51.3 to 48.6 MB, 5% — less than the "about 10%" the docs claimed; the link's other passes can add to that. `-Oz`/`--lto` rebuild every source, so they are left for the next pass. Minify does not apply. |
| Allocator overhead / `initial_memory` | Guest heap is the runtime's own; host heap is small. `-sMALLOC=emmalloc` and `UEW_INITIAL_MEMORY` remain experiments; `INITIAL_MEMORY` is 64 MB and growth is per-need, so raising it buys nothing on web. |
| Compress packages | `--compress` exists (per-1 MiB deflate); lz4 is not available to the browser decoder. |
| Download cache | **Measured.** It is a ceiling, not a reservation: this build's boot peaked at 204 MB of its 682 MB cap with 0 re-downloads, `?cachemb=256` was identical, and `?cachemb=64` re-downloaded 163 MB (19% of 849 MB read). Default unchanged; a smaller cap only helps when a game streams more than it. |
| Remove unused systems | Already switchable: `--no-debug-panel`, `--game-dlls`, `--no-system-dlls`, `--backend`. |
| Shrink runtime pools | `?gpumb` (D3D11 game pools; UE2's D3D8/D3D9 path does not read it) and `?ringmb` (upload ring) now testable without a relink; shader bytecode/reflection and buffer shadows are already reported by `[mem]`. |
| Lower resolution / simpler render modes | `--resolution`, `?res=`, `r.ScreenPercentage`; unchanged until measured. |
| Bad pointers / leaks | This is what blocks the build: see section 2. The tools for it are `?tracering=1`, `?memdebug=1`, `?watch=`, `-DUEW_STORE_CHECK` and `--names`. |

## 6. FPS pass: status of each item

Items from the [frame-rate pass](FPS.md#the-frame-rate-pass-in-order):

| Plan item | Status |
|---|---|
| CPU hot paths | `--threads real` (already documented), `--opt -O3`, `--lto`, `--names` for profiler symbol names. |
| Draw-call overhead | Counters already exist (`[webgpu] per frame`: CB ring hits/copies, resource-group memo/new, passes); nothing was changed without a build that renders to point at the expensive one. |
| Shaders | Background compile is the default; `?skipshaders=1` and `?syncshaders=1` are the switches. No new stutter source was introduced by this pass. |
| Web runtime | Release builds only; the debug panel is `--no-debug-panel` for release. |
| GPU-friendly settings first | `r.ScreenPercentage 70` before `--resolution`, then `--quality medium`/`low`; shadows stay at least medium in the built-in presets. |
| Fallback cuts | Not applied: they cannot be justified without a frame rate to compare. |

## 7. Recommended release settings

These come from the existing measurements in [FPS.md](FPS.md), [RAM.md](RAM.md) and the build options, not from a
new run of this pass (the target does not render yet):

- **All games:** `--no-debug-panel` for release, `--wasm-opt` for a smaller module and quicker start, `--threads
  real` where the host can send COOP/COEP (the build's `_headers` and service worker already do).
- **UE2/UE3:** `--threads real` first (Dishonored needs it). `--quality` does not apply: these engines keep their
  own settings, and UE2's renderer is chosen automatically (D3D8 or D3D9 fixed function).
- **UE4/UE5:** `--quality medium` is the visual-preserving default for slow machines, `--resolution 1280x720` or
  `r.ScreenPercentage 70` before dropping resolution further, `--quality low` only when needed.
- **Size/load:** `--opt -Os` or `-Oz` only if the baseline shows load time or package size is the limit; `-O2`
  otherwise. `--compress` when the host has no brotli/zstd at the HTTP layer.
- **Memory:** leave `--mem-limit-gb` at its default until the peak guest figure in the report is known; lower it
  (which lowers the download cache and the video memory the game pools from) when the tab is the problem.

## 8. Next steps to unblock the measurements

1. Find the call that recurses. Relink with `--names` (function names in the module, no code change) so the
   overflow names its functions; `uewasm-cli disasm builds\Shrek2 10a4e830 64` starts at the first frame of the
   cycle, and the `rt_call_ic` entry in the stack is the virtual dispatch. The callee is a real function reached through a valid vtable, not
   the 0x04000000 value from the earlier trap, so they are separate problems. The next step is a trace of the
   indirect calls in the cycle (`rt_call_ic` with the target, `this` and the vtable slot) to tell a cycle in the
   loaded data from a stuck state machine or a corruption introduced by the lift; the engine log and a watchpoint
   on the object are the other tools.
2. `native.exe` already reproduces it with the identical guest stack, so the bug is in the recompiled code or its
   loaded data, not in the browser layer; run it under a debugger to catch the corruption at its source.
3. Once a frame is presented, run the baseline command three times, record it in this file, and then start the
   [RAM pass](RAM.md) at item 2 (video memory) and the [FPS pass](FPS.md#the-frame-rate-pass-in-order) at item 1
   (`--threads real`).
