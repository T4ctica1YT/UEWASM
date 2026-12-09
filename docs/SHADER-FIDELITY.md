# Making translated shaders match the original game

UEWASM does not run the game's shaders. It translates them: DXBC (Direct3D 10/11, Shader Model 4/5) to WGSL in
`runtime/dxbc_wgsl.c`, and Direct3D 9 bytecode (Shader Model 2/3) to WGSL in `runtime/d3d9_wgsl.c`. Translation keeps the
meaning of each instruction but not the exact bits, because WGSL and the GPU underneath it make different promises than
Direct3D did. This page is about closing that gap: what "equal" can mean, where the two diverge, how to prove a shader
matches, and what to build next. [RENDERING.md](RENDERING.md) covers diagnosing a bad frame and the day-to-day translator
workflow (`extract-dxbc`, `wgsl_dump`, `wgsl-check`); this page does not repeat it.

Evidence labels used below: **code** (read in this repository), **spec** (read in the W3C WGSL specification),
**D3D11** (read in the [Direct3D 11.3 functional specification](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm)),
**D3D9** (read in Microsoft's Direct3D 9 shader reference on Learn), **note** (stated in another page of these docs).
Every claim in the divergence table below was checked against one of these sources.

## What "equal" can mean

Bit-identical output is not achievable and not the goal. Even two native GPUs from different vendors disagree in the last
bits of `rcp`, `rsq`, `sin`, `exp` and `log`, and the game was tuned on whatever the artists' cards did. A useful target
has three levels:

1. **Structurally equal.** Same instructions, same control flow, same texture and sampler bindings, same inputs and
   outputs. Every difference below is a deliberate, documented substitution.
2. **Numerically close.** Per-operation results within the error WGSL allows, and final pixels within a small tolerance
   of a native render of the same frame (see [Tolerances](#tolerances)).
3. **Exact where the game depends on it.** Integer maths, bit operations, comparisons, `floor`/`round`/`trunc`, selects,
   packing and depth tests must match exactly. Visible bugs come from here far more often than from rounding.

## What the translator already does

All of this is in the code today.

| Area | Behavior | Where |
|---|---|---|
| `min`, `max` | Return the non-NaN operand, as D3D11 does (`bin_minmax`) | opcodes 51, 52 |
| `udiv` | Zero divisor gives `0xFFFFFFFF` for quotient and remainder (`bin_udiv`) | opcode 78 |
| `rcp`, `rsq`, `sqrt` | D3D11's special values: signed infinity or zero for zeros and denormals, NaN for negatives (`un_rcp`, `un_rsqrt`) | opcodes 129, 68, 75 |
| `ftoi`, `ftou` | NaN gives 0 and large values give `0x7FFFFFFF` or `0xFFFFFFFF` (`un_f2i`) | opcodes 27, 28 |
| `_sat` | `sat(NaN)` is 0 (`uew_sat1`..`4`) | `assign` |
| Denormals | With `?ftz=1`, flushed to a signed zero on float maths (`uew_ftz1`..`4`) | `src`, `assign` |
| `div` | D3D11's table: denormals flushed, zero divisor gives signed infinity, 0 / 0 is NaN (`bin_div`) | opcode 14 |
| `mad` | Becomes WGSL `fma(a, b, c)` | `dxbc_wgsl.c`, opcode 50 |
| `round_ne` | Becomes WGSL `round`, which rounds half to even (**spec**) | opcode 64 |
| `rcp`, `rsq`, `sqrt`, `exp`, `log`, `sincos` | `1.0 / x`, `inverseSqrt`, `sqrt`, `exp2`, `log2`, `sin` and `cos` | opcodes 129, 68, 75, 25, 47, 77 |
| `_sat` | `saturate(...)` on float results | `assign` |
| Derivatives | `dpdx`, `dpdxCoarse`, `dpdxFine` (and `y`) in pixel shaders; outside a pixel shader they return 0 | opcodes 11, 12, 122–125 |
| Derivative uniformity | The WGSL diagnostic is turned off so derivatives and `textureSample` can sit in divergent control flow | `diagnostic(off, derivative_uniformity)` |
| `SV_Position.w` | D3D gives pixel shaders the clip-space w; WGSL gives 1/w, so the translator re-inverts it | line 1660 |
| Vertex position | `@invariant` on the position output, so the same inputs give the same position across entry points (**spec**) | both translators |
| Bitcasts of NaN and Inf | Guarded, because WGSL rejects constant-folded NaN/Inf bit patterns | line 944 |
| Samples | `Sample`, `SampleBias`, `SampleLevel`, `SampleGrad`, `SampleCmp`, `Gather`, `Load` map to the matching WGSL calls; depth textures sample at level 0 and pair with a non-filtering sampler outside comparisons | lines 330–440 |
| Integer helpers | `firstbit`, `ubfe`, `bfi`, `umulhi`, `imulhi`, carry and borrow are emitted as small WGSL functions | line 1067 onward |
| D3D9 | Half-pixel offset in the vertex shader, alpha test in the pixel shader, `rcp` and `rsq` with D3D9's zero and 1.0 rules (`rsq` of `abs(x)`), `lit`, `nrm` | `d3d9.c`, `d3d9_wgsl.c` |
| Pipeline state | Depth bias converted from D3D units, mip LOD bias and anisotropy passed to the sampler | `gpu_wgpu.c`, `d3d9.c` |

## Where WGSL and Direct3D differ

Each row names the divergence, what the specification says, what UEWASM does now, and the work that would close it.
"Open" means no code in this repository handles it yet, as far as I read; each needs a test before a fix.

| # | Divergence | What WGSL says (spec) | Today | Action |
|---|---|---|---|---|
| 1 | **Rounding mode and accuracy** | WGSL does not specify a rounding mode. `x / y` is within 2.5 ULP, `inverseSqrt` within 2 ULP, `log` has a looser bound outside [0.5, 2] | Direct translation | Accept for colour maths. For positions and depth, rely on `@invariant` and compare against native with a tolerance |
| 2 | **`mad` as `fma`** | `fma` is a "fused multiply add" in name; the spec notes the two-rounding versus one-rounding difference to IEEE fusedMultiplyAdd | `mad` always becomes `fma` | D3D11 lets the compiler or driver split a `mad` into multiply and add, or merge them, unless the instruction is marked `precise`; a `precise` mad must execute as a mad and a `precise` multiply-then-add must not be merged (**D3D11**). So neither choice is "the" original. Keep `fma` for `precise` shaders; for the rest, measure whether `fma` is slower than `a * b + c` on some GPUs |
| 3 | **Denormals** | Any inputs or outputs of the listed operations may be flushed to zero | **Fixed, opt-in:** `?ftz=1` (page switch, `DxWgslOpts.flush_denorm`, default off). Every float math instruction (add, mul, mad, div, dot, min, max, compares, frc, rounding, rcp, rsq, sqrt, exp, log, sincos, derivatives, ftoi, ftou) flushes its denormal operands and result to a signed zero through `uew_ftz1`..`uew_ftz4`; `mov`, `movc` and loads are left alone, as D3D11 requires (**D3D11**). Tested on a real GPU: a multiply by 1.0 kept `1.4e-45` without `?ftz` and gave `0` (and `-0` for the negative) with it. So the earlier assumption that GPUs flush by themselves is wrong for this one | **A real difference, in WGSL's looser direction.** D3D11 *requires* denormals to be flushed to sign-preserved zero on input and output of any float maths (**D3D11**); WGSL only *allows* it. Off by default because it adds one select per operand and per result to every float instruction, and almost no shader depends on it. Direct3D 9 shaders are not affected by the switch (the D3D9 pages do not require flushing). `uewtest` was not run with it on |
| 4 | **NaN and Inf** | `min(e1, e2)` returns e2 if e2 < e1, else e1, so `min(NaN, x)` is NaN. D3D11 says `min(x, NaN) == min(NaN, x) == x` and the same for `max` (**D3D11**). The two differ whenever the *first* operand is NaN. Separately, WGSL's Finite Math Assumption makes a runtime overflow, infinity or NaN result an *indeterminate value* (**spec**, section 15.7) | **Fixed.** Opcodes 51 and 52 used plain WGSL `min(a, b)` and `max(a, b)`; they now go through `bin_minmax`, which returns `b` when `a` is NaN. The NaN test is done on the bits (`(bitcast<u32>(a) & 0x7FFFFFFF) > 0x7F800000`), not `a != a`, because the finite-math assumption lets a compiler fold `a != a` to false | On the one GPU tried (NVIDIA through Chrome) the old code already returned the right answer, so this is a portability guard, not a visible fix there. **`_sat` is fixed too:** D3D11 defines `sat(NaN)` as 0 (**D3D11**), so `saturate` now goes through `uew_sat1`..`uew_sat4`. `clamp` compiles to `min` and `max`, which already follow D3D11 |
| 5 | **Division and `rcp` by zero** | The accuracy bound for `x / y` only covers |y| in a stated range, and `inverseSqrt` and `sqrt` list a scalar domain of [0, +inf], so zero divisors and negative inputs fall outside what the spec promises (**spec**). D3D11 defines them: `rcp(+0) = +inf`, `rcp(-0) = -inf`, `rcp(denormal) = inf` (flushed), `rsq(+0) = +inf`, `rsq(-0) = -inf`, `rsq(negative) = NaN`, relative error 2^-21 (**D3D11**). D3D9 `rsq` takes the absolute value first; `rcp(0)` is infinity in the pixel shader page, but the vertex shader page's pseudo-code returns `FLT_MAX` for 0 while its text says infinity, and `rcp(1.0)` must be exactly 1.0 (**D3D9**) | **DXBC `rcp`, `rsq` and `sqrt` fixed** (opcodes 129, 68, 75; `un_rcp` and `un_rsqrt`). `rcp`: a magnitude below the smallest normal float returns infinity with the input's sign, otherwise `1.0 / x`. `rsq`: negative inputs give NaN, zeros and denormals give signed infinity. `sqrt`: negative inputs give NaN, zeros and denormals give signed zero. NaN and infinity pass through. **D3D9 `rcp` and `rsq` fixed too** (`uew_rcp`, `uew_rsq` in `d3d9_wgsl.c`): a zero source gives infinity (signed for `rcp`, always `+inf` for `rsq`, which takes the absolute value first) and a source of exactly 1.0 gives exactly 1.0, as the D3D9 pages require. **The float `div` is fixed as well** (opcode 14, `bin_div`): denormal operands flush to a signed zero, a zero or denormal divisor gives infinity with the combined sign (NaN when the dividend is zero, denormal or NaN), and a divisor that is a normal constant keeps the plain `a / b` (**D3D11** table). Checked on all 121 pairs of -inf, -3, -1, -denormal, -0, +0, +denormal, +1, +3, +inf and NaN against a reference model of that table: 0 mismatches. **Not covered:** D3D11 lets an implementation compute `a * (1 / b)`, so `inf / b` for |b| above 8.5e37 may legitimately be NaN or infinity (**D3D11**); the translator does not special-case it | For D3D9 I chose infinity over `FLT_MAX` for a zero source: the pixel shader pages and the *text* of the vertex shader pages both say infinity, and only the vertex pseudo-code says `FLT_MAX`. If a game turns out to depend on `FLT_MAX` (software vertex processing), change the one `0x7F800000u` constant in the two helper functions. On the one GPU tried (NVIDIA through Chrome) the old code already gave the same results for every test input, so these are portability guards, not visible fixes there |
| 6 | **Integer division by zero and overflow** | Division by zero returns the dividend `e1`, for signed and unsigned integers; most-negative / -1 returns `e1` (**spec**). D3D11 `udiv` returns `0xFFFFFFFF` for *both* quotient and remainder on a zero divisor (**D3D11**). Shifts match: WGSL takes the count modulo the bit width and D3D11 `ishl` uses the low 5 bits (**spec**, **D3D11**) | **Fixed.** `udiv` (opcode 78) emitted plain `a / b` and `a % b`; `bin_udiv` now emits `select(a / b, 0xFFFFFFFFu, b == 0u)` for the quotient and the same shape for the remainder (**code**). Reproduced and fixed on a real GPU: `7 / 0` gave `7` before and `0xFFFFFFFF` after, for quotient and remainder. Signed division is compiled by the HLSL compiler into `udiv` plus sign handling, so it follows |
| 7 | **Float to int conversion** | For non-NaN values, float to integer conversion clamps to the target range and then rounds toward zero (**spec**); the spec's note covers non-NaN cases only. D3D11 `ftoi` rounds toward zero, clamps to [-2147483648.999, 2147483647.999] and returns 0 for NaN (**D3D11**) | **Fixed.** `ftoi` and `ftou` (opcodes 27, 28) now go through `un_f2i`. Three real differences were found by running it: NaN converted to `INT_MIN` on a real GPU (D3D11 says 0); `2147483648.0` converted to `2147483520` and `4294967296.0` to `4294967040`, because WGSL clamps to the largest *float* in range, where D3D11 gives `0x7FFFFFFF` and `0xFFFFFFFF`; and the lower end (`INT_MIN`, 0 for unsigned) and truncation toward zero already agreed (**D3D11**). | The `i32(round(...))` at one other site (line 306) is a different instruction and was not touched |
| 8 | **Derivatives in non-uniform control flow** | `dpdx` returns an indeterminate value if the call is not in uniform control flow; `textureSample` has the same rule | Diagnostic off, so it compiles | **Open and important.** A shader that samples after a divergent `if` or `discard` can read garbage mips. Find them with a pass that records which `sample` and `ddx` instructions follow a divergent branch, then hoist those samples above the branch (compute the result unconditionally, then select) |
| 9 | **Derivative flavour** | `dpdx` is "either fine or coarse" (**spec**). Shader Model 5 has only `deriv_rtx_coarse` (one derivative per 2x2 quad, exact calculation left to the vendor) and `deriv_rtx_fine`; plain `deriv_rtx` and `deriv_rty` are gone (**D3D11**) | Opcodes 122–125 map to `dpdxCoarse`, `dpdxFine` and the `y` forms; the unsuffixed opcodes 11 and 12 map to plain `dpdx` (**code**) | Already correct for Shader Model 5. Plain `dpdx` only matters for SM4.x shaders, where the original is vendor-defined too, so there is nothing to fix |
| 10 | **Mip selection and LOD bias** | Sampling rules match D3D closely but not identically across vendors | Passes bias and anisotropy | Compare `SampleBias` and `SampleLevel` results on a test texture of known colours per mip |
| 11 | **Depth and clip space** | WebGPU depth range is 0 to 1 like D3D | Maps directly; D3D9 depth bias converted | Keep the existing test (`uewtest gfx`) and add a depth-bias test |
| 12 | **Pixel centres and half-pixel** | D3D9 needs a half-pixel shift; D3D10+ does not | D3D9 handled; D3D11 `SV_Position` centre noted as a source of one-pixel seams (**note**) | Add a one-pixel-grid test for `SV_Position` and `ld` offsets |
| 13 | **Sample coverage, MSAA, centroid, `EvaluateAttribute*`** | WGSL lacks per-sample evaluation | Evaluates at the pixel (line 1306) | Accept unless a game uses per-sample shading; then expect edge differences |
| 14 | **sRGB conversion** | Done by the format, not the shader | `texfmt()` table | Keep `uewtest gfx webgpu srgb`; check linear versus sRGB views for every format the game creates |
| 15 | **Unsupported stages** | No hull or domain shaders | Those draws are skipped (**note**, README) | Tessellated geometry will be missing; the only fix is an emulation pass |
| 16 | **Geometry shaders** | WebGPU has none | Emulated in `gpu_wgpu.c` | Verify vertex order and primitive ID against native on a test |
| 17 | **Precision of packed formats** | `r11g11b10`, `unorm10_2`, half floats are converted in the runtime | `texfmt()`, `CV_UN16`, line 813 | Round-trip test per format: write known values, read back, compare to native |

## Direct3D 9, Unreal Engine 2 and 3

UE2 and UE3 shaders are Shader Model 2/3, and the fixed-function pipeline is generated as shaders too. The common
mismatches are different from D3D11:

- **Half-pixel offset.** Emulated in the vertex shader. If one pass looks blurred or shifted by half a pixel, check that
  the viewport in use for that pass reached the constant (`D3D9_CB_EXTRA`).
- **Alpha test, fog and clip planes.** Done in the pixel or vertex shader on the generated path. Test each against a
  native frame, since games use them for foliage and decals.
- **`rsq` and `rcp`.** D3D9 `rsq` takes the absolute value first, and both must return exactly 1.0 for 1.0 and give
  infinity for a zero source (**D3D9**; the vertex shader page's pseudo-code says `FLT_MAX` for 0 while its text says
  infinity). The translator now does this through `uew_rcp` and `uew_rsq` (infinity, the documented text and the pixel
  shader behaviour).
- **`min`, `max`, `log`, `lit`, `exp`.** Checked against the D3D9 pages. `exp` is `pow(2, x)`, which `exp2` matches.
  `min` is `(a < b) ? a : b` and `max` is `(a >= b) ? a : b`, which differs from WGSL's `min` and `max` for equal values
  (the sign of a zero) and for NaN; they now use `uew_min` and `uew_max`. `log` is `log2(abs(x))` and `-FLT_MAX` for a
  zero source, where WGSL gives `-inf`; it now uses `uew_log`. `lit` returns 0 for its z component unless both `src.x` and
  `src.y` are positive; the old helper computed a power whenever `src.x` was positive, which gave infinity for a negative
  power and 1 for a zero power with `src.y <= 0`, and it is corrected. Running the helpers over 100 pairs of 0, -0, 1, -1,
  2, 0.5, NaN, +inf, -inf and 3 against the pages' pseudo-code: 0 mismatches for the new helpers, and 20 each for plain WGSL
  `min`, `max` and `log`. `lit` was checked against the pseudo-code but the old version was not run.
- **`lit`, `nrm`, `sincos` macros, `texkill`, relative addressing, `loop`/`rep` with integer registers.** Each is a place
  for a one-instruction difference. `uewtest extract-d3d9` pulls every shader from a game so they can all be run.
- **Texture formats.** `P8`, DXT variants and L8A8 are converted on upload; verify channel order and alpha.

## How to prove a shader matches

Work up this ladder; each rung catches a different class of mistake.

1. **Compiles and runs.** Translate every shader and compile the WGSL with the browser's own compiler. **Exists**:
   `extract-dxbc`, `wgsl_dump`, `wgsl-check`, `extract-d3d9`.
2. **Instruction tests.** One tiny shader per opcode and operand type, run on the translator and on native Direct3D,
   compared per pixel. **Exists in part**: `uewtest isa` for the CPU side and `uewtest gfx` for D3D8/9/11 triangles. A
   *shader* ISA suite (every DXBC opcode with edge-case inputs: NaN, Inf, zero, denormal, negative zero, INT_MIN, shift
   counts of 32 and above) is the missing piece, and it covers rows 4–7 above.
3. **Differential execution per game shader (idea).** Take each shader the game ships. Generate inputs (random plus the
   edge values above, plus constants captured from a real run). Run the original DXBC through native Direct3D 11 (WARP,
   so the answer does not depend on one vendor's GPU) and the translated WGSL in a browser, writing results to a buffer,
   and compare under the [tolerances](#tolerances). Report per shader: max ULP error per output, any NaN or Inf
   mismatch, any integer mismatch. This is the one tool that tells you a shader is equal rather than "looks fine".
4. **Frame diff against a native capture (process).** Capture one frame of the original game on Windows (RenderDoc, or
   the game's own screenshot with fixed seed and camera) and the same frame in UEWASM, with the same settings and the
   problem effects isolated using the cvars in [RENDERING.md](RENDERING.md#unreal-engine-settings-that-work-around-problems).
   Diff the output, then diff the intermediate targets (G-buffer, shadow maps, post-process inputs). The first target that
   differs names the pass, and the draw inside it names the shader. The page's frame capture
   ([RENDERING.md](RENDERING.md#frame-capture)) supplies the UEWASM side.
5. **Regression set.** Keep a handful of golden frames per supported game and compare on every translator change, so a
   fix for one shader cannot silently break another. Extend `uewtest gfx` with a game-frame mode.

### Tolerances

These are proposals to start from, not measured limits.

| What is compared | Suggested tolerance |
|---|---|
| Integer, bit, comparison, select, floor, ceil, trunc, round | exact |
| Add, subtract, multiply | exact except for `fma` versus separate multiply and add (within 1 ULP) |
| `x / y`, `rcp`, `sqrt`, `rsq`, `exp`, `log`, `sin`, `cos`, `pow` | within the ULP bound the spec gives, plus a margin for the native device's own error |
| Final 8-bit colour | at most 1 level per channel on 99.9% of pixels; larger differences must be explained |
| Depth and shadow maps | compare with a bias; exact equality is not expected between different GPUs |
| Positions | identical for identical inputs inside one pipeline (`@invariant`); across native and web allow sub-pixel error |

## Settings that make fidelity work easier

- Compare with temporal effects off (`r.PostProcessAAQuality 0`, `r.MotionBlurQuality 0`, `r.EyeAdaptationQuality 0`) so
  frames are repeatable.
- Fix the random seed, camera, time and resolution on both sides.
- For UE2 and UE3, keep the same ini and the same render path (the D3D8 and D3D9 paths are different shaders).
- Remember that `mad`, `rcp` and `rsq` results depend on the native GPU too. Use WARP as the reference for difference
  testing so the reference is stable.

## Checklist

- [ ] Every shader in the game translates with no `unsupported opcode`
- [ ] Every translated shader compiles in the browser (`wgsl-check`)
- [ ] A NaN and Inf test of `min`, `max`, `saturate`, `clamp`, `rcp(0)` and `rsq(0)` matches native
- [ ] Integer division, shifts and float-to-int conversions at their edges match native
- [ ] No `sample` or derivative runs after a divergent branch or `discard` in a shader that depends on it
- [ ] Packed and compressed texture formats round-trip
- [ ] One-pixel-grid test for `SV_Position`, half-pixel and `ld` offsets passes
- [ ] sRGB and linear views checked for every format the game creates
- [ ] Skipped draws (hull and domain shaders, unsupported opcodes) listed for the game
- [ ] A golden frame per game passes within tolerance after every translator change

## Sources

- [WebGPU Shading Language (W3C)](https://www.w3.org/TR/WGSL/): floating point accuracy and flushing, `min`, `fma`,
  `round`, `inverseSqrt`, derivatives and the `derivative_uniformity` diagnostic, `@invariant`, integer division.
- In this repository: `runtime/dxbc_wgsl.c`, `runtime/d3d9_wgsl.c`, `runtime/gpu_wgpu.c`, `runtime/d3d9.c`, and the
  rendering notes in [RENDERING.md](RENDERING.md).
- [Direct3D 11.3 Functional Specification](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm):
  floating point rules (denormal flushing, `min`/`max` with NaN, `precise` and `mad`), `rcp`, `rsq`, `ftoi`, `udiv`,
  `ishl`, derivatives.
- Direct3D 9 shader reference on Microsoft Learn: `rcp` and `rsq` for vertex and pixel shaders
  ([`rcp - vs`](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/rcp---vs),
  [`rsq - vs`](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/rsq---vs)).
- Direct3D 9 pages for `exp`, `log`, `lit`, `min`, `max` and `pow` on Microsoft Learn (same `direct3dhlsl` section).
- Still unchecked: `texkill` and relative addressing in the D3D9 reference, and every behaviour on real GPUs beyond the
  one tried (the specifications allow vendor differences). The fixes were tested on small compiled shaders and helper
  functions in Chrome's WebGPU, not on a game. The `uewtest gfx` suites were run afterwards with Chrome as the browser
  (`UEWASM_BROWSER`; Edge did not start its DevTools endpoint on that machine): `webgpu`, `webgpu d3d9`, `webgpu d3d8`,
  `webgpu d3d8 x64`, `webgpu volume` and `webgl2` passed, and `webgpu srgb` failed with a clear colour of (13, 25, 76) where
  about (63, 89, 149) is expected. That failure was not caused by the shader changes (it was identical with the translator
  files reverted to the last commit). The cause was that the test program never received its `srgb` argument: ucrtbase's
  command line was never initialised, so a program built with the DLL CRT saw `argc == 1`, and on the web build the lookup
  that would have fixed it read a string literal as an ordinal. Both are fixed in `runtime/rt.c`, and the forwarded-export
  lookup in `rt.c` and `GetProcAddress` in `hle_kernel32.c` use the name-only `rt_get_export_named` too; all seven
  suites pass. These small programs use no division, `min`, `max`, `rcp`, `rsq` or conversion edge cases, so they show
  that the translator still works, not that the new edge-case code is exercised.
