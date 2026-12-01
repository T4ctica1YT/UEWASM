// The audio compression manager's decoders, as games use them to turn ADPCM sounds into PCM: MS ADPCM (mono and
// stereo, every predictor) and IMA ADPCM through acmStreamOpen/Size/PrepareHeader/Convert, plus a PCM-to-PCM
// conversion and acmFormatSuggest. The ADPCM blocks are generated here from a fixed pseudo-random nibble stream, so
// the decoded bytes (printed as checksums) can be compared with Windows' own codecs.
#include <windows.h>
#include <mmreg.h>
#include <msacm.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "msacm32.lib")

static unsigned rng = 12345;
static unsigned next(void) { rng = rng * 1103515245u + 12345u; return rng >> 16; }
static unsigned fnv(const unsigned char* p, unsigned n) { unsigned h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }
static void put16(unsigned char* p, int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }

static const short COEF[7][2] = { { 256, 0 }, { 512, -256 }, { 0, 0 }, { 192, 64 }, { 240, 0 }, { 460, -208 }, { 392, -232 } };

/* MS ADPCM blocks: per channel a predictor (rotating through all seven), a delta and two samples, then nibbles */
static void make_msadpcm(unsigned char* out, int blocks, int align, int ch)
{
    for (int b = 0; b < blocks; b++) {
        unsigned char* p = out + b * align;
        for (int c = 0; c < ch; c++) *p++ = (unsigned char)((b + c) % 7);
        for (int c = 0; c < ch; c++) { put16(p, 16 + (int)(next() % 900)); p += 2; }
        for (int c = 0; c < ch; c++) { put16(p, (int)(next() % 20000) - 10000); p += 2; }
        for (int c = 0; c < ch; c++) { put16(p, (int)(next() % 20000) - 10000); p += 2; }
        while (p < out + (b + 1) * align) {
            unsigned r = next();
            int hi = (int)(r % 7) - 3, lo = (int)((r >> 4) % 7) - 3;
            if ((r & 0x700) == 0) hi = (r & 0x800) ? 7 : -8;   /* now and then the largest steps, to reach the clamps */
            *p++ = (unsigned char)(((hi & 15) << 4) | (lo & 15));
        }
    }
}
/* IMA ADPCM blocks: per channel a sample and a step index, then nibbles */
static void make_imaadpcm(unsigned char* out, int blocks, int align, int ch)
{
    for (int b = 0; b < blocks; b++) {
        unsigned char* p = out + b * align;
        for (int c = 0; c < ch; c++) { put16(p, (int)(next() % 20000) - 10000); p[2] = (unsigned char)(next() % 89); p[3] = 0; p += 4; }
        while (p < out + (b + 1) * align) *p++ = (unsigned char)next();
    }
}

static void run(const char* name, WAVEFORMATEX* src, unsigned char* data, unsigned len)
{
    WAVEFORMATEX dst;
    memset(&dst, 0, sizeof dst);
    MMRESULT r = acmFormatSuggest(NULL, src, &dst, sizeof dst, ACM_FORMATSUGGESTF_WFORMATTAG);
    if (src->wFormatTag != WAVE_FORMAT_PCM) {
        dst.wFormatTag = WAVE_FORMAT_PCM;
        r = acmFormatSuggest(NULL, src, &dst, sizeof dst, ACM_FORMATSUGGESTF_WFORMATTAG);
    }
    printf("%s suggest %u: %u ch %lu Hz %u bits\n", name, r, dst.nChannels, (unsigned long)dst.nSamplesPerSec, dst.wBitsPerSample);
    HACMSTREAM s = NULL;
    r = acmStreamOpen(&s, NULL, src, &dst, NULL, 0, 0, 0);
    if (r) { printf("%s open failed %u\n", name, r); return; }
    DWORD out = 0;
    acmStreamSize(s, len, &out, ACM_STREAMSIZEF_SOURCE);
    static unsigned char pcm[1 << 20];
    ACMSTREAMHEADER h;
    memset(&h, 0, sizeof h);
    h.cbStruct = sizeof h;
    h.pbSrc = data; h.cbSrcLength = len;
    h.pbDst = pcm; h.cbDstLength = out;
    acmStreamPrepareHeader(s, &h, 0);
    r = acmStreamConvert(s, &h, 0);
    printf("%s convert %u: size %lu, used %lu of %u, wrote %lu, checksum %08x\n", name, r, (unsigned long)out, (unsigned long)h.cbSrcLengthUsed, len,
           (unsigned long)h.cbDstLengthUsed, fnv(pcm, h.cbDstLengthUsed));
    acmStreamUnprepareHeader(s, &h, 0);
    acmStreamClose(s, 0);
}

int main(void)
{
    /* unbuffered: the 64-bit original otherwise loses its buffered output at exit (stderr still shows) */
    setvbuf(stdout, NULL, _IONBF, 0);
    static unsigned char buf[1 << 18];
    /* MS ADPCM: ADPCMWAVEFORMAT with its seven coefficient pairs */
    for (int ch = 1; ch <= 2; ch++) {
        unsigned char fmt[64];
        memset(fmt, 0, sizeof fmt);
        WAVEFORMATEX* w = (WAVEFORMATEX*)fmt;
        int align = 256 * ch, spb = (align - 7 * ch) * 8 / (4 * ch) + 2;
        w->wFormatTag = WAVE_FORMAT_ADPCM; w->nChannels = (WORD)ch; w->nSamplesPerSec = 22050;
        w->nBlockAlign = (WORD)align; w->wBitsPerSample = 4; w->cbSize = 32;
        w->nAvgBytesPerSec = 22050 * align / spb;
        put16(fmt + 18, spb); put16(fmt + 20, 7);
        for (int i = 0; i < 7; i++) { put16(fmt + 22 + 4 * i, COEF[i][0]); put16(fmt + 24 + 4 * i, COEF[i][1]); }
        make_msadpcm(buf, 9, align, ch);
        run(ch == 1 ? "msadpcm mono" : "msadpcm stereo", w, buf, 9 * align);
    }
    /* IMA ADPCM: IMAADPCMWAVEFORMAT */
    for (int ch = 1; ch <= 2; ch++) {
        unsigned char fmt[32];
        memset(fmt, 0, sizeof fmt);
        WAVEFORMATEX* w = (WAVEFORMATEX*)fmt;
        int align = 256 * ch, spb = (align - 4 * ch) * 8 / (4 * ch) + 1;
        w->wFormatTag = WAVE_FORMAT_IMA_ADPCM; w->nChannels = (WORD)ch; w->nSamplesPerSec = 22050;
        w->nBlockAlign = (WORD)align; w->wBitsPerSample = 4; w->cbSize = 2;
        w->nAvgBytesPerSec = 22050 * align / spb;
        put16(fmt + 18, spb);
        make_imaadpcm(buf, 9, align, ch);
        run(ch == 1 ? "imaadpcm mono" : "imaadpcm stereo", w, buf, 9 * align);
    }
    /* PCM 16-bit stereo to 16-bit mono and to 8-bit stereo at the same rate */
    {
        WAVEFORMATEX src = { WAVE_FORMAT_PCM, 2, 22050, 22050 * 4, 4, 16, 0 }, dst8 = { WAVE_FORMAT_PCM, 2, 22050, 22050 * 2, 2, 8, 0 };
        for (int i = 0; i < 4000; i++) buf[i] = (unsigned char)next();
        HACMSTREAM s = NULL;
        MMRESULT r = acmStreamOpen(&s, NULL, &src, &dst8, NULL, 0, 0, 0);
        static unsigned char out[8192];
        if (!r) {
            ACMSTREAMHEADER h;
            memset(&h, 0, sizeof h);
            h.cbStruct = sizeof h; h.pbSrc = buf; h.cbSrcLength = 4000; h.pbDst = out; h.cbDstLength = sizeof out;
            acmStreamPrepareHeader(s, &h, 0);
            r = acmStreamConvert(s, &h, 0);
            fprintf(stderr, "pcm 16->8 convert %u: used %lu wrote %lu checksum %08x\n", r, (unsigned long)h.cbSrcLengthUsed, (unsigned long)h.cbDstLengthUsed,
                    fnv(out, h.cbDstLengthUsed));
            printf("pcm 16->8 %s\n", r == 0 && h.cbDstLengthUsed == 2000 ? "ok" : "failed");
            acmStreamUnprepareHeader(s, &h, 0);
            acmStreamClose(s, 0);
        } else {
            printf("pcm open failed %u\n", r);
        }
    }
    return 0;
}
