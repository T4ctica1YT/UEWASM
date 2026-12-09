# Getting a smooth frame rate

A recompiled game runs the original x86 code as WebAssembly and replays every Direct3D 11 call on WebGPU, so
both the CPU side and the GPU side cost more than they do natively. This page lists what actually makes a
difference, roughly in order of impact. For visual problems, see [RENDERING.md](RENDERING.md);
[PERF-REPORT.md](PERF-REPORT.md) is a worked pass over one build and the switches it added, and
[RAM.md](RAM.md) is the memory plan.

## Best ways to raise FPS in a recompiled Unreal game

The game's x86 code runs as lifted C compiled to WebAssembly, and every Direct3D 11 call is replayed on WebGPU. On
most machines the CPU is the limit, so the biggest wins are fewer draw calls, more cores and cheaper guest code.
In order of expected payoff:

1. **`--threads real`.** The largest single lever for games that work off the render thread (about 40% more frames
   in Crab Champions). Needs WebGPU and a secure origin; the build's service worker arranges isolation.
2. **Cut draw calls and effects with the game's own settings.** `--quality medium` or `low` (UE4/UE5), then
   `r.ScreenPercentage 70` before `--resolution 1280x720`. Scalability groups (`sg.ShadowQuality`,
   `sg.PostProcessQuality`, `sg.EffectsQuality`) and distance scales (`r.ViewDistanceScale`,
   `r.StaticMeshLODDistanceScale`, `r.SkeletalMeshLODBias`) lower CPU draw-list work as well as GPU cost.
3. **Don't let the engine pace itself twice.** The browser already paces to the display. Try `r.VSync 0` and
   `t.MaxFPS 0` through `--game-arg=-ExecCmds=...` and watch frame-time variance, not just the average. On
   single-thread builds, fewer engine threads (`r.RHIThread.Enable 0`, `-onethread`) cut green-thread switching; they
   can hurt `--threads real`, so measure both.
4. **Keep the passes count low.** Check the per-frame `[webgpu]` line: more than about two passes per render target
   means uploads are splitting passes (Crab Champions went from about 200 passes to 56 by drawing dynamic buffers
   from the upload ring). Also watch new bind groups per frame, and `?uploadstats=1` for bytes compared and sent.
5. **Tame shader stutter.** Leave background compiling on. `?skipshaders=1` removes first-visit hitches at the cost of
   some missing one-off effects.
6. **Use the right GPU and a release build.** Set the browser to **High performance** in Windows graphics settings,
   check `chrome://gpu` says WebGPU is hardware accelerated, build with `--no-debug-panel`, close DevTools.
7. **Build flags, as A/B tests.** `--opt -O3`, `--lto`, and Binaryen options (`--converge`, `--inlining-optimizing`, a
   larger `--flexible-inline-max-function-size`, `--low-memory-unused`, `--optimize-added-constants`); watch
   `module_mb` as well as frames.
8. **Avoid `--mem64` when a game fits in 3.5 GB.** Every guest access then needs a 64-bit bounds check.

Judge with `game_fps` (after 600 frames) and not the first minute: V8 runs baseline code first and optimises hot
functions later, so early frames are slower.

## 1. Find out what's slow

Turn on the FPS counter (`--fps` at build time, or **Ctrl+Shift+F** in game). It shows the frame rate, the
frame time and the worst frame in each half second. Then open the debug panel (`\` or **Insert**) and check
**Recent hitches**:

| Log line | What's slow | Go to |
|---|---|---|
| `[hitch] … N new shaders, N new pipelines` | First-time shader compiling | [Shader stutter](#3-shader-stutter) |
| `[hitch] … MB in N downloads (… ms waiting)` | Game files still downloading | [Downloads](#5-downloads-and-loading-stutter-and-startup) |
| `[hitch] GPU took … ms for a frame` | The GPU | [GPU-bound](#4-gpu-bound) |
| Low FPS with no hitch lines | The CPU (game code and draw calls) | [CPU-bound](#2-cpu-bound) |

`?gpuprof=1` in the address logs the slowest GPU passes of slow frames (`[gpuprof]` lines), along with the shader
behind the worst one.

### A repeatable baseline

`uewasm-cli test` runs a build headless for a fixed time and can write the frame-rate and load numbers into one
`report.json`: `fps_avg` (browser frames), `game_fps` (the runtime's own last 600 frames), `shaders`,
`first_present_s`, `hitches`, `draws_max`, `module_mb` and `package_mb`. Save one run as the baseline and compare
each change against it:

```
uewasm-cli test builds\MyGame\web --seconds 60 --report perf\base
uewasm-cli test builds\MyGame\web --seconds 60 --report perf\after --baseline perf\base\report.json
```

The second command prints what moved and which way (frame rate up is better; load time, hitches and draw calls
down are better, and a smaller package loads sooner), so a change can be kept or dropped on its numbers instead
of a hunch. `game_fps` stays null until 600 frames have been presented, because the runtime logs `[fps]` every
600 frames. A run that never presents a frame reports `first_present_s: null` and `screen_variance` 0, which is
how a build that hangs before its first frame shows up.

## The frame-rate pass, in order

The [performance report](PERF-REPORT.md) records the status of each step.

1. **CPU hot paths.** `--threads real`, then `--opt -O3`, `--lto` and `--names`. See [CPU-bound](#2-cpu-bound).
2. **Draw-call overhead.** Find the expensive counter in the per-frame `[webgpu]` line before changing anything.
   See [CPU-bound](#2-cpu-bound).
3. **Shaders.** Keep background compiling; `?skipshaders=1` and `?syncshaders=1` are diagnostics, not defaults.
   See [Shader stutter](#3-shader-stutter).
4. **Web runtime and release settings.** Measure release builds only: `--no-debug-panel`, with DevTools closed.
5. **GPU-friendly settings first.** `r.ScreenPercentage 70` before `--resolution`, then `--quality medium` and
   `low`. See [GPU-bound](#4-gpu-bound).
6. **Fallback cuts.** Only when 1–5 have been measured and are not enough; record each cut's cost.

## 2. CPU-bound

This is the usual case. Every game thread runs on one browser thread by default, and every draw call is
translated on the CPU.

- **`--quality low`** (or `medium`). Fewer effects means fewer draw calls, and draw calls are the most
  expensive thing here. Dead as Disco gains about 10% at `low`.
- **`--threads real`.** Game threads run on several cores instead of taking turns on one. It helps games that
  do a lot of work outside the render thread (physics, animation, streaming). It needs WebGPU and `https://` or
  `localhost`, and the build includes a service worker for the cross-origin isolation it needs.
- **`--opt -O3`.** Slightly faster code, a longer build and a larger download.
- **`--opt -Oz`.** The opposite trade: the smallest module, so it downloads and starts sooner, at some cost in
  frame rate. **`--lto`** (experimental, a much longer build) can inline across the lifted code and the runtime.
  Measure either with the baseline command above before making it a default.
- **Keep DevTools closed while playing.** An open debugger makes WebAssembly noticeably slower.
- **Remove the debug panel from release builds** (`--no-debug-panel`). It also removes the debug hooks.

### Low-end devices (Chromebook class)

To see how a build runs on a slow laptop, open DevTools → **Performance** → **CPU: 4× slowdown** (close
DevTools again afterwards). In Crab Champions' lobby, a desktop at 4× slowdown spends about half the frame in game
code, 30% in the runtime and 10% in WebGPU calls. What helps the most there:

- **`--threads real`**: about 40% more frames than one shared thread.
- **`--resolution 960x540`**: an integrated GPU is usually the second limit after the CPU.
- **`?uploadstats=1`** and **`?bufdebug=1`** log how many buffer bytes are compared and sent each frame. The
  per-frame `[webgpu]` line shows passes, reopened passes and ring copies. More than about two passes per
  render target usually means uploads are splitting passes.

Dynamic vertex and index buffers rewritten after a `DISCARD` map are drawn straight from the upload ring rather
than copied into the buffer, which would end the render pass. In Crab Champions this took the lobby from about
200 passes a frame to 56.

## 3. Shader stutter

Each shader is translated and compiled the first time it's drawn. That's why the first visit to a new area
stutters and the second one doesn't: the browser keeps compiled shaders in its cache.

- **Leave background shader compiling on** (the default). The game keeps running and the new object appears a
  moment later. `--sync-shaders` is exact but freezes instead.
- **`?skipshaders=1`** removes the stutter completely by dropping draws whose shader isn't ready yet. The cost
  is that an effect drawn only once, such as a render-to-texture when a menu opens, may stay missing.
- **Warm the cache.** Walking through the main areas once before playing seriously makes later runs smooth on
  that browser.

## 4. GPU-bound

- **`--resolution`**, for example `1280x720` or `960x540`. The page scales the picture to the window, so a lower
  render size costs little visually and helps the most on slow GPUs.
- **`r.ScreenPercentage 70`** lowers Unreal's internal resolution and keeps the UI sharp. Pass it with
  `--game-arg=-ExecCmds="r.ScreenPercentage 70"`.
- **Turn off the expensive effects** with `--quality low`, or one by one:
  `r.SSR.Quality 0`, `r.AmbientOcclusionLevels 0`, `r.VolumetricFog 0`, `r.MotionBlurQuality 0`. On UE5, also
  `r.Lumen.DiffuseIndirect.Allow 0` and `r.Lumen.Reflections.Allow 0`.
- **Use the dedicated GPU on laptops.** In **Windows Settings → System → Display → Graphics**, set the browser to
  **High performance**. The log warns when it looks like the integrated GPU was picked.
- **Check that the browser uses the GPU.** `chrome://gpu` should say WebGPU is **Hardware accelerated**. A
  `software fallback!` line in the log means everything is drawn on the CPU.

## 5. Downloads and loading (stutter and startup)

- The page downloads game files as they're read and remembers what was read during startup, so the second
  launch prefetches it. Hosting with **HTTP Range** support (most static hosts, including Cloudflare Pages)
  avoids re-downloading whole parts.
- **`--compress`** makes the download smaller. Audio is left alone because it's already compressed.
- **`--video-height 720`** re-encodes large intro videos so they decode faster.
- **`--wasm-opt`** makes the module smaller, so it starts sooner; the measurement is in [RAM.md](RAM.md) (RAM pass
  item 4), and the link's other passes can shrink it further.

## Optimization catalogue

CPU, GPU, rendering, threading and frame-pacing optimizations for Unreal Engine games on desktop and in the browser. Each
appears once, under one ID. Memory, loading, download and startup items, plus the evidence labels, impact bands and the
"who can apply it" key, are in [RAM.md](RAM.md#optimization-catalogue); read that key first. An ID that is not on this
page is on that one.

### Universal optimizations (native and WASM)

#### U11. Instanced static meshes (ISM / HISM)
Many copies of one mesh render in one draw call, with per-instance data on the GPU. Epic's docs say plain ISM is the
choice when everything uses Nanite (Nanite does its own culling and LOD) and that HISM adds a culling tree that helps
non-Nanite meshes, since an ISM has to cull and LOD each instance on the GPU, which is costly on lower-powered
platforms. Costs one material and mesh per component.
- Affects CPU, GPU, draw calls · Impact **High** (foliage, props) · Safe · UE both · Evidence **D** · Applies **Dev**

#### U12. Mesh merging and draw call reduction
Fewer, bigger draws cost less CPU in the engine and in any translation layer. Merge static meshes with the Merge Actors
tool, share materials, keep dynamic instancing of identical draws on, and cut passes that re-draw the scene.
- Affects CPU, FPS · Impact **High** where draw-bound · Safe · UE both · Evidence **B** (in UEWASM, draw calls are the most expensive thing: `--quality low` fewer draws, Dead as Disco about 10%) · Applies **Dev** to merge, **Port** via quality cvars
- Cvars `sg.EffectsQuality`, `sg.PostProcessQuality`. `r.MeshDrawCommands.DynamicInstancing` is a toggle that Epic's
  mesh drawing docs mention for diagnosing instancing problems; `r.MeshDrawCommands.LogDynamicInstancingStats 1` logs
  how well a level instances.

#### U13. Hierarchical LODs and LOD bias
Distant clusters replace many objects with one proxy mesh, cutting draws and vertices; LOD distance and skeletal LOD bias
cut work on individual meshes. Costs pop at the switch distance and HLOD build time.
- Affects CPU, GPU · Impact **Medium to High** · Safe · UE both · Evidence **D** · Applies **Dev**, bias by **Port**
- Cvars `r.StaticMeshLODDistanceScale`, `r.SkeletalMeshLODBias`, `r.ViewDistanceScale`.

#### U14. Occlusion culling
Skips draws of objects hidden behind others, using GPU occlusion queries or the HZB (a depth pyramid). It helps dense
indoor and city scenes and does nothing in open fields. Queries cost a frame of latency and a readback; in a browser
readbacks are expensive (see W13).
- Affects CPU, GPU · Impact **Medium** (scene dependent) · Safe · UE both · Evidence **D** · Applies **Port** for cvars
- Cvars `r.AllowOcclusionQueries`, `r.HZBOcclusion`. (`r.AllowSubPrimitiveQueries` is only used by hierarchical
  instanced static meshes, per Epic's console variable reference.)

#### U15. Shadow optimization
Shadows are usually the largest single GPU and draw cost. Cut cascade count and resolution, shorten shadow distance, skip
small casters, cache static shadows, and bake what does not move. Costs shadow quality and pop at distance.
- Affects GPU, CPU, VRAM · Impact **High** · Safe · UE both · Evidence **D** · Applies **Port**
- Cvars `r.Shadow.CSM.MaxCascades`, `r.Shadow.MaxResolution`, `r.Shadow.MaxCSMResolution`, `r.Shadow.DistanceScale`,
  `r.Shadow.RadiusThreshold` (culls shadow casters whose screen-space radius is below the value), `sg.ShadowQuality`. UE5 Virtual Shadow Maps: `r.Shadow.Virtual.Enable` and its page budgets (not in UE4.27; the UE4 and UE5 cvar check is in [RAM.md](RAM.md#sources)).

#### U16. Pass reduction
Each full-screen pass (SSR, SSAO, motion blur, depth of field, bloom, translucency lighting) costs bandwidth and, in
translation layers, a render pass boundary. Remove the ones that add little: motion blur and DOF are the cheapest to
lose. Costs visual polish.
- Affects GPU, bandwidth, CPU (pass count) · Impact **Medium to High** · Safe · UE both · Evidence **B** (pass count: 200 to 56 passes per frame in one UE4 lobby from avoiding pass splits; see W12) · Applies **Port**
- Cvars `r.SSR.Quality 0`, `r.AmbientOcclusionLevels 0`, `r.MotionBlurQuality 0`, `r.DepthOfFieldQuality`,
  `r.BloomQuality`, `r.VolumetricFog 0`, `r.LightShaftQuality`, `r.Lumen.DiffuseIndirect.Allow 0`,
  `r.Lumen.Reflections.Allow 0` (UE5).

#### U17. Resolution scale
Rendering at a lower internal resolution shrinks every full-screen buffer and the pixel cost of all passes, and the UI
stays sharp if only the 3D view scales. Costs softness; temporal upsampling hides much of it.
- Affects GPU, VRAM, bandwidth · Impact **High** when GPU-bound · Safe · UE both · Evidence **D** (recommended order in [FPS.md](FPS.md)) · Applies **Port**
- Cvars `r.ScreenPercentage`, `r.TemporalAA.Upsampling`; UEWASM `--resolution` / `?res=`.

#### U18. Material optimization
Shader cost is the sum of instructions per pixel. Use Material Instances, quality switches, static switches over dynamic
branches, fewer texture samples, and check the Shader Complexity view mode. Each permutation also costs compile time and
memory (see U20). Costs authoring work.
- Affects GPU, shader memory, loading · Impact **Medium to High** · Safe · UE both · Evidence **D** · Applies **Dev**
- Cvar `r.MaterialQualityLevel`.

#### U20. PSO caching and precaching
A pipeline state (shader plus render state) compiled on first use causes a hitch. UE5 precaches PSOs at load for
primitives it expects, delays proxy creation until ready, and can bundle a pre-recorded cache; a compile counts as a
hitch above `r.PSO.RuntimeCreationHitchThreshold` (default 20 ms). Costs load-time CPU, and bundled caches are specific
to the graphics API. Direct3D 11 has no PSO object, so a recompiled D3D11 game gets its hitches from the runtime's own
WebGPU pipeline creation (W11), not from Unreal.
- Affects frame pacing, loading · Impact **High** (first-visit stutter) · Safe · UE 5.1+ for precaching (none of the `r.PSOPrecache*` cvars is in UE4.27's list; UE4 has bundled caches only), bundled caches both · Evidence **D** · Applies **Dev**; **Port** only via runtime pre-warming
- Cvars, all on Epic's PSO precaching page: `r.PSOPrecaching` (global switch, default on), `r.PSOPrecache.GlobalShaders`
  (global PSOs at startup, default on), `r.PSOPrecache.ProxyCreationDelayStrategy` (0 skips the draw, 1 uses the default
  material; only applies when `r.PSOPrecache.ProxyCreationWhenPSOReady` is 1), `r.PSOPrecache.Validation` (2 logs misses
  in detail), `r.PSO.RuntimeCreationHitchThreshold` (default 20 ms). The page also lists `r.PSOPrecache.Components`
  and the `r.pso.PrecompileThreadPool*` settings.

#### U21. Niagara and particle optimization
Effect Types set cull distance, instance count budgets and scalability per quality level, so effects degrade with load
instead of cost a fixed amount. Prefer GPU simulation for large counts, CPU for small ones, and limit emitters and ribbon
counts. Costs effect density.
- Affects CPU, GPU · Impact **Medium** · Safe · UE both (Niagara; Cascade in 4 has similar budgets) · Evidence **D** · Applies **Dev**, quality by **Port**
- Cvars `fx.Niagara.QualityLevel` (default 3, confirmed in Epic's console variable reference), `sg.EffectsQuality`.

#### U22. Tick optimization
Most game-thread time is `Tick`. Disable ticking on actors that do not need it, lower tick rate by distance (tick
interval), use timers and events instead of polling, and group dependencies to allow parallel work. The Significance
Manager scales update rate by importance. Costs less frequent updates (visible if too coarse).
- Affects CPU · Impact **High** (typically the largest game-thread cost) · Safe · UE both · Evidence **D** · Applies **Dev**

#### U23. Animation budgeting
Skeletal mesh animation is the other big CPU cost. The Animation Budget Allocator throttles update rates to fit a
game-thread time budget, with significance by distance by default; update rate optimization (URO), leader-pose components
and lower LOD skeletons cut the rest. Costs less smooth distant characters, with optional interpolation to hide it.
- Affects CPU · Impact **High** (crowds) · Safe · UE both (plugin in 4.2x and 5) · Evidence **D** · Applies **Dev**, budget by **Port** if the plugin is active
- Cvars `a.Budget.Enabled`, `a.Budget.BudgetMs` (overall millisecond budget, also set per quality level in
  `DefaultScalability.ini`; plugin cvars, so a stripped game may lack them), `a.URO.Enable`, `a.URO.ForceAnimRate`, `a.ParallelAnimUpdate` (default 1: blend tree,
  native update, asset players and montages run on worker threads; all in Epic's console variable reference). Epic's
  animation guide recommends the Budget Allocator over URO, and targeting 15 Hz or lower for most characters with
  interpolation off.

#### U24. CPU scheduling
Run work off the game thread: parallel animation and physics, the RHI thread, async loading, the task graph. The more
threads, the less one thread stalls the frame, until contention or thread count exceeds cores. Costs one extra frame of
latency for the render thread lag (`r.OneFrameThreadLag`) and harder debugging. On a single browser thread these all
become green threads and extra threads only cost switching; see W6.
- Affects CPU, FPS · Impact **High** with spare cores · Safe · UE both · Evidence **B** (40% more frames with real threads in one UEWASM game) · Applies **Port**
- Cvars `r.RHIThread.Enable`, `r.OneFrameThreadLag`, `r.GTSyncType`, command line `-onethread` (listed in the 5.9 command-line reference as "use single-threading").

#### U25. Frame pacing and sync
Even frame times feel better than a higher average. Avoid double vsync (the engine and the display both wait), cap frames
deliberately, and keep the game thread from running far ahead of the GPU. Costs a little input latency for steadier
frames.
- Affects frame pacing, FPS · Impact **Medium** (feel) · Safe · UE both · Evidence **T** · Applies **Port**
- Cvars `r.VSync`, `t.MaxFPS`, `rhi.SyncInterval` (vsync frequency in multiples of the 60 Hz interval; 2 means 30 Hz and
  adds input latency), `r.GTSyncType`, `rhi.SyncSlackMS` (all in Epic's low-latency frame syncing page). In a browser the
  animation frame already paces to the display (W9).

#### U27. Replication budget
Fewer, smaller network updates cost less CPU and bandwidth: lower `NetUpdateFrequency`, use dormancy, relevancy and
Replication Graph (Iris in 5.x), and avoid replicating cosmetic state. In a browser the traffic also crosses a relay, so
chattiness costs more ([ONLINE.md](ONLINE.md)). Costs correctness work.
- Affects CPU, network · Impact **Medium** (multiplayer) · Safe · UE both · Evidence **T** · Applies **Dev**

### Native-only optimizations

These need a source build or a custom target, or only exist on desktop. None applies to a finished recompiled game.
The rest are in [RAM.md](RAM.md#native-only-optimizations).

#### N1. Shipping configuration
A Shipping build strips logging, checks, stats and developer tools, and enables full optimization. It is the baseline for
any measurement. Costs debuggability. Impact **High** against a Development build · Safe · Evidence **D**.
- Target settings `bUseLoggingInShipping`, `bUseChecksInShipping`, `bAllowLTCG`.

#### N2. Link-time optimization and profile-guided optimization
LTO lets the linker inline across modules; PGO uses a recorded run to lay out hot code and choose inlining. Both cut CPU
time and code size at the price of much longer builds, and PGO needs a representative recorded session (a stale profile
helps little). Impact **Medium** (a few to roughly 10–15% CPU, reported, not measured here) · Safe with testing ·
Evidence **T**.
- Target settings `bAllowLTCG`, `bPGOProfile` (instrumented build) and `bPGOOptimize` (build that applies the profile),
  all listed in Epic's [Build Tool target reference](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-build-tool-target-reference).
  Platform support varies.

#### N3. Compiler flags and instruction set
Targeting a newer minimum CPU lets the compiler emit AVX wherever the code uses SSE or AVX intrinsics. Costs excluding
older CPUs: Epic's docs warn the executable crashes on machines without AVX. Impact **Low to Medium** · Safe only if the
audience is known · Evidence **T** for the speedup.
- Target setting `MinCpuArchX64` (x64 only, ignored on arm64; documented as AVX, not AVX2). Fast-math style flags change
  float results: avoid for deterministic gameplay.

#### N6. Thread affinity and priorities
Pinning latency-critical threads to fast cores, and giving background workers lower priority, avoids the game thread
being scheduled behind loading work, notably on hybrid (P/E core) CPUs. `-USEALLAVAILABLECORES` is documented in the UE
4.27 and 5.9 command-line references ("use all available cores"), but community benchmarks disagree on whether it
changes anything, so measure it. Impact **Low to Medium** · Safe · Evidence **T**.

#### N7. CPU cache friendliness
Data laid out contiguously (arrays of structs of simple data, Mass Entity in UE5) wastes fewer cache misses than pointer
chasing through UObjects. Pays off in hot loops over thousands of items, nowhere else. Impact **Medium** in the right
loops · Safe · Evidence **T**.

### WASM-specific optimizations

The rest are in [RAM.md](RAM.md#wasm-specific-optimizations).

#### W4. Binaryen optimization levels
`wasm-opt` rewrites the module after the compiler: inlining, dead code removal, constant folding, local simplification.
Higher levels cost link time and can enlarge the module; `-Os`/`-Oz` favour size (and avoid inlining). UEWASM measured `--wasm-opt`
at 5% smaller on one build. Extra passes worth an A/B test: `--converge`, `--inlining-optimizing`, larger
`--flexible-inline-max-function-size`, `--low-memory-unused`, `--optimize-added-constants`. One external report saw a
large speedup from inlining on one program, so treat results as per-build. Evidence **B** (5%) and **T**.

#### W6. Pthreads and SharedArrayBuffer
Real threads need `SharedArrayBuffer`, which browsers expose only on cross-origin isolated pages: send
`Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp` over HTTPS or localhost and
check `self.crossOriginIsolated`. Everything the page loads cross-origin then needs CORS or CORP headers, which breaks
casual third-party embeds. Emscripten pre-spawns workers with `-sPTHREAD_POOL_SIZE`. Each proxied synchronous call to the main
thread stalls the worker, so keep browser API calls (WebGPU) on one thread and few. UEWASM `--threads real` gave about
40% more frames, and its service worker supplies the headers on static hosts.
- Browser support Chrome and Edge, Firefox (with isolation) and recent Safari; check each. Tradeoffs hosting constraints, more RAM per worker. Evidence **B**.

#### W9. Frame pacing in the browser
`requestAnimationFrame` paces to the display. If the engine also waits for vsync or caps frames, the two interact. Use
`r.VSync 0` and `t.MaxFPS 0`, and let the page pace. A background tab throttles to about 1 fps, so never judge numbers from one.
Evidence **T** (pacing) and **B** (throttling observed).

#### W11. Pipeline and shader compile without stalls
Creating a WebGPU render pipeline can take milliseconds. `createRenderPipelineAsync` compiles without blocking the thread,
and pipelines are validated once at creation, so reuse them. Cache translated shaders by bytecode hash and pre-warm the
pipelines a map will use during loading. UEWASM compiles in the background by default and dedupes identical bytecode;
`?skipshaders=1` trades missing effects for no hitch. Evidence **D** (WebGPU practice) and **B** (UEWASM behaviour).

#### W12. WebGPU draw submission: passes, bind groups, render bundles
Each render pass boundary has a cost and some GPUs flush on it. Uploads that land mid-pass force a new pass; drawing
dynamic buffers straight from an upload ring avoids that (one UE4 lobby: about 200 passes per frame to 56). Create bind
groups once and reuse them (explicit pipeline layouts let groups be shared) and use dynamic offsets for constants. Render
bundles record a draw list once and replay it with less CPU, but only help CPU-bound, stable scenes and do not help
GPU-bound ones ([Toji's WebGPU best practices](https://toji.dev/webgpu-best-practices/render-bundles.html)). Evidence **B** (passes),
**D** (bundles, bind groups).

#### W13. GPU uploads and readbacks
Uploads cross a process boundary. Batch them into one ring, avoid redundant writes by comparing against a CPU shadow
(costs RAM), and keep sizes aligned (WebGPU `writeBuffer` needs a multiple of 4 bytes). Readbacks (`mapAsync`) stall: avoid
reading the GPU back, answer visibility queries with the last result, and never wait on a map in the frame path.
Evidence **D**.

#### W14. JavaScript to WebAssembly boundary and browser GC
Each crossing between JS and WASM costs, and JS-side garbage costs GC pauses. Batch calls (one call with a command buffer,
not one per draw), pass pointers into linear memory and not strings or arrays, reuse typed-array views (a new view per call
allocates), avoid BigInt conversions on hot calls, and keep glue code allocation-free in the frame loop. Under
pthreads, synchronous proxying between threads is the dominant cost. Evidence **D** (Emscripten docs) and **T** (magnitudes).

#### W15. WebGL versus WebGPU, and texture format support
WebGPU gives explicit pipelines and bind groups with validation done once, so CPU cost per draw is lower than WebGL's
implicit state. A WebGL port still should: cache GL state to skip redundant calls, use VAOs and instancing, batch with
multi-draw where available, avoid `readPixels`, and stream uploads. In either API, check compressed texture support at
startup: without BC (or ASTC on mobile) the engine must decode textures, multiplying memory 4–8 times (UEWASM requests
`texture-compression-bc`). Evidence **D**.

### FPS optimization ranking

Highest expected improvement first. Bottleneck type in brackets.

| # | Item | Bottleneck | Expected improvement | Numbers |
|---|---|---|---|---|
| 1 | W6 / U24 real threads | CPU, threading | About 40% in one game; more for work-heavy games | Observed |
| 2 | U22 / U23 tick and animation budgets | CPU | Often the largest game-thread win; crowds especially | Documented |
| 3 | U12 / U11 draw call reduction | CPU, rendering | Large where draw-bound; about 10% from low quality in one game | Observed (10%) |
| 4 | U17 resolution scale | GPU | Near-linear in pixel cost when GPU-bound | Documented |
| 5 | U15 shadows | GPU, CPU | Often the single biggest GPU line item | Documented |
| 6 | U16 / W12 pass reduction and ring draws | Rendering, browser | 200 to 56 passes per frame in one lobby | Observed |
| 7 | U20 / W11 pipeline pre-warming | Stutter | Removes first-visit hitches, not average fps | Documented |
| 8 | E3 address folding, E4 narrower `volatile`, W4 Binaryen | CPU (recompiled code) | Unknown; could be broad | Theoretical |
| 9 | U25 / W9 pacing cvars | Frame pacing | Steadier frames, not higher average | Theoretical |
| 10 | W12 render bundles | CPU, browser | Only in CPU-bound stable scenes | Documented |
| 11 | W7 compile cache | Startup, tier-up | Faster second launch | Documented |
| 12 | N2 PGO and LTO | CPU (native) | A few to roughly 10–15%, reported | Theoretical |

### Experimental optimizations (CPU and rendering)

These need engine changes or new runtime code, and are not widely benchmarked. All are **experimental**. Items marked
UEWASM apply to the static recompile. More are in [RAM.md](RAM.md#experimental-optimizations-memory-and-loading).

- **E3. Address folding in the lifter (UEWASM).** Lifted loads add a wrap-at-4GB sum before every access, which can stop
  the compiler folding constants into load offsets. A pattern that keeps constants in the offset field, where wrap
  cannot occur, could help every guest access. Needs the native comparison tests.
- **E4. Narrower `volatile` under real threads (UEWASM).** Every guest access is volatile, blocking load/store
  elimination in all lifted code. Keeping it only in functions with `lock`/`xchg`, spin loops and publishing stores
  could recover a lot; the risk is memory-ordering bugs.
- **E5. Frame-slot promotion and per-callee register reload (UEWASM).** Promote stack slots that are never
  address-taken to locals, and reload only the registers a 32-bit callee changes ([LIFTER.md](LIFTER.md)).
- **E8. OffscreenCanvas in the render worker (UEWASM, real threads).** Moves presentation off the main thread; large
  change, gain depends on main-thread load.
- **E9. Render bundles for stable draw lists (UEWASM).** Record UI and static scenery once. Only CPU-bound scenes gain.
- **E10. Relaxed SIMD.** Fused multiply-add and fast min/max in single instructions, with float results that differ by CPU;
  unsafe for lockstep netcode and replays.
- **E11. Funcref table for indirect calls (UEWASM).** Replace the lookup in `rt_call` with a table indexed by a hash of
  the guest address, if inline-cache hit rate is already near 100% and the check itself is the cost.
- **E13. Engine changes for web (source build).** Custom renderer paths and a smaller shader permutation set for the
  browser, as Epic's own web target does with the mobile renderer. Only possible with the source and a re-cook.

### Checklist: CPU, GPU and rendering

##### CPU
- [ ] Packaged build profiled, not the editor (method)
- [ ] Unneeded actor and component ticking disabled; tick intervals by distance (U22)
- [ ] Animation budget or URO enabled for crowds (U23)
- [ ] Render, RHI and loading threads configured for the target (U24)
- [ ] Spawn-heavy objects pooled (U9)
- [ ] GC interval and object count reviewed (U7, U8)

##### GPU
- [ ] Shadow cascades, resolution and distance trimmed (U15)
- [ ] Expensive passes removed or scaled (U16)
- [ ] Resolution scale set before cutting canvas size (U17)
- [ ] Shader complexity checked on materials (U18)
- [ ] Occlusion culling on only where it pays (U14)

##### Rendering
- [ ] Meshes merged or instanced where draw-bound (U11, U12)
- [ ] LOD distances and HLODs set (U13)
- [ ] Niagara effect types have budgets (U21)
- [ ] Textures compressed and capped (U3)

##### Animation
- [ ] Leader-pose and lower LOD skeletons for distant characters (U23)
- [ ] Update rate scales with significance (U22, U23)

##### Networking
- [ ] Update frequency, dormancy and relevancy tuned (U27)
- [ ] Relay traffic reviewed for browser play (U27)

##### Native-only
- [ ] LTO and PGO builds compared against baseline (N2)
- [ ] Minimum CPU architecture chosen with the audience in mind (N3)
- [ ] Thread affinity and priorities checked on hybrid CPUs (N6)

##### WASM-only
- [ ] Binaryen options A/B tested (W4)
- [ ] Cross-origin isolation headers set when using threads; `crossOriginIsolated` checked (W6)
- [ ] Pipeline pre-warming and background compile on (W11)
- [ ] Pass count and bind group reuse checked in the per-frame log (W12)
- [ ] Readbacks avoided in the frame path (W13)
- [ ] BC (or ASTC) support logged at startup (W15)
- [ ] Release build, DevTools closed, window in front for every measurement (W9)

### Benchmark expectations: CPU, GPU and rendering

Same bands and caveats as in [RAM.md](RAM.md#benchmark-expectations-memory-loading-and-startup). Everything not marked
**B** is an expectation, not a measurement.

| ID | RAM | FPS | CPU | GPU | Startup | Loading | Difficulty | Risk | Evidence |
|---|---|---|---|---|---|---|---|---|---|
| U11 ISM/HISM | — | High | High | Medium | — | — | Medium | Low | D |
| U12 draw call reduction | — | High | High | Low | — | — | Medium | Low | B (about 10%, one game) |
| U15 shadows | Medium | High | Medium | High | — | — | Low | Low | D |
| U16 pass reduction | Low | Medium to High | Medium | Medium | — | — | Low | Low | B (200 to 56 passes) |
| U17 resolution scale | Medium | High if GPU-bound | — | High | — | — | Low | Low | D |
| U20 PSO precaching | Low | Medium (hitches) | Low | — | — | Low | Medium | Low | D |
| U22 tick | — | High | High | — | — | — | Medium | Low | D |
| U23 animation budget | — | High (crowds) | High | — | — | — | Medium | Low | D |
| U24 / W6 real threads | Low | High | High | — | — | Low | Low (flag) | Medium (hosting) | B (about 40%) |
| W4 Binaryen | Low | Low to Medium | Low | — | Low | — | Low | Low | B (5% size) |
| W11 pipeline pre-warm | — | Medium (hitches) | Low | — | — | — | Medium | Low | D |
| W12 passes and bundles | — | Medium | Medium | — | — | — | Medium | Low | B (passes), D (bundles) |
| E3, E4, E5 lifter | — | Unknown, possibly High | Possibly High | — | — | — | High | High | T |
| N2 PGO and LTO | — | Low to Medium | Medium | — | — | — | High | Medium | T |

### Sources

- Epic Games: [PSO precaching](https://dev.epicgames.com/documentation/en-us/unreal-engine/pso-precaching-for-unreal-engine),
  [animation budget allocator](https://dev.epicgames.com/documentation/en-us/unreal-engine/animation-budget-allocator-in-unreal-engine),
  [instanced static mesh component](https://dev.epicgames.com/documentation/unreal-engine/instanced-static-mesh-component-in-unreal-engine).
- WebGPU: [Toji's WebGPU best practices](https://toji.dev/webgpu-best-practices/), the
  [W3C WebGPU specification](https://www.w3.org/TR/webgpu/).
- Binaryen, V8 and WebAssembly sources are in [RAM.md](RAM.md#sources).

## Unreal Engine 3 games

- `--quality` doesn't apply: UE3 keeps its own settings, so lower graphics in the game's options menu.
- The `r.*`, `sg.*` and `gc.*` cvars in this page do not appear in Epic's UE3 or UE2 docs, which describe ini files and
  console commands (UE2 has `FIXEDFPS` and `GARBAGE` but no texture, shadow or LOD settings). The documented UE3 counterparts (shadow resolution, screen percentage, vsync, LOD bias, texture pool) are
  listed in the [UE3 note in RAM.md](RAM.md#sources).
- 32-bit UE3 games: start with `--threads real`, which Dishonored needs to get past its start-up.

## A good starting point

For a mid-range PC and a UE4 game:

```
uewasm-cli recomp "C:\Games\MyGame" --threads real --quality medium --resolution 1280x720 --fps
```

If it's still slow, drop to `--quality low` and `--resolution 960x540`. If it stutters only in new areas, that's
first-time shader compiling and it goes away on the next visit.
