// MMX and the SSE integer instructions on MMX registers, as UE2-era code (appMemcpy, Bink, Pixomatic) uses them: every
// result printed, so the recompile is compared with the real CPU. 32-bit only: MSVC has no __m64 in x64 builds, where
// the test prints a skip line instead.
#include <stdio.h>
#include <string.h>

#if defined(_M_IX86)
#include <xmmintrin.h>

static unsigned long long q(__m64 v) { unsigned long long r; memcpy(&r, &v, 8); return r; }
static __m64 m(unsigned long long v) { __m64 r; memcpy(&r, &v, 8); return r; }
#define SHOW(name, expr) printf("%-10s %016llx\n", name, q(expr))

int main(void)
{
    __m64 a = m(0x8001ff7f1234fedcull), b = m(0x7fff0102abcd0010ull), c = m(0x00ff00800f0ff0f0ull);
    SHOW("paddb", _mm_add_pi8(a, b));
    SHOW("paddw", _mm_add_pi16(a, b));
    SHOW("paddd", _mm_add_pi32(a, b));
    SHOW("paddsb", _mm_adds_pi8(a, b));
    SHOW("paddsw", _mm_adds_pi16(a, b));
    SHOW("paddusb", _mm_adds_pu8(a, b));
    SHOW("psubw", _mm_sub_pi16(a, b));
    SHOW("psubusw", _mm_subs_pu16(a, b));
    SHOW("pmullw", _mm_mullo_pi16(a, b));
    SHOW("pmulhw", _mm_mulhi_pi16(a, b));
    SHOW("pmaddwd", _mm_madd_pi16(a, b));
    SHOW("pand", _mm_and_si64(a, c));
    SHOW("pandn", _mm_andnot_si64(a, c));
    SHOW("por", _mm_or_si64(a, c));
    SHOW("pxor", _mm_xor_si64(a, c));
    SHOW("psllw4", _mm_slli_pi16(a, 4));
    SHOW("psrlq12", _mm_srli_si64(a, 12));
    SHOW("psrad3", _mm_srai_pi32(a, 3));
    SHOW("psllq_r", _mm_sll_si64(a, m(9)));
    SHOW("psrlw_r", _mm_srl_pi16(a, m(5)));
    SHOW("pcmpeqb", _mm_cmpeq_pi8(a, b));
    SHOW("pcmpgtw", _mm_cmpgt_pi16(a, b));
    SHOW("punpcklbw", _mm_unpacklo_pi8(a, b));
    SHOW("punpckhbw", _mm_unpackhi_pi8(a, b));
    SHOW("punpcklwd", _mm_unpacklo_pi16(a, b));
    SHOW("punpckhwd", _mm_unpackhi_pi16(a, b));
    SHOW("punpckhdq", _mm_unpackhi_pi32(a, b));
    SHOW("packsswb", _mm_packs_pi16(a, b));
    SHOW("packuswb", _mm_packs_pu16(a, b));
    SHOW("packssdw", _mm_packs_pi32(a, b));
    /* SSE additions on MMX registers */
    SHOW("pshufw1b", _mm_shuffle_pi16(a, 0x1B));
    SHOW("pmaxsw", _mm_max_pi16(a, b));
    SHOW("pminub", _mm_min_pu8(a, b));
    SHOW("pavgb", _mm_avg_pu8(a, b));
    SHOW("pmulhuw", _mm_mulhi_pu16(a, b));
    SHOW("pinsrw2", _mm_insert_pi16(a, 0xBEEF, 2));
    printf("%-10s %08x\n", "pextrw3", _mm_extract_pi16(a, 3));
    printf("%-10s %08x\n", "pmovmskb", _mm_movemask_pi8(a));
    printf("%-10s %08x\n", "movd", _mm_cvtsi64_si32(a));
    SHOW("movd_in", _mm_cvtsi32_si64(0x89abcdef));
    __m128 f = _mm_set_ps(4.5f, -3.25f, 1.75f, -2.5f);
    SHOW("cvtps2pi", _mm_cvtps_pi32(f));
    SHOW("cvttps2pi", _mm_cvttps_pi32(f));
    __m128 g = _mm_cvtpi32_ps(_mm_set1_ps(9.0f), m(0xfffffffd00000007ull));
    float out[4];
    _mm_storeu_ps(out, g);
    _mm_empty();   /* before any x87 use: MMX shares the x87 registers on real hardware */
    printf("%-10s %g %g %g %g\n", "cvtpi2ps", out[0], out[1], out[2], out[3]);
    return 0;
}
#else
int main(void) { printf("mmx: 32-bit only\n"); return 0; }
#endif
