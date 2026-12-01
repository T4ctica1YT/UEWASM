/* DirectSound 8 (UE3-era games and their audio middleware, e.g. Wwise on Dishonored; UE2 games and the OpenAL router
   UE2's ALAudio loads): secondary buffers in guest memory, mixed at their own sample rate and volume by one guest
   thread into the page's audio output (host_audio_*), with play/write cursors, looping, Lock/Unlock wrap-around and
   position notifications. The primary buffer carries the output format and, through IDirectSound3DListener, the
   listener. Buffers made with DSBCAPS_CTRL3D answer IDirectSound3DBuffer: their position, distances and mode set a
   distance rolloff and a stereo pan against the listener, the sound cone attenuates a source facing away, and the
   source's and listener's velocities shift its pitch (Doppler). Deferred settings apply at once. Effects and capture
   are not implemented.

   Capture (voice chat, such as UT2004's) is there with ?mic=1: IDirectSoundCapture8 and capture buffers with Lock, the
   capture/read cursors, looping and position notifications, filled from the browser's microphone at the buffer's own
   format by a capture thread. Without the switch there is no capture device (DSERR_NODRIVER), so a game turns voice
   chat off instead of the page asking for the microphone unprompted. */
#include "com.h"
#include "sched.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void sync_set_event(uint64_t h);
enum { RATE = 48000, PASS = 480, MAXBUF = 256 };

typedef struct {
    uint64_t obj, mem;
    uint32_t size, flags, ch, bits, flt, rate, align, freq;
    double pos;                 /* play position in frames */
    int playing, looping, primary;
    float vol;
    int32_t vol_db, pan;
    uint8_t fmt[40];
    uint32_t nnotify;
    struct { uint32_t off; uint64_t ev; } notify[64];
    /* DirectSound3D (DS3DBUFFER without dwSize): position, velocity, cone angles and orientation, outside volume,
       min/max distance, mode (0 normal, 1 head-relative, 2 disabled) */
    int is3d;
    float pos3[3], vel3[3];
    uint32_t cone_in, cone_out;
    float cone_dir[3];
    int32_t cone_vol;
    float min_dist, max_dist;
    uint32_t mode3;
    int capture;                /* a capture buffer: written from the microphone, pos counts captured frames */
} Buf;

/* DS3DLISTENER without dwSize */
static struct {
    float pos[3], vel[3], front[3], top[3];
    float dist_factor, rolloff, doppler;
} L = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 }, 1.0f, 1.0f, 1.0f };

static Buf* bufs[MAXBUF];
static int nbufs, mixer;
static ComKind K_DS = { "IDirectSound8", 12, { 0 } }, K_Buf = { "IDirectSoundBuffer8", 24, { 0 } }, K_Notify = { "IDirectSoundNotify", 4, { 0 } };
static ComKind K_3D = { "IDirectSound3DBuffer", 21, { 0 } }, K_Lis = { "IDirectSound3DListener", 18, { 0 } };
static ComKind K_DSC = { "IDirectSoundCapture8", 6, { 0 } }, K_CBuf = { "IDirectSoundCaptureBuffer8", 14, { 0 } };
static const uint8_t IID_Notify[16] = { 0x83, 0x07, 0x21, 0xB0, 0xCD, 0x89, 0xD0, 0x11, 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16 };
/* IID_IDirectSound3DBuffer {279AFA86-4981-11CE-A521-0020AF0BE560}, IID_IDirectSound3DListener {279AFA84-...} */
static const uint8_t IID_3DBuf[16] = { 0x86, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 };
static const uint8_t IID_3DLis[16] = { 0x84, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 };
/* CLSID_DirectSound {47D4D946-62E8-11CF-93BC-444553540000}, CLSID_DirectSound8 {3901CC3F-84B5-4FA4-BA35-AA8172B8A09B} */
static const uint8_t CLSID_DS[16] = { 0x46, 0xD9, 0xD4, 0x47, 0xE8, 0x62, 0xCF, 0x11, 0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };
static const uint8_t CLSID_DS8[16] = { 0x3F, 0xCC, 0x01, 0x39, 0xB5, 0x84, 0xA4, 0x4F, 0xBA, 0x35, 0xAA, 0x81, 0x72, 0xB8, 0xA0, 0x9B };

static Buf* B(uint64_t o) { return o ? (Buf*)com_host(o) : NULL; }
static void ok(CPU* c) { RET(0); }

static float sample(const Buf* b, uint32_t frame, uint32_t chn)
{
    const uint8_t* p = G2H(b->mem);
    uint32_t k = frame * b->ch + (chn < b->ch ? chn : 0);
    if (b->flt) { float f; memcpy(&f, p + 4 * k, 4); return f; }
    if (b->bits == 8) return (p[k] - 128) / 128.0f;
    if (b->bits == 16) { int16_t s; memcpy(&s, p + 2 * k, 2); return s / 32768.0f; }
    if (b->bits == 24) { int32_t s = (int32_t)((uint32_t)p[3 * k] << 8 | (uint32_t)p[3 * k + 1] << 16 | (uint32_t)p[3 * k + 2] << 24); return s / 2147483648.0f; }
    int32_t s; memcpy(&s, p + 4 * k, 4); return s / 2147483648.0f;
}

static void fire(Buf* b, uint32_t from, uint32_t to)
{
    /* events for notification offsets the play cursor passed (bytes, [from, to) with wrap-around) */
    for (uint32_t i = 0; i < b->nnotify; i++) {
        uint32_t o = b->notify[i].off;
        if (o == 0xFFFFFFFFu) continue;
        int hit = from <= to ? (o >= from && o < to) : (o >= from || o < to);
        if (hit && b->notify[i].ev) sync_set_event(b->notify[i].ev);
    }
}
static void stopped(Buf* b)
{
    for (uint32_t i = 0; i < b->nnotify; i++) if (b->notify[i].off == 0xFFFFFFFFu && b->notify[i].ev) sync_set_event(b->notify[i].ev);
}

/* a 3D buffer's left/right gains: inverse-distance rolloff past the minimum distance (held at the maximum), and an
   equal-power pan from where the source lies against the listener's right axis (top x front, D3D's left-handed
   axes). Head-relative positions are already in listener space */
static float norm3(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

/* the cone: full volume inside half the inside angle (seen from the source along its cone orientation), the outside
   volume (hundredths of a dB) past half the outside angle, a dB-linear blend between */
static float cone3d(const Buf* b, const float* to_listener, float d)
{
    if (b->cone_in >= 360 && b->cone_out >= 360) return 1.0f;
    float cl = norm3(b->cone_dir);
    if (cl < 1e-6f || d < 1e-6f) return 1.0f;
    float cosang = (to_listener[0] * b->cone_dir[0] + to_listener[1] * b->cone_dir[1] + to_listener[2] * b->cone_dir[2]) / (cl * d);
    if (cosang > 1) cosang = 1;
    if (cosang < -1) cosang = -1;
    float ang = acosf(cosang) * 2.0f * 57.29578f;      /* the full cone angle this direction sits on */
    float in = (float)b->cone_in, out = (float)(b->cone_out < b->cone_in ? b->cone_in : b->cone_out);
    float db = 0.0f;
    if (ang >= out) db = (float)b->cone_vol;
    else if (ang > in && out > in) db = (float)b->cone_vol * (ang - in) / (out - in);
    return db >= 0 ? 1.0f : powf(10.0f, db / 2000.0f);
}

/* the Doppler pitch ratio: speed of sound 343.3 m/s, velocities in units per second scaled to metres by the distance
   factor, both along the line from the source to the listener; DopplerFactor 0 turns it off */
static double doppler3d(const Buf* b, const float* to_listener, float d)
{
    if (L.doppler <= 0 || d < 1e-6f) return 1.0;
    const float c = 343.3f;
    float u[3] = { to_listener[0] / d, to_listener[1] / d, to_listener[2] / d };
    float vs = (b->vel3[0] * u[0] + b->vel3[1] * u[1] + b->vel3[2] * u[2]) * L.dist_factor * L.doppler;
    float vl = b->mode3 == 1 ? 0.0f : (L.vel[0] * u[0] + L.vel[1] * u[1] + L.vel[2] * u[2]) * L.dist_factor * L.doppler;
    if (vs > 0.9f * c) vs = 0.9f * c;
    double r = (double)(c - vl) / (double)(c - vs);
    return r < 0.25 ? 0.25 : r > 4.0 ? 4.0 : r;
}

static void gains3d(const Buf* b, float g[2])
{
    float rel[3];
    for (int k = 0; k < 3; k++) rel[k] = b->mode3 == 1 ? b->pos3[k] : b->pos3[k] - L.pos[k];
    float d = sqrtf(rel[0] * rel[0] + rel[1] * rel[1] + rel[2] * rel[2]);
    float mn = b->min_dist > 0 ? b->min_dist : 1.0f, mx = b->max_dist > mn ? b->max_dist : mn;
    float de = d < mx ? d : mx, gain = 1.0f;
    if (de > mn) gain = mn / (mn + L.rolloff * (de - mn));
    float pan = 0.0f;
    if (d > 1e-6f) {
        float r[3];
        if (b->mode3 == 1) { r[0] = 1; r[1] = 0; r[2] = 0; }
        else {
            r[0] = L.top[1] * L.front[2] - L.top[2] * L.front[1];
            r[1] = L.top[2] * L.front[0] - L.top[0] * L.front[2];
            r[2] = L.top[0] * L.front[1] - L.top[1] * L.front[0];
        }
        float rl = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (rl > 1e-6f) pan = (rel[0] * r[0] + rel[1] * r[1] + rel[2] * r[2]) / (d * rl);
    }
    float to_l[3] = { -rel[0], -rel[1], -rel[2] };
    gain *= cone3d(b, to_l, d);
    float a = (pan + 1.0f) * 0.78539816f;
    g[0] = gain * fminf(1.0f, cosf(a) * 1.41421356f);
    g[1] = gain * fminf(1.0f, sinf(a) * 1.41421356f);
}

static void mix_loop(CPU* c)
{
    static float out[2 * PASS];
    sched_set_prio();
    for (;;) {
        if (host_audio_queued() > RATE / 20) { sched_sleep(c, 5); continue; }
        memset(out, 0, sizeof out);
        int any = 0;
        for (int i = 0; i < nbufs; i++) {
            Buf* b = bufs[i];
            if (!b || b->primary || !b->playing || !b->align || !b->mem) continue;
            uint32_t frames = b->size / b->align;
            if (!frames) continue;
            double step = (double)(b->freq ? b->freq : b->rate) / RATE;
            uint32_t before = (uint32_t)b->pos * b->align;
            float lv = b->vol * (b->pan > 0 ? powf(10.0f, -b->pan / 2000.0f) : 1.0f);
            float rv = b->vol * (b->pan < 0 ? powf(10.0f, b->pan / 2000.0f) : 1.0f);
            if (b->is3d && b->mode3 != 2) {
                float g3[2], to_l[3];
                gains3d(b, g3);
                lv = b->vol * g3[0]; rv = b->vol * g3[1];
                for (int k = 0; k < 3; k++) to_l[k] = b->mode3 == 1 ? -b->pos3[k] : L.pos[k] - b->pos3[k];
                step *= doppler3d(b, to_l, norm3(to_l));
            }
            for (int n = 0; n < PASS; n++) {
                uint32_t f = (uint32_t)b->pos;
                if (f >= frames) {
                    if (!b->looping) { b->playing = 0; b->pos = 0; stopped(b); break; }
                    b->pos -= frames;
                    f = (uint32_t)b->pos;
                }
                out[2 * n] += sample(b, f, 0) * lv;
                out[2 * n + 1] += sample(b, f, b->ch > 1 ? 1 : 0) * rv;
                b->pos += step;
            }
            if (b->playing && b->looping && b->pos >= frames) b->pos -= frames * (uint32_t)(b->pos / frames);
            fire(b, before, ((uint32_t)b->pos % frames) * b->align);
            any = 1;
        }
        if (!any) { sched_sleep(c, 5); continue; }
        for (int n = 0; n < 2 * PASS; n++) out[n] = out[n] > 1 ? 1 : out[n] < -1 ? -1 : out[n];
        host_audio_write(out, PASS);
    }
}

static void set_format(Buf* b, uint64_t w)
{
    if (!w) return;
    uint16_t tag = (uint16_t)LD16(w);
    b->ch = (uint32_t)LD16(w + 2);
    b->rate = (uint32_t)LD32(w + 4);
    b->align = (uint32_t)LD16(w + 12);
    b->bits = (uint32_t)LD16(w + 14);
    b->flt = tag == 3 || (tag == 0xFFFE && LD32(w + 24) == 3);
    uint32_t n = tag == 1 || tag == 3 ? 16 : 18 + (uint32_t)LD16(w + 16);
    memcpy(b->fmt, G2H(w), n > sizeof b->fmt ? sizeof b->fmt : n);
    if (!b->align) b->align = b->ch * b->bits / 8;
}

/* ---- IDirectSound8 ---- */
static void ds_create_buffer(CPU* c)
{
    uint64_t d = A2;
    if (!d || !A3 || nbufs >= MAXBUF) { RET(0x80070057); return; }
    Buf* b = calloc(1, sizeof *b);
    b->flags = (uint32_t)LD32(d + 4);
    b->size = (uint32_t)LD32(d + 8);
    b->primary = b->flags & 1;
    b->vol = 1;
    b->is3d = !b->primary && (b->flags & 0x10) != 0;     /* DSBCAPS_CTRL3D */
    b->min_dist = 1.0f; b->max_dist = 1e9f;
    b->cone_in = b->cone_out = 360;
    b->cone_dir[2] = 1.0f;
    b->ch = 2; b->rate = 44100; b->bits = 16; b->align = 4;
    set_format(b, LDP(d + 16));
    if (b->primary) b->size = b->size ? b->size : 4096;
    b->mem = g_calloc((uint64_t)b->size + 16);
    b->obj = com_new(&K_Buf, b, 0);
    bufs[nbufs++] = b;
    if (!mixer) {
        mixer = 1;
        host_audio_open(RATE);
        sched_create(rt_dyn_thunk(mix_loop, "dsound_mixer"), 0, 0);
    }
    STP(A3, b->obj);
    RET(0);
}
static void ds_caps(CPU* c)
{
    uint64_t p = A2;
    uint32_t n = p ? (uint32_t)LD32(p) : 0;
    if (n > 4) memset(G2H(p + 4), 0, n - 4);
    if (n >= 8) ST32(p + 4, 0x0F | 0x400 | 0xC00);    /* continuous rate, mono/stereo, 8/16 bit, secondary buffers */
    if (n >= 16) { ST32(p + 8, 100); ST32(p + 12, 200000); }
    RET(0);
}
static void ds_duplicate(CPU* c)
{
    Buf* s = B(A2);
    if (!s || !A3 || nbufs >= MAXBUF) { RET(0x80070057); return; }
    Buf* b = calloc(1, sizeof *b);
    *b = *s;
    b->playing = 0; b->pos = 0; b->nnotify = 0;
    b->obj = com_new(&K_Buf, b, 0);
    bufs[nbufs++] = b;
    STP(A3, b->obj);
    RET(0);
}
static void ds_speaker(CPU* c) { if (A2) ST32(A2, 4); RET(0); }   /* DSSPEAKER_STEREO */

/* ---- IDirectSoundBuffer8 ---- */
static void buf_qi(CPU* c)
{
    Buf* b = B(THIS);
    uint64_t o = THIS;
    if (b && iid_eq(A2, IID_Notify)) o = com_new(&K_Notify, b, 0);
    else if (b && b->is3d && iid_eq(A2, IID_3DBuf)) o = com_new(&K_3D, b, 0);
    else if (b && b->primary && iid_eq(A2, IID_3DLis)) o = com_new(&K_Lis, b, 0);
    else if (iid_eq(A2, IID_3DBuf) || iid_eq(A2, IID_3DLis)) { STP(A3, 0); RET(0x80004002); return; }   /* E_NOINTERFACE */
    else ST32(THIS + 8, LD32(THIS + 8) + 1);
    STP(A3, o);
    RET(0);
}
static void buf_release(CPU* c)
{
    uint32_t n = (uint32_t)LD32(THIS + 8);
    if (n) n--;
    ST32(THIS + 8, n);
    Buf* b = B(THIS);
    if (!n && b) b->playing = 0;   /* the memory stays: the mixer may be reading it */
    RET(n);
}
static void buf_caps(CPU* c)
{
    Buf* b = B(THIS);
    uint64_t p = A2;
    if (!b || !p) { RET(0x80070057); return; }
    ST32(p + 4, b->flags); ST32(p + 8, b->size); ST32(p + 12, 0); ST32(p + 16, 0);
    RET(0);
}
static void buf_position(CPU* c)
{
    Buf* b = B(THIS);
    if (!b) { RET(0x80070057); return; }
    uint32_t play = b->align ? ((uint32_t)b->pos * b->align) % (b->size ? b->size : 1) : 0;
    /* the write cursor leads by ~15 ms, as on hardware */
    uint32_t lead = b->align * ((b->freq ? b->freq : b->rate) * 15 / 1000);
    if (A2) ST32(A2, play);
    if (A3) ST32(A3, b->size ? (play + lead) % b->size : 0);
    RET(0);
}
static void buf_format(CPU* c)
{
    Buf* b = B(THIS);
    uint32_t n = b ? (b->fmt[0] == 1 || b->fmt[0] == 3 ? 16 : 18 + (uint32_t)(b->fmt[16] | b->fmt[17] << 8)) : 0;
    if (n > sizeof b->fmt) n = sizeof b->fmt;
    if (A2 && b) memcpy(G2H(A2), b->fmt, n < (uint32_t)A3 ? n : (uint32_t)A3);
    if (A4) ST32(A4, n);
    RET(0);
}
static void buf_get_volume(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? (uint32_t)b->vol_db : 0); RET(0); }
static void buf_get_pan(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? (uint32_t)b->pan : 0); RET(0); }
static void buf_get_freq(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? (b->freq ? b->freq : b->rate) : 0); RET(0); }
static void buf_status(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b && b->playing ? 1 | (b->looping ? 4 : 0) : 0); RET(0); }
static void buf_lock(CPU* c)
{
    Buf* b = B(THIS);
    uint32_t off = (uint32_t)A2, n = (uint32_t)A3, fl = (uint32_t)ARG(8);
    if (!b || !b->size) { RET(0x80070057); return; }
    if (fl & 1) { uint32_t w; uint32_t play = b->align ? ((uint32_t)b->pos * b->align) % b->size : 0; w = play; off = w; }
    if (fl & 2) { off = 0; n = b->size; }
    off %= b->size;
    if (n > b->size) n = b->size;
    uint32_t first = off + n <= b->size ? n : b->size - off;
    if (A4) STP(A4, b->mem + off);
    if (ARG(5)) ST32(ARG(5), first);
    if (ARG(6)) STP(ARG(6), first < n ? b->mem : 0);
    if (ARG(7)) ST32(ARG(7), n - first);
    RET(0);
}
static void buf_play(CPU* c)
{
    Buf* b = B(THIS);
    if (b) { b->playing = 1; b->looping = ((uint32_t)ARG(4) & 1) != 0; }
    RET(0);
}
static void buf_set_pos(CPU* c) { Buf* b = B(THIS); if (b && b->align) b->pos = (double)((uint32_t)A2 / b->align); RET(0); }
static void buf_set_format(CPU* c) { Buf* b = B(THIS); if (b) set_format(b, A2); RET(0); }
static void buf_set_volume(CPU* c)
{
    Buf* b = B(THIS);
    if (b) { b->vol_db = (int32_t)A2; b->vol = b->vol_db <= -10000 ? 0.0f : powf(10.0f, b->vol_db / 2000.0f); }
    RET(0);
}
static void buf_set_pan(CPU* c) { Buf* b = B(THIS); if (b) b->pan = (int32_t)A2; RET(0); }
static void buf_set_freq(CPU* c) { Buf* b = B(THIS); if (b) b->freq = (uint32_t)A2; RET(0); }
static void buf_stop(CPU* c) { Buf* b = B(THIS); if (b && b->playing) { b->playing = 0; stopped(b); } RET(0); }
static void buf_unsupported(CPU* c) { RET(0x80004001); }

/* ---- IDirectSoundNotify: DSBPOSITIONNOTIFY { offset, pointer-sized event handle } ---- */
static void notify_set(CPU* c)
{
    Buf* b = B(THIS);
    uint32_t n = (uint32_t)A2, each = RT_G32 ? 8 : 16;
    if (!b) { RET(0x80070057); return; }
    b->nnotify = n < 64 ? n : 64;
    for (uint32_t i = 0; i < b->nnotify; i++) { b->notify[i].off = (uint32_t)LD32(A3 + (uint64_t)each * i); b->notify[i].ev = LDP(A3 + (uint64_t)each * i + GP); }
    RET(0);
}

/* ---- IDirectSound3DBuffer / IDirectSound3DListener ---- */
/* a float argument (1-based, `this` included): Win64 passes the first four in xmm registers, the rest on the stack */
static float farg(CPU* c, int n) { return RT_G32 || n > 4 ? com_fbits(ARG(n)) : c->x[n - 1].f[0]; }
static void put3(uint64_t p, const float* v) { if (p) memcpy(G2H(p), v, 12); }
static void get3(float* v, uint64_t p) { if (p) memcpy(v, G2H(p), 12); }
static void putf(uint64_t p, float v) { if (p) memcpy(G2H(p), &v, 4); }

static void b3_get_all(CPU* c)
{
    Buf* b = B(THIS);
    uint64_t p = A2;
    if (!b || !p) { RET(0x80070057); return; }
    put3(p + 4, b->pos3); put3(p + 16, b->vel3);
    ST32(p + 28, b->cone_in); ST32(p + 32, b->cone_out);
    put3(p + 36, b->cone_dir); ST32(p + 48, (uint32_t)b->cone_vol);
    putf(p + 52, b->min_dist); putf(p + 56, b->max_dist); ST32(p + 60, b->mode3);
    RET(0);
}
static void b3_set_all(CPU* c)
{
    Buf* b = B(THIS);
    uint64_t p = A2;
    if (!b || !p) { RET(0x80070057); return; }
    get3(b->pos3, p + 4); get3(b->vel3, p + 16);
    b->cone_in = (uint32_t)LD32(p + 28); b->cone_out = (uint32_t)LD32(p + 32);
    get3(b->cone_dir, p + 36); b->cone_vol = (int32_t)LD32(p + 48);
    memcpy(&b->min_dist, G2H(p + 52), 4); memcpy(&b->max_dist, G2H(p + 56), 4);
    b->mode3 = (uint32_t)LD32(p + 60);
    RET(0);
}
static void b3_get_cone_angles(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? b->cone_in : 0); if (A3) ST32(A3, b ? b->cone_out : 0); RET(0); }
static void b3_get_cone_dir(CPU* c) { Buf* b = B(THIS); if (b) put3(A2, b->cone_dir); RET(0); }
static void b3_get_cone_vol(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? (uint32_t)b->cone_vol : 0); RET(0); }
static void b3_get_max(CPU* c) { Buf* b = B(THIS); if (b) putf(A2, b->max_dist); RET(0); }
static void b3_get_min(CPU* c) { Buf* b = B(THIS); if (b) putf(A2, b->min_dist); RET(0); }
static void b3_get_mode(CPU* c) { Buf* b = B(THIS); if (A2) ST32(A2, b ? b->mode3 : 0); RET(0); }
static void b3_get_pos(CPU* c) { Buf* b = B(THIS); if (b) put3(A2, b->pos3); RET(0); }
static void b3_get_vel(CPU* c) { Buf* b = B(THIS); if (b) put3(A2, b->vel3); RET(0); }
static void b3_set_cone_angles(CPU* c) { Buf* b = B(THIS); if (b) { b->cone_in = (uint32_t)A2; b->cone_out = (uint32_t)A3; } RET(0); }
static void b3_set_cone_dir(CPU* c) { Buf* b = B(THIS); if (b) { b->cone_dir[0] = farg(c, 2); b->cone_dir[1] = farg(c, 3); b->cone_dir[2] = farg(c, 4); } RET(0); }
static void b3_set_cone_vol(CPU* c) { Buf* b = B(THIS); if (b) b->cone_vol = (int32_t)A2; RET(0); }
static void b3_set_max(CPU* c) { Buf* b = B(THIS); if (b) b->max_dist = farg(c, 2); RET(0); }
static void b3_set_min(CPU* c) { Buf* b = B(THIS); if (b) b->min_dist = farg(c, 2); RET(0); }
static void b3_set_mode(CPU* c) { Buf* b = B(THIS); if (b) b->mode3 = (uint32_t)A2; RET(0); }
static void b3_set_pos(CPU* c) { Buf* b = B(THIS); if (b) { b->pos3[0] = farg(c, 2); b->pos3[1] = farg(c, 3); b->pos3[2] = farg(c, 4); } RET(0); }
static void b3_set_vel(CPU* c) { Buf* b = B(THIS); if (b) { b->vel3[0] = farg(c, 2); b->vel3[1] = farg(c, 3); b->vel3[2] = farg(c, 4); } RET(0); }

static void l_get_all(CPU* c)
{
    uint64_t p = A2;
    if (!p) { RET(0x80070057); return; }
    put3(p + 4, L.pos); put3(p + 16, L.vel); put3(p + 28, L.front); put3(p + 40, L.top);
    putf(p + 52, L.dist_factor); putf(p + 56, L.rolloff); putf(p + 60, L.doppler);
    RET(0);
}
static void l_set_all(CPU* c)
{
    uint64_t p = A2;
    if (!p) { RET(0x80070057); return; }
    get3(L.pos, p + 4); get3(L.vel, p + 16); get3(L.front, p + 28); get3(L.top, p + 40);
    memcpy(&L.dist_factor, G2H(p + 52), 4); memcpy(&L.rolloff, G2H(p + 56), 4); memcpy(&L.doppler, G2H(p + 60), 4);
    RET(0);
}
static void l_get_dist(CPU* c) { putf(A2, L.dist_factor); RET(0); }
static void l_get_doppler(CPU* c) { putf(A2, L.doppler); RET(0); }
static void l_get_orient(CPU* c) { put3(A2, L.front); put3(A3, L.top); RET(0); }
static void l_get_pos(CPU* c) { put3(A2, L.pos); RET(0); }
static void l_get_rolloff(CPU* c) { putf(A2, L.rolloff); RET(0); }
static void l_get_vel(CPU* c) { put3(A2, L.vel); RET(0); }
static void l_set_dist(CPU* c) { L.dist_factor = farg(c, 2); RET(0); }
static void l_set_doppler(CPU* c) { L.doppler = farg(c, 2); RET(0); }
static void l_set_orient(CPU* c)
{
    for (int k = 0; k < 3; k++) { L.front[k] = farg(c, 2 + k); L.top[k] = farg(c, 5 + k); }
    RET(0);
}
static void l_set_pos(CPU* c) { L.pos[0] = farg(c, 2); L.pos[1] = farg(c, 3); L.pos[2] = farg(c, 4); RET(0); }
static void l_set_rolloff(CPU* c) { L.rolloff = farg(c, 2); RET(0); }
static void l_set_vel(CPU* c) { L.vel[0] = farg(c, 2); L.vel[1] = farg(c, 3); L.vel[2] = farg(c, 4); RET(0); }

static void setup(void)
{
    static int done;
    if (done) return;
    done = 1;
    com_iunknown(&K_DS); com_iunknown(&K_Buf); com_iunknown(&K_Notify); com_iunknown(&K_3D); com_iunknown(&K_Lis);
    /* 32-bit stack arguments per method, `this` included */
    static const char b3_args[] = "311232222222345333355", l_args[] = "311222322233385351";
    for (int i = 0; b3_args[i]; i++) K_3D.nargs[i] = (uint8_t)(b3_args[i] - '0');
    for (int i = 0; l_args[i]; i++) K_Lis.nargs[i] = (uint8_t)(l_args[i] - '0');
    GuestFn b3[21] = { 0, 0, 0, b3_get_all, b3_get_cone_angles, b3_get_cone_dir, b3_get_cone_vol, b3_get_max, b3_get_min, b3_get_mode,
                       b3_get_pos, b3_get_vel, b3_set_all, b3_set_cone_angles, b3_set_cone_dir, b3_set_cone_vol, b3_set_max, b3_set_min,
                       b3_set_mode, b3_set_pos, b3_set_vel };
    for (int i = 3; i < 21; i++) K_3D.slots[i] = b3[i];
    GuestFn ls[18] = { 0, 0, 0, l_get_all, l_get_dist, l_get_doppler, l_get_orient, l_get_pos, l_get_rolloff, l_get_vel, l_set_all,
                       l_set_dist, l_set_doppler, l_set_orient, l_set_pos, l_set_rolloff, l_set_vel, ok };
    for (int i = 3; i < 18; i++) K_Lis.slots[i] = ls[i];
    static const char ds_args[] = "311423312222", buf_args[] = "311234222238422222151445";
    for (int i = 0; ds_args[i]; i++) K_DS.nargs[i] = (uint8_t)(ds_args[i] - '0');
    for (int i = 0; buf_args[i]; i++) K_Buf.nargs[i] = (uint8_t)(buf_args[i] - '0');
    K_Notify.nargs[3] = 3;
    K_DS.slots[3] = ds_create_buffer; K_DS.slots[4] = ds_caps; K_DS.slots[5] = ds_duplicate; K_DS.slots[6] = ok; K_DS.slots[7] = ok;
    K_DS.slots[8] = ds_speaker; K_DS.slots[9] = ok; K_DS.slots[10] = ok; K_DS.slots[11] = ok;
    K_Buf.slots[0] = buf_qi; K_Buf.slots[2] = buf_release;
    GuestFn s[24] = { 0, 0, 0, buf_caps, buf_position, buf_format, buf_get_volume, buf_get_pan, buf_get_freq, buf_status, ok, buf_lock, buf_play,
                      buf_set_pos, buf_set_format, buf_set_volume, buf_set_pan, buf_set_freq, buf_stop, ok, ok, buf_unsupported, buf_unsupported,
                      buf_unsupported };
    for (int i = 3; i < 24; i++) K_Buf.slots[i] = s[i];
    K_Notify.slots[3] = notify_set;
}

static uint64_t new_device(void) { setup(); return com_new(&K_DS, NULL, 0); }

/* ---- DirectSound capture ---- */
static Buf* cbufs[8];
static int ncbufs, capturer;
static void capture_loop(CPU* c)
{
    static float in[4800];
    for (;;) {
        sched_sleep(c, 10);
        for (int i = 0; i < ncbufs; i++) {
            Buf* b = cbufs[i];
            if (!b || !b->playing || !b->align || !b->size) continue;
            uint32_t frames = b->size / b->align, room = frames;
            if (room > 4800) room = 4800;
            int n = host_mic_read(in, (int)room);
            uint32_t before = ((uint32_t)b->pos % frames) * b->align;
            for (int k = 0; k < n; k++) {
                uint32_t f = (uint32_t)b->pos % frames;
                uint8_t* p = (uint8_t*)G2H(b->mem) + (uint64_t)f * b->align;
                float v = in[k] < -1 ? -1 : in[k] > 1 ? 1 : in[k];
                for (uint32_t ch = 0; ch < b->ch; ch++) {
                    if (b->bits == 8) p[ch] = (uint8_t)(v * 127.0f + 128.0f);
                    else { int16_t s = (int16_t)(v * 32767.0f); memcpy(p + 2 * ch, &s, 2); }
                }
                b->pos += 1;
                if (!b->looping && (uint32_t)b->pos >= frames) { b->playing = 0; stopped(b); break; }
            }
            if (n) fire(b, before, ((uint32_t)b->pos % frames) * b->align);
        }
    }
}
static Buf* CB(uint64_t o) { return o ? (Buf*)com_host(o) : NULL; }
/* DSCBUFFERDESC: size, flags, buffer bytes, reserved, format pointer */
static void dsc_create_buffer(CPU* c)
{
    uint64_t d = A2;
    if (!d || !A3 || ncbufs >= 8) { RET(0x80070057); return; }
    uint64_t w = LDP(d + 16);
    if (!w || LD16(w) != 1) { RET(0x88780032); return; }   /* DSERR_BADFORMAT: PCM only */
    Buf* b = calloc(1, sizeof *b);
    b->capture = 1;
    b->size = (uint32_t)LD32(d + 8);
    set_format(b, w);
    if (!b->size || !b->align || (b->bits != 8 && b->bits != 16) || b->ch > 2) { free(b); RET(0x88780032); return; }
    b->mem = g_calloc((uint64_t)b->size + 16);
    b->obj = com_new(&K_CBuf, b, 0);
    cbufs[ncbufs++] = b;
    if (!host_mic_open((int)b->rate)) host_log("[dsound] capture buffer made, but the microphone could not be opened");
    if (!capturer) { capturer = 1; sched_create(rt_dyn_thunk(capture_loop, "dsound_capture"), 0, 0); }
    STP(A3, b->obj);
    RET(0);
}
/* DSCCAPS: size, flags, formats (WAVE_FORMAT_* bits), channels */
static void dsc_caps(CPU* c)
{
    uint64_t p = A2;
    if (!p) { RET(0x80070057); return; }
    ST32(p + 4, 0); ST32(p + 8, 0xFFF); ST32(p + 12, 2);
    RET(0);
}
static void cb_caps(CPU* c) { Buf* b = CB(THIS); if (!b || !A2) { RET(0x80070057); return; } ST32(A2 + 4, 0); ST32(A2 + 8, b->size); ST32(A2 + 12, 0); RET(0); }
static void cb_position(CPU* c)
{
    Buf* b = CB(THIS);
    if (!b) { RET(0x80070057); return; }
    uint32_t pos = b->align && b->size ? ((uint32_t)b->pos * b->align) % b->size : 0;
    if (A2) ST32(A2, pos);
    if (A3) ST32(A3, pos);
    RET(0);
}
static void cb_status(CPU* c) { Buf* b = CB(THIS); if (A2) ST32(A2, b && b->playing ? 1 | (b->looping ? 2 : 0) : 0); RET(0); }   /* DSCBSTATUS_CAPTURING, LOOPING */
static void cb_start(CPU* c) { Buf* b = CB(THIS); if (b) { b->playing = 1; b->looping = ((uint32_t)A2 & 1) != 0; } RET(0); }
static void cb_stop(CPU* c) { Buf* b = CB(THIS); if (b && b->playing) { b->playing = 0; stopped(b); } RET(0); }
/* Lock(offset, bytes, p1, n1, p2, n2, flags): DSCBLOCK_ENTIREBUFFER is 1 */
static void cb_lock(CPU* c)
{
    Buf* b = CB(THIS);
    uint32_t off = (uint32_t)A2, n = (uint32_t)A3, fl = (uint32_t)ARG(8);
    if (!b || !b->size) { RET(0x80070057); return; }
    if (fl & 1) { off = 0; n = b->size; }
    off %= b->size;
    if (n > b->size) n = b->size;
    uint32_t first = off + n <= b->size ? n : b->size - off;
    if (A4) STP(A4, b->mem + off);
    if (ARG(5)) ST32(ARG(5), first);
    if (ARG(6)) STP(ARG(6), first < n ? b->mem : 0);
    if (ARG(7)) ST32(ARG(7), n - first);
    RET(0);
}
static void cb_qi(CPU* c)
{
    Buf* b = CB(THIS);
    uint64_t o = THIS;
    if (b && iid_eq(A2, IID_Notify)) o = com_new(&K_Notify, b, 0);
    else ST32(THIS + 8, LD32(THIS + 8) + 1);
    STP(A3, o);
    RET(0);
}
static void cb_release(CPU* c)
{
    uint32_t n = (uint32_t)LD32(THIS + 8);
    if (n) n--;
    ST32(THIS + 8, n);
    Buf* b = CB(THIS);
    if (!n && b) b->playing = 0;   /* the memory stays: the capture thread may be writing it */
    RET(n);
}
static uint64_t new_capture(void)
{
    setup();
    static int done;
    if (!done) {
        done = 1;
        com_iunknown(&K_DSC); com_iunknown(&K_CBuf);
        static const char dsc_args[] = "311422", cb_args[] = "31123423821553";
        for (int i = 0; dsc_args[i]; i++) K_DSC.nargs[i] = (uint8_t)(dsc_args[i] - '0');
        for (int i = 0; i < 14; i++) K_CBuf.nargs[i] = (uint8_t)(cb_args[i] - '0');
        K_DSC.slots[3] = dsc_create_buffer; K_DSC.slots[4] = dsc_caps; K_DSC.slots[5] = ok;
        GuestFn s[14] = { cb_qi, 0, cb_release, cb_caps, cb_position, buf_format, cb_status, ok, cb_lock, cb_start, cb_stop, ok,
                          buf_unsupported, buf_unsupported };
        for (int i = 0; i < 14; i++) if (s[i]) K_CBuf.slots[i] = s[i];
    }
    return com_new(&K_DSC, NULL, 0);
}
static void capture_create(CPU* c)
{
    uint64_t out = A2;
    if (!out) { RET(0x80070057); return; }
    if (host_query_int("mic") <= 0) { STP(out, 0); RET(0x88780078); return; }   /* DSERR_NODRIVER: no ?mic=1 */
    STP(out, new_capture());
    RET(0);
}
HLE(DirectSoundCaptureCreate) { capture_create(c); }
HLE(DirectSoundCaptureCreate8) { capture_create(c); }

/* CoCreateInstance(CLSID_DirectSound(8)): the object, initialised by the game's IDirectSound8::Initialize */
int dsound_create(CPU* c, uint64_t clsid, uint64_t out)
{
    if (!iid_eq(clsid, CLSID_DS) && !iid_eq(clsid, CLSID_DS8)) return 0;
    if (out) STP(out, new_device());
    RET(0);
    return 1;
}
HLE(DirectSoundCreate8) { if (!A2) { RET(0x80070057); return; } STP(A2, new_device()); RET(0); }
HLE(DirectSoundCreate) { if (!A2) { RET(0x80070057); return; } STP(A2, new_device()); RET(0); }
