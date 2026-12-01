/* DirectDraw, as far as Direct3D 8/9-era games still touch it: Shrek 2's Game.exe (UE2) creates a DirectDraw object only
   to ask IDirectDraw7::GetAvailableVidMem how much video memory there is, and others read the caps, the device
   identifier or the display mode the same way before creating their Direct3D device. Nothing is drawn through it:
   surfaces, clippers, palettes and mode changes are refused or accepted without effect. */
#include "com.h"

#include <string.h>

static ComKind K_DD = { "IDirectDraw7", 30, { 0 } };
/* IID_IDirectDraw {6C14DB80-A733-11CE-A521-0020AF0BE560}, IDirectDraw2 {B3A6F3E0-2B43-11CF-A2DE-00AA00B93356},
   IDirectDraw4 {9C59509A-39BD-11D1-8C4A-00C04FD930C5}, IDirectDraw7 {15E65EC0-3B9C-11D2-B92F-00609797EA5B} */
static const uint8_t IID_DD7[16] = { 0xC0, 0x5E, 0xE6, 0x15, 0x9C, 0x3B, 0xD2, 0x11, 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B };
static const uint8_t IID_DD4[16] = { 0x9A, 0x50, 0x59, 0x9C, 0xBD, 0x39, 0xD1, 0x11, 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 };
static const uint8_t IID_DD2[16] = { 0xE0, 0xF3, 0xA6, 0xB3, 0x43, 0x2B, 0xCF, 0x11, 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 };
static const uint8_t IID_DD1[16] = { 0x80, 0xDB, 0x14, 0x6C, 0x33, 0xA7, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 };

/* what the page reports as video memory: 512 MB, all free (D3D9's GetAvailableTextureMem reports far more; this is the
   size DirectDraw-era code expects to see on a card of its day without overflowing 32-bit maths) */
#define VIDMEM (512u << 20)
enum { DDERR_INVALIDPARAMS = 0x80070057u, DDERR_UNSUPPORTED = 0x80004001u, DDERR_NOINTERFACE = 0x80004002u };

static void ok(CPU* c) { RET(0); }
static void unsupported(CPU* c) { RET(DDERR_UNSUPPORTED); }
static void dd_qi(CPU* c)
{
    if (!A3) { RET(DDERR_INVALIDPARAMS); return; }
    if (iid_eq(A2, IID_DD7) || iid_eq(A2, IID_DD4) || iid_eq(A2, IID_DD2) || iid_eq(A2, IID_DD1)) {
        ST32(THIS + 8, LD32(THIS + 8) + 1);
        STP(A3, THIS);
        RET(0);
        return;
    }
    STP(A3, 0);
    RET(DDERR_NOINTERFACE);
}
/* GetAvailableVidMem(DDSCAPS2*, total*, free*) */
static void dd_vidmem(CPU* c)
{
    if (A3) ST32(A3, VIDMEM);
    if (A4) ST32(A4, VIDMEM);
    RET(0);
}
/* GetCaps(driver DDCAPS*, emulation DDCAPS*): the size each caller filled in, the video memory, and 3D | blits */
static void fill_caps(uint64_t p)
{
    if (!p) return;
    uint32_t n = (uint32_t)LD32(p);
    if (n < 8 || n > 0x200) return;
    memset(G2H(p + 4), 0, n - 4);
    ST32(p + 4, 0x00000001 | 0x00000040);               /* DDCAPS_3D | DDCAPS_BLT */
    if (n >= 0x44) { ST32(p + 0x3C, VIDMEM); ST32(p + 0x40, VIDMEM); }   /* dwVidMemTotal, dwVidMemFree */
}
static void dd_caps(CPU* c) { fill_caps(A2); fill_caps(A3); RET(0); }
/* GetDisplayMode(DDSURFACEDESC2*): the page's size, 32-bit X8R8G8B8, 60 Hz */
static void dd_mode(CPU* c)
{
    uint64_t p = A2;
    if (!p) { RET(DDERR_INVALIDPARAMS); return; }
    uint32_t n = (uint32_t)LD32(p);
    if (n < 108 || n > 124) n = 124;
    memset(G2H(p + 4), 0, n - 4);
    ST32(p + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000);       /* DDSD_CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT */
    int sw = 1280, sh = 720;
    host_canvas_size(&sw, &sh);
    uint32_t w = (uint32_t)sw, h = (uint32_t)sh;
    ST32(p + 8, h); ST32(p + 12, w); ST32(p + 16, w * 4);
    ST32(p + 24, 60);                                   /* refresh rate, in the union with the mipmap count */
    uint64_t pf = p + 72;                               /* DDPIXELFORMAT */
    ST32(pf, 32); ST32(pf + 4, 0x40);                   /* DDPF_RGB */
    ST32(pf + 12, 32); ST32(pf + 16, 0xFF0000); ST32(pf + 20, 0xFF00); ST32(pf + 24, 0xFF);
    RET(0);
}
/* GetDeviceIdentifier(DDDEVICEIDENTIFIER2*, flags): driver and description strings, vendor/device ids, GUID */
static void dd_identifier(CPU* c)
{
    uint64_t p = A2;
    if (!p) { RET(DDERR_INVALIDPARAMS); return; }
    memset(G2H(p), 0, 1072);
    strcpy((char*)G2H(p), "uewasm.dll");
    strcpy((char*)G2H(p + 512), "WebGPU");
    ST32(p + 1024 + 8, 0x10DE); ST32(p + 1024 + 12, 0x0001);   /* after the 64-bit driver version: vendor, device */
    ST32(p + 1068, 1);                                  /* dwWHQLLevel */
    RET(0);
}
/* GetMonitorFrequency / GetScanLine / GetVerticalBlankStatus */
static void dd_freq(CPU* c) { if (A2) ST32(A2, 60); RET(0); }
static void dd_vblank(CPU* c) { if (A2) ST32(A2, 0); RET(0); }

static void setup(void)
{
    static int done;
    if (done) return;
    done = 1;
    com_iunknown(&K_DD);
    for (int i = 3; i < 30; i++) K_DD.slots[i] = unsupported;
    K_DD.slots[0] = dd_qi;
    K_DD.slots[3] = ok;                                 /* Compact */
    K_DD.slots[11] = dd_caps; K_DD.slots[12] = dd_mode;
    K_DD.slots[15] = dd_freq; K_DD.slots[16] = dd_vblank; K_DD.slots[17] = dd_vblank;
    K_DD.slots[18] = ok;                                /* Initialize */
    K_DD.slots[19] = ok; K_DD.slots[20] = ok; K_DD.slots[21] = ok; K_DD.slots[22] = ok;   /* RestoreDisplayMode, SetCooperativeLevel, SetDisplayMode, WaitForVerticalBlank */
    K_DD.slots[23] = dd_vidmem;
    K_DD.slots[25] = ok; K_DD.slots[26] = ok;           /* RestoreAllSurfaces, TestCooperativeLevel */
    K_DD.slots[27] = dd_identifier;
    /* 32-bit stack arguments per method, `this` included */
    static const char args[] = "311145435513232222213634311343";
    for (int i = 0; args[i] && i < 30; i++) K_DD.nargs[i] = (uint8_t)(args[i] - '0');
}

static void create(CPU* c, uint64_t out)
{
    setup();
    if (!out) { RET(DDERR_INVALIDPARAMS); return; }
    STP(out, com_new(&K_DD, NULL, 0));
    RET(0);
}
HLE(DirectDrawCreate) { create(c, A2); }
/* DirectDrawCreateEx(guid, out, iid, outer): only IDirectDraw7 is asked for this way */
HLE(DirectDrawCreateEx) { create(c, A2); }
