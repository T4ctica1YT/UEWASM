/* DirectInput 8: the system keyboard and mouse, from the browser's input (immediate state and buffered events), and the
   browser's gamepads as game controllers (UE2's joystick input): DIJOYSTATE/DIJOYSTATE2 with X/Y the left stick, Z the
   triggers, Rx/Ry the right stick, ten buttons and the d-pad as POV 0, axis ranges set through DIPROP_RANGE, objects
   listed by EnumObjects, and buffered events. Gamepad 0 is always listed (centred until the browser reveals a pad,
   which it does only once the pad is touched); 1-3 while connected. */
#include "com.h"

#include <string.h>

int user32_key(int vk);
void user32_di_mouse(int* dx, int* dy, int* dz);

static const uint8_t GUID_SysMouse[16] = { 0x60, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };
static const uint8_t GUID_SysKeyboard[16] = { 0x61, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };
/* {BF798031-483A-4DA2-AA99-5D64ED369700} and {BF798030-...} */
static const uint8_t IID_IDirectInput8W[16] = { 0x31, 0x80, 0x79, 0xBF, 0x3A, 0x48, 0xA2, 0x4D, 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 };
static const uint8_t IID_IDirectInput8A[16] = { 0x30, 0x80, 0x79, 0xBF, 0x3A, 0x48, 0xA2, 0x4D, 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 };
static const uint8_t iids_di[2][16] = {
    { 0x31, 0x80, 0x79, 0xBF, 0x3A, 0x48, 0xA2, 0x4D, 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 },
    { 0x30, 0x80, 0x79, 0xBF, 0x3A, 0x48, 0xA2, 0x4D, 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 } };
static ComKind K_DI = { "IDirectInput8", 11, {0}, iids_di, 2 };
static ComKind K_Dev = { "IDirectInputDevice8", 32, {0} };
/* gamepad instance GUIDs {75455750-4144-11F0-8000-00000000000n}, product GUID in DirectInput's PIDVID form
   (Xbox 360 controller: VID 045E, PID 028E), and GUID_Joystick */
static const uint8_t GUID_PadBase[16] = { 0x50, 0x57, 0x45, 0x75, 0x44, 0x41, 0xF0, 0x11, 0x80, 0x00, 0, 0, 0, 0, 0, 0 };
static const uint8_t GUID_PadProduct[16] = { 0x5E, 0x04, 0x8E, 0x02, 0, 0, 0, 0, 0, 0, 0x50, 0x49, 0x44, 0x56, 0x49, 0x44 };
static const uint8_t GUID_Joystick[16] = { 0x70, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };
int pad_get(int i, uint16_t* buttons, uint8_t* triggers, int16_t* sticks);
static int pad_guid(uint64_t g)
{
    if (!g) return -1;
    if (iid_eq(g, GUID_Joystick)) return 0;
    uint8_t b[16];
    memcpy(b, G2H(g), 16);
    return !memcmp(b, GUID_PadBase, 15) && b[15] < 4 ? b[15] : -1;
}
static int pad_listed(int i) { uint16_t b; uint8_t t[2]; int16_t s[4]; return i == 0 || pad_get(i, &b, t, s); }

/* DIK scan code of each virtual key (0 = none) */
static uint8_t vk2dik[256];
static void init_keys(void)
{
    static const uint8_t m[][2] = {
        { 0x1B, 0x01 }, { '1', 0x02 }, { '2', 0x03 }, { '3', 0x04 }, { '4', 0x05 }, { '5', 0x06 }, { '6', 0x07 }, { '7', 0x08 }, { '8', 0x09 },
        { '9', 0x0A }, { '0', 0x0B }, { 0xBD, 0x0C }, { 0xBB, 0x0D }, { 0x08, 0x0E }, { 0x09, 0x0F }, { 'Q', 0x10 }, { 'W', 0x11 }, { 'E', 0x12 },
        { 'R', 0x13 }, { 'T', 0x14 }, { 'Y', 0x15 }, { 'U', 0x16 }, { 'I', 0x17 }, { 'O', 0x18 }, { 'P', 0x19 }, { 0xDB, 0x1A }, { 0xDD, 0x1B },
        { 0x0D, 0x1C }, { 0xA2, 0x1D }, { 0x11, 0x1D }, { 'A', 0x1E }, { 'S', 0x1F }, { 'D', 0x20 }, { 'F', 0x21 }, { 'G', 0x22 }, { 'H', 0x23 },
        { 'J', 0x24 }, { 'K', 0x25 }, { 'L', 0x26 }, { 0xBA, 0x27 }, { 0xDE, 0x28 }, { 0xC0, 0x29 }, { 0xA0, 0x2A }, { 0x10, 0x2A }, { 0xDC, 0x2B },
        { 'Z', 0x2C }, { 'X', 0x2D }, { 'C', 0x2E }, { 'V', 0x2F }, { 'B', 0x30 }, { 'N', 0x31 }, { 'M', 0x32 }, { 0xBC, 0x33 }, { 0xBE, 0x34 },
        { 0xBF, 0x35 }, { 0xA1, 0x36 }, { 0x6A, 0x37 }, { 0xA4, 0x38 }, { 0x12, 0x38 }, { 0x20, 0x39 }, { 0x14, 0x3A }, { 0x70, 0x3B }, { 0x71, 0x3C },
        { 0x72, 0x3D }, { 0x73, 0x3E }, { 0x74, 0x3F }, { 0x75, 0x40 }, { 0x76, 0x41 }, { 0x77, 0x42 }, { 0x78, 0x43 }, { 0x79, 0x44 }, { 0x90, 0x45 },
        { 0x91, 0x46 }, { 0x67, 0x47 }, { 0x68, 0x48 }, { 0x69, 0x49 }, { 0x6D, 0x4A }, { 0x64, 0x4B }, { 0x65, 0x4C }, { 0x66, 0x4D }, { 0x6B, 0x4E },
        { 0x61, 0x4F }, { 0x62, 0x50 }, { 0x63, 0x51 }, { 0x60, 0x52 }, { 0x6E, 0x53 }, { 0x7A, 0x57 }, { 0x7B, 0x58 }, { 0xA3, 0x9D }, { 0x6F, 0xB5 },
        { 0x2C, 0xB7 }, { 0xA5, 0xB8 }, { 0x13, 0xC5 }, { 0x24, 0xC7 }, { 0x26, 0xC8 }, { 0x21, 0xC9 }, { 0x25, 0xCB }, { 0x27, 0xCD }, { 0x23, 0xCF },
        { 0x28, 0xD0 }, { 0x22, 0xD1 }, { 0x2D, 0xD2 }, { 0x2E, 0xD3 }, { 0x5B, 0xDB }, { 0x5C, 0xDC }, { 0x5D, 0xDD } };
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) if (!vk2dik[m[i][0]]) vk2dik[m[i][0]] = m[i][1];
}

/* per device: +0 kind (1 keyboard, 2 mouse, 3 gamepad), +4 acquired, +8 buffer size, +12 sequence, +16 previous key
   states (256; a gamepad's previous DIJOYSTATE), +272 previous mouse buttons, +276 gamepad index, +280 axis ranges
   (X, Y, Z, Rx, Ry, Rz: min, max) */
enum { D_KIND = 0, D_ACQ = 4, D_BUFSZ = 8, D_SEQ = 12, D_PREV = 16, D_PREVBTN = 272, D_PAD = 276, D_RANGE = 280, D_SIZE = 328 };

/* a gamepad as DIJOYSTATE (80 bytes): six axes scaled to their ranges, two sliders, four POVs, 32 buttons */
static void joy_state(uint64_t d, uint8_t* out)
{
    uint16_t b = 0;
    uint8_t t[2] = { 0, 0 };
    int16_t s[4] = { 0, 0, 0, 0 };
    memset(out, 0, 80);
    pad_get((int)LD32(d + D_PAD), &b, t, s);
    int32_t raw[6] = { s[0] + 32768, 32767 - s[1], 32767 + (t[0] - t[1]) * 128, s[2] + 32768, 32767 - s[3], 32767 };
    for (int k = 0; k < 6; k++) {
        int32_t mn = (int32_t)LD32(d + D_RANGE + 8ull * k), mx = (int32_t)LD32(d + D_RANGE + 8ull * k + 4);
        int32_t v = (int32_t)(mn + ((int64_t)raw[k] * ((int64_t)mx - mn) + 32767) / 65535);   /* rounded: a centred stick reads the middle */
        memcpy(out + 4 * k, &v, 4);
    }
    int up = b & 1, down = (b >> 1) & 1, left = (b >> 2) & 1, right = (b >> 3) & 1;
    static const uint32_t dirs[3][3] = { { 31500, 0, 4500 }, { 27000, 0xFFFFFFFFu, 9000 }, { 22500, 18000, 13500 } };
    uint32_t pov = dirs[down - up + 1][right - left + 1];
    memcpy(out + 32, &pov, 4);
    uint32_t none = 0xFFFFFFFFu;
    for (int k = 1; k < 4; k++) memcpy(out + 32 + 4 * k, &none, 4);
    static const uint16_t map[10] = { 0x1000, 0x2000, 0x4000, 0x8000, 0x100, 0x200, 0x20, 0x10, 0x40, 0x80 };   /* A B X Y LB RB Back Start LS RS */
    for (int i = 0; i < 10; i++) out[48 + i] = (b & map[i]) ? 0x80 : 0;
}
#define DEV(o) ((o) + COM_HDR)

static void ok(CPU* c) { RET(0); }
static void keyboard_state(uint8_t* out)
{
    memset(out, 0, 256);
    for (int vk = 1; vk < 256; vk++) if (vk2dik[vk] && user32_key(vk)) out[vk2dik[vk]] = 0x80;
}
static int buttons(void) { return (user32_key(1) ? 1 : 0) | (user32_key(2) ? 2 : 0) | (user32_key(4) ? 4 : 0) | (user32_key(5) ? 8 : 0) | (user32_key(6) ? 16 : 0); }

static void di_create_device(CPU* c)
{
    int pad = pad_guid(A2);
    int kind = iid_eq(A2, GUID_SysKeyboard) ? 1 : iid_eq(A2, GUID_SysMouse) ? 2 : pad >= 0 ? 3 : 0;
    if (!kind) { if (A3) STP(A3, 0); RET(0x80040154); return; }   /* REGDB_E_CLASSNOTREG: no such device */
    uint64_t o = com_new(&K_Dev, NULL, D_SIZE);
    memset(G2H(DEV(o)), 0, D_SIZE);
    ST32(DEV(o) + D_KIND, (uint32_t)kind);
    if (kind == 3) {
        ST32(DEV(o) + D_PAD, (uint32_t)pad);
        for (int k = 0; k < 6; k++) ST32(DEV(o) + D_RANGE + 8ull * k + 4, 65535);   /* DirectInput's default 0-65535 */
    }
    if (host_query_flag("inputdebug")) host_log("[input] DirectInput %s device made", kind == 1 ? "keyboard" : kind == 2 ? "mouse" : "gamepad");
    STP(A3, o);
    RET(0);
}
/* DIDEVICEINSTANCEW: size, instance guid, product guid, type, instance name[260], product name[260], ff guid, usage page, usage */
static void fill_instance(uint64_t p, int kind, int pad)
{
    memset(G2H(p), 0, 1100);
    ST32(p, 1100);
    if (kind == 3) {
        memcpy(G2H(p + 4), GUID_PadBase, 16);
        ST8(p + 19, (uint8_t)pad);
        memcpy(G2H(p + 20), GUID_PadProduct, 16);
        ST32(p + 36, 0x10215);                        /* DI8DEVTYPE_GAMEPAD / STANDARD, a HID device */
        const char* name = "Web Gamepad";
        for (int i = 0; name[i]; i++) { ST16(p + 40 + 2 * i, (uint8_t)name[i]); ST16(p + 560 + 2 * i, (uint8_t)name[i]); }
        ST16(p + 1096, 1); ST16(p + 1098, 5);        /* generic desktop, game pad */
        return;
    }
    memcpy(G2H(p + 4), kind == 1 ? GUID_SysKeyboard : GUID_SysMouse, 16);
    memcpy(G2H(p + 20), kind == 1 ? GUID_SysKeyboard : GUID_SysMouse, 16);
    ST32(p + 36, kind == 1 ? 0x0413 : 0x0212);   /* DI8DEVTYPE_KEYBOARD/PCENH, DI8DEVTYPE_MOUSE/UNKNOWN */
    const char* name = kind == 1 ? "Keyboard" : "Mouse";
    for (int i = 0; name[i]; i++) { ST16(p + 40 + 2 * i, (uint8_t)name[i]); ST16(p + 560 + 2 * i, (uint8_t)name[i]); }
    ST16(p + 1096, 1); ST16(p + 1098, kind == 1 ? 6 : 2);
}
static void di_enum_devices(CPU* c)
{
    uint32_t cls = (uint32_t)A2;
    uint64_t cb = A3, ref = A4, inst = g_alloc(1100);
    int stop = 0;
    for (int kind = 1; kind <= 2 && !stop; kind++) {
        if (cls && !(cls == 1 || (cls == 3 && kind == 1) || (cls == 2 && kind == 2))) continue;
        fill_instance(inst, kind, 0);
        uint64_t a[2] = { inst, ref };
        if (!rt_invoke(c, cb, 2, a)) stop = 1;   /* DIENUM_STOP */
    }
    /* game controllers: DI8DEVCLASS_ALL or GAMECTRL, or the gamepad type itself */
    for (int pad = 0; pad < 4 && !stop && (cls == 0 || cls == 4 || (cls & 0xFF) == 0x15); pad++) {
        if (!pad_listed(pad)) continue;
        fill_instance(inst, 3, pad);
        uint64_t a[2] = { inst, ref };
        if (!rt_invoke(c, cb, 2, a)) stop = 1;
    }
    g_free(inst);
    RET(0);
}
static void di_status(CPU* c)
{
    int pad = pad_guid(A2);
    RET(iid_eq(A2, GUID_SysKeyboard) || iid_eq(A2, GUID_SysMouse) || (pad >= 0 && pad_listed(pad)) ? 0 : 1);   /* DI_OK / DI_NOTATTACHED */
}

/* DIDEVCAPS: size, flags, devtype, axes, buttons, povs, ... */
static void dev_caps(CPU* c)
{
    int kind = (int)LD32(DEV(THIS) + D_KIND);
    uint64_t p = A2;
    uint32_t sz = (uint32_t)LD32(p);
    memset(G2H(p + 4), 0, sz > 4 ? sz - 4 : 0);
    if (kind == 3) {
        ST32(p + 4, 1);                               /* DIDC_ATTACHED */
        ST32(p + 8, 0x10215);
        ST32(p + 12, 5); ST32(p + 16, 10); ST32(p + 20, 1);   /* axes, buttons, POVs */
        RET(0);
        return;
    }
    ST32(p + 4, 5);   /* DIDC_ATTACHED | DIDC_EMULATED */
    ST32(p + 8, kind == 1 ? 0x0413 : 0x0212);
    ST32(p + 12, kind == 1 ? 0 : 3);
    ST32(p + 16, kind == 1 ? 128 : 5);
    RET(0);
}
/* DIPROPHEADER: size, header size, object, how; DIPROPDWORD adds the value at +16 */
static const uint64_t DIPROP_BUFFERSIZE = 1, DIPROP_AXISMODE = 2, DIPROP_RANGE = 4, DIPROP_DEADZONE = 5, DIPROP_SATURATION = 6;
/* the gamepad axis a property header names: DIPH_DEVICE (all, -1), DIPH_BYOFFSET (DIJOYSTATE offset), DIPH_BYID (the
   axis instance EnumObjects gave); -2 for anything else */
static int prop_axis(uint64_t h)
{
    uint32_t obj = (uint32_t)LD32(h + 8), how = (uint32_t)LD32(h + 12);
    if (how == 0) return -1;
    if (how == 1) return obj % 4 == 0 && obj < 24 ? (int)(obj / 4) : -2;
    if (how == 2) { uint32_t inst = (obj >> 8) & 0xFFFF; return (obj & 3) && inst < 5 ? (int)inst : -2; }
    return -2;
}
static void dev_set_prop(CPU* c)
{
    uint64_t d = DEV(THIS);
    if (A2 == DIPROP_BUFFERSIZE) ST32(d + D_BUFSZ, (uint32_t)LD32(A3 + 16));
    else if (A2 == DIPROP_RANGE && LD32(d + D_KIND) == 3) {
        int ax = prop_axis(A3);
        if (ax == -2) { RET(0x80070002); return; }   /* DIERR_OBJECTNOTFOUND */
        for (int k = 0; k < 6; k++) if (ax == -1 || ax == k) { ST32(d + D_RANGE + 8ull * k, (uint32_t)LD32(A3 + 16)); ST32(d + D_RANGE + 8ull * k + 4, (uint32_t)LD32(A3 + 20)); }
    }
    RET(0);   /* dead zone, saturation and the rest are accepted */
}
static void dev_get_prop(CPU* c)
{
    uint64_t d = DEV(THIS);
    if (A2 == DIPROP_BUFFERSIZE) ST32(A3 + 16, (uint32_t)LD32(d + D_BUFSZ));
    else if (A2 == DIPROP_AXISMODE) ST32(A3 + 16, LD32(d + D_KIND) == 3 ? 1 : 0);   /* DIPROPAXISMODE_ABS for pads, REL for the mouse */
    else if (A2 == DIPROP_RANGE && LD32(d + D_KIND) == 3) {
        int ax = prop_axis(A3);
        if (ax < 0) ax = 0;
        ST32(A3 + 16, (uint32_t)LD32(d + D_RANGE + 8ull * ax)); ST32(A3 + 20, (uint32_t)LD32(d + D_RANGE + 8ull * ax + 4));
    } else if ((A2 == DIPROP_DEADZONE || A2 == DIPROP_SATURATION) && LD32(d + D_KIND) == 3) ST32(A3 + 16, A2 == DIPROP_DEADZONE ? 0 : 10000);
    else { RET(0x80070002); return; }
    RET(0);
}
static void dev_acquire(CPU* c)
{
    uint64_t d = DEV(THIS);
    if (LD32(d + D_KIND) == 1) keyboard_state(G2H(d + D_PREV));
    else if (LD32(d + D_KIND) == 3) joy_state(d, G2H(d + D_PREV));
    else { int dx, dy, dz; user32_di_mouse(&dx, &dy, &dz); ST32(d + D_PREVBTN, (uint32_t)buttons()); }
    ST32(d + D_ACQ, 1);
    RET(0);
}
static void dev_unacquire(CPU* c) { ST32(DEV(THIS) + D_ACQ, 0); RET(0); }
static void dev_state(CPU* c)
{
    uint64_t d = DEV(THIS), out = A3;
    uint32_t n = (uint32_t)A2;
    if (!LD32(d + D_ACQ)) { RET(0x8007000C); return; }   /* DIERR_NOTACQUIRED */
    if (LD32(d + D_KIND) == 1) {
        uint8_t k[256];
        keyboard_state(k);
        memcpy(G2H(out), k, n < 256 ? n : 256);
    } else if (LD32(d + D_KIND) == 3) {
        /* DIJOYSTATE (80 bytes) or DIJOYSTATE2 (272: the same start, then velocity/acceleration/force axes, left zero) */
        uint8_t j[80];
        joy_state(d, j);
        memset(G2H(out), 0, n);
        memcpy(G2H(out), j, n < 80 ? n : 80);
    } else {
        int dx, dy, dz, b = buttons();
        user32_di_mouse(&dx, &dy, &dz);
        memset(G2H(out), 0, n);
        if (n >= 12) { ST32(out, (uint32_t)dx); ST32(out + 4, (uint32_t)dy); ST32(out + 8, (uint32_t)dz); }
        for (uint32_t i = 0; i < 8 && 12 + i < n; i++) ST8(out + 12 + i, (b >> i) & 1 ? 0x80 : 0);
    }
    RET(0);
}
/* DIDEVICEOBJECTDATA: offset, data, timestamp, sequence, app data (pointer-sized): 24 bytes on x64, 20 on x86 */
static void dev_data(CPU* c)
{
    uint64_t d = DEV(THIS), out = A3, inout = A4;
    uint32_t each = (uint32_t)A2 ? (uint32_t)A2 : (RT_G32 ? 20 : 24), cap = inout ? (uint32_t)LD32(inout) : 0, n = 0, peek = (uint32_t)ARG(5) & 1;
    if (!LD32(d + D_ACQ)) { if (inout) ST32(inout, 0); RET(0x8007000C); return; }
    uint32_t seq = (uint32_t)LD32(d + D_SEQ), t = (uint32_t)(host_ticks_ns() / 1000000);
#define EVENT(ofs, val) do { if (n < cap && out) { uint64_t e_ = out + (uint64_t)each * n; memset(G2H(e_), 0, each); ST32(e_, (ofs)); ST32(e_ + 4, (val)); ST32(e_ + 8, t); ST32(e_ + 12, seq++); } n++; } while (0)
    if (LD32(d + D_KIND) == 1) {
        uint8_t k[256], *prev = G2H(d + D_PREV);
        keyboard_state(k);
        for (int i = 0; i < 256; i++) if (k[i] != prev[i]) { EVENT((uint32_t)i, k[i]); if (!peek && n <= cap) prev[i] = k[i]; }
    } else if (LD32(d + D_KIND) == 3) {
        uint8_t j[80], *prev = G2H(d + D_PREV);
        joy_state(d, j);
        for (uint32_t o = 0; o < 24; o += 4) if (memcmp(j + o, prev + o, 4)) { uint32_t v; memcpy(&v, j + o, 4); EVENT(o, v); }
        if (memcmp(j + 32, prev + 32, 4)) { uint32_t v; memcpy(&v, j + 32, 4); EVENT(32, v); }
        for (uint32_t i = 0; i < 32; i++) if (j[48 + i] != prev[48 + i]) EVENT(48 + i, j[48 + i]);
        if (!peek && n <= cap) memcpy(prev, j, 80);
    } else {
        int dx, dy, dz, b = buttons(), pb = (int)LD32(d + D_PREVBTN);
        user32_di_mouse(&dx, &dy, &dz);
        if (dx) EVENT(0, (uint32_t)dx);
        if (dy) EVENT(4, (uint32_t)dy);
        if (dz) EVENT(8, (uint32_t)dz);
        for (int i = 0; i < 5; i++) if (((b ^ pb) >> i) & 1) EVENT(12 + (uint32_t)i, (b >> i) & 1 ? 0x80 : 0);
        if (!peek) ST32(d + D_PREVBTN, (uint32_t)b);
    }
#undef EVENT
    if (!peek) ST32(d + D_SEQ, seq);
    if (inout) ST32(inout, n < cap ? n : cap);
    RET(n > cap ? 1 : 0);   /* DI_BUFFEROVERFLOW */
}
static void dev_info(CPU* c) { fill_instance(A2, (int)LD32(DEV(THIS) + D_KIND), (int)LD32(DEV(THIS) + D_PAD)); RET(0); }

/* EnumObjects for a gamepad: the five axes, POV 0 and ten buttons as DIDEVICEOBJECTINSTANCEW (type guid, DIJOYSTATE
   offset, DIDFT type with its instance, name), filtered by the DIDFT_* flags asked for */
static void dev_enum_objects(CPU* c)
{
    uint64_t d = DEV(THIS), cb = A2, ref = A3;
    uint32_t want = (uint32_t)A4 & 0xFF;
    if (LD32(d + D_KIND) != 3 || !cb) { RET(0); return; }
    static const uint8_t axis_guid_b0[5] = { 0xE0, 0xE1, 0xE2, 0xF4, 0xF5 };
    static const char* axis_name[5] = { "X Axis", "Y Axis", "Z Axis", "X Rotation", "Y Rotation" };
    uint8_t guid[16] = { 0xE0, 0x02, 0x6D, 0xA3, 0xF3, 0xC9, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };   /* GUID_XAxis */
    uint64_t o = g_alloc(576);
    if (!o) { RET(0x8007000E); return; }
    for (int i = 0; i < 16; i++) {
        int axis = i < 5, pov = i == 5, btn = i - 6;
        uint32_t type = axis ? 0x2u | ((uint32_t)i << 8) : pov ? 0x10u : 0x4u | ((uint32_t)btn << 8);
        if (want && !(type & want)) continue;
        memset(G2H(o), 0, 576);
        ST32(o, 576);
        guid[0] = axis ? axis_guid_b0[i] : pov ? 0xF2 : 0xF0;
        memcpy(G2H(o + 4), guid, 16);
        ST32(o + 20, axis ? 4u * (uint32_t)i : pov ? 32u : 48u + (uint32_t)btn);
        ST32(o + 24, type);
        ST32(o + 28, axis ? 0x100 : 0);              /* DIDOI_ASPECTPOSITION */
        char name[16];
        if (axis) strcpy(name, axis_name[i]);
        else if (pov) strcpy(name, "Hat Switch");
        else { strcpy(name, "Button 0"); name[7] = (char)('0' + btn); }
        for (int k = 0; name[k]; k++) ST16(o + 32 + 2ull * k, (uint8_t)name[k]);
        /* HID usage: generic desktop X/Y/Z/Rx/Ry and hat switch, or the button page */
        ST16(o + 564, btn >= 0 ? 9 : 1);
        ST16(o + 566, axis ? (uint16_t)(0x30 + i) : pov ? 0x39 : (uint16_t)(btn + 1));
        uint64_t a[2] = { o, ref };
        if (!rt_invoke(c, cb, 2, a)) break;
    }
    g_free(o);
    RET(0);
}
static void dev_enum_none(CPU* c) { RET(0); }
static void dev_unsupported(CPU* c) { RET(0x80004001); }

static void setup(void)
{
    static int done;
    if (done) return;
    done = 1;
    init_keys();
    com_iunknown(&K_DI);
    K_DI.slots[3] = di_create_device; K_DI.slots[4] = di_enum_devices; K_DI.slots[5] = di_status; K_DI.slots[6] = ok; K_DI.slots[7] = ok;
    K_DI.slots[8] = dev_unsupported; K_DI.slots[9] = dev_enum_none; K_DI.slots[10] = dev_unsupported;
    com_iunknown(&K_Dev);
    GuestFn s[32] = { 0, 0, 0, dev_caps, dev_enum_objects, dev_get_prop, dev_set_prop, dev_acquire, dev_unacquire, dev_state, dev_data, ok, ok, ok,
                      dev_unsupported, dev_info, ok, ok, dev_unsupported, dev_enum_none, dev_unsupported, dev_unsupported, dev_unsupported,
                      dev_enum_none, dev_unsupported, ok, dev_unsupported, dev_enum_none, dev_unsupported, dev_unsupported, dev_unsupported, dev_unsupported };
    for (int i = 3; i < 32; i++) K_Dev.slots[i] = s[i];
    /* 32-bit: stack arguments per method, `this` included (stdcall) */
    static const char di_args[] = "31145233465", dev_args[] = "31124331135223423454322421555442";
    for (int i = 0; di_args[i]; i++) K_DI.nargs[i] = (uint8_t)(di_args[i] - '0');
    for (int i = 0; dev_args[i]; i++) K_Dev.nargs[i] = (uint8_t)(dev_args[i] - '0');
}

HLE(DirectInput8Create)
{
    setup();
    uint64_t out = A4;
    if (!out) { RET(0x80070057); return; }
    if (A3 && !iid_eq(A3, IID_IDirectInput8W) && !iid_eq(A3, IID_IDirectInput8A)) { STP(out, 0); RET(0x80004002); return; }
    STP(out, com_new(&K_DI, NULL, 0));
    RET(0);
}
