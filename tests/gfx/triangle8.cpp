// Direct3D 8 smoke test (built 32-bit, like UT2004's D3DDrv): device creation, caps and creation parameters, a managed
// texture filled through LockRect, a vertex and index buffer, a declaration-only vertex shader, and an indexed triangle.
// It also checks what UE2 renderers lean on: state blocks (created, recorded, applied, captured), ZBIAS, texture
// palettes, MultiplyTransform's order, a fixed-function point list drawn from XYZRHW vertices (no sprites), and
// ProcessVertices transforming the triangle into screen space.
// D3D8 has no SDK header on current Windows SDKs, so the few vtables used here are declared directly; the 32-bit
// stdcall calls and vtable indices are the ones this test is meant to check.
#include <windows.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "user32.lib")

#define D8API __stdcall
#define D3D_SDK_VERSION 220
#define D3DDEVTYPE_HAL 1
#define D3DCREATE_SOFTWARE_VERTEXPROCESSING 0x20
#define D3DFMT_A8R8G8B8 21
#define D3DFMT_X8R8G8B8 22
#define D3DFMT_D24S8 75
#define D3DFMT_INDEX16 101
#define D3DSWAPEFFECT_DISCARD 1
#define D3DPOOL_DEFAULT 0
#define D3DPOOL_MANAGED 1
#define D3DCLEAR_TARGET 1
#define D3DCLEAR_ZBUFFER 2
#define D3DPT_TRIANGLELIST 4
#define D3DRS_ZENABLE 7
#define D3DRS_ZWRITEENABLE 14
#define D3DRS_CULLMODE 22
#define D3DRS_LIGHTING 137
#define D3DCULL_NONE 1
#define D3DTS_VIEW 2
#define D3DTS_PROJECTION 3
#define D3DTS_WORLD 256
#define D3DTSS_COLOROP 1
#define D3DTSS_COLORARG1 2
#define D3DTSS_COLORARG2 3
#define D3DTSS_ALPHAOP 4
#define D3DTSS_ADDRESSU 13
#define D3DTSS_ADDRESSV 14
#define D3DTSS_MAGFILTER 16
#define D3DTSS_MINFILTER 17
#define D3DTSS_MIPFILTER 18
#define D3DTSS_ADDRESSW 25
#define D3DTOP_MODULATE 4
#define D3DTOP_DISABLE 1
#define D3DTA_DIFFUSE 0
#define D3DTA_TEXTURE 2
#define D3DTEXF_POINT 1
#define D3DTEXF_LINEAR 2
#define D3DTADDRESS_CLAMP 3
#define D3DVSD_TOKEN_STREAM 1
#define D3DVSD_TOKEN_STREAMDATA 2
#define D3DVSD_MAKETOKENTYPE(t) ((DWORD)(t) << 29)
#define D3DVSD_STREAM(n) (D3DVSD_MAKETOKENTYPE(D3DVSD_TOKEN_STREAM) | (DWORD)(n))
#define D3DVSD_REG(r, t) (D3DVSD_MAKETOKENTYPE(D3DVSD_TOKEN_STREAMDATA) | ((DWORD)(t) << 16) | (DWORD)(r))
#define D3DVSD_END() 0xFFFFFFFFu
#define D3DVSDT_FLOAT2 1
#define D3DVSDT_FLOAT3 2
#define D3DVSDT_D3DCOLOR 4
#define D3DVSDE_POSITION 0
#define D3DVSDE_DIFFUSE 5
#define D3DVSDE_TEXCOORD0 7

typedef struct { void** vtbl; } Obj8;

typedef struct {
    UINT BackBufferWidth, BackBufferHeight;
    DWORD BackBufferFormat, BackBufferCount, MultiSampleType;
    DWORD SwapEffect;
    HWND hDeviceWindow;
    BOOL Windowed, EnableAutoDepthStencil;
    DWORD AutoDepthStencilFormat, Flags;
    UINT FullScreen_RefreshRateInHz, FullScreen_PresentationInterval;
} PP8;

typedef struct {
    UINT AdapterOrdinal;
    DWORD DeviceType;
    HWND hFocusWindow;
    DWORD BehaviorFlags;
} Creation8;

typedef struct {
    DWORD Format, Type, Usage, Pool, Size, MultiSampleType;
    UINT Width, Height;
} SurfaceDesc8;

typedef struct { DWORD Format, Type, Usage, Pool, Size, FVF; } VBDesc8;
typedef struct { INT Pitch; void* pBits; } LockedRect8;
typedef struct { DWORD X, Y, Width, Height; float MinZ, MaxZ; } Viewport8;
typedef struct { float m[4][4]; } Matrix8;

typedef HRESULT (D8API *PFN_CREATE_DEVICE)(Obj8*, UINT, DWORD, HWND, DWORD, PP8*, Obj8**);
typedef HRESULT (D8API *PFN_GET_CAPS)(Obj8*, DWORD*);
typedef HRESULT (D8API *PFN_GET_CREATION)(Obj8*, Creation8*);
typedef HRESULT (D8API *PFN_CREATE_TEXTURE)(Obj8*, UINT, UINT, UINT, DWORD, DWORD, DWORD, Obj8**);
typedef HRESULT (D8API *PFN_LEVEL_DESC)(Obj8*, UINT, SurfaceDesc8*);
typedef HRESULT (D8API *PFN_LOCK_RECT)(Obj8*, UINT, LockedRect8*, const RECT*, DWORD);
typedef HRESULT (D8API *PFN_UNLOCK_RECT)(Obj8*, UINT);
typedef HRESULT (D8API *PFN_CREATE_VB)(Obj8*, UINT, DWORD, DWORD, DWORD, Obj8**);
typedef HRESULT (D8API *PFN_BUFFER_LOCK)(Obj8*, UINT, UINT, void**, DWORD);
typedef HRESULT (D8API *PFN_BUFFER_UNLOCK)(Obj8*);
typedef HRESULT (D8API *PFN_BUFFER_DESC)(Obj8*, VBDesc8*);
typedef HRESULT (D8API *PFN_CREATE_IB)(Obj8*, UINT, DWORD, DWORD, DWORD, Obj8**);
typedef HRESULT (D8API *PFN_CREATE_VS)(Obj8*, const DWORD*, const DWORD*, DWORD*, DWORD);
typedef HRESULT (D8API *PFN_SET_VS)(Obj8*, DWORD);
typedef HRESULT (D8API *PFN_GET_VS)(Obj8*, DWORD*);
typedef HRESULT (D8API *PFN_GET_VS_DECL)(Obj8*, DWORD, void*, DWORD*);
typedef HRESULT (D8API *PFN_DELETE_VS)(Obj8*, DWORD);
typedef HRESULT (D8API *PFN_SET_STREAM)(Obj8*, UINT, Obj8*, UINT);
typedef HRESULT (D8API *PFN_SET_INDICES)(Obj8*, Obj8*, UINT);
typedef HRESULT (D8API *PFN_GET_INDICES)(Obj8*, Obj8**, UINT*);
typedef HRESULT (D8API *PFN_SET_TEXTURE)(Obj8*, DWORD, Obj8*);
typedef HRESULT (D8API *PFN_SET_TSS)(Obj8*, DWORD, DWORD, DWORD);
typedef HRESULT (D8API *PFN_SET_RS)(Obj8*, DWORD, DWORD);
typedef HRESULT (D8API *PFN_SET_TRANSFORM)(Obj8*, DWORD, const Matrix8*);
typedef HRESULT (D8API *PFN_SET_VIEWPORT)(Obj8*, const Viewport8*);
typedef HRESULT (D8API *PFN_CLEAR)(Obj8*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (D8API *PFN_BEGIN_END)(Obj8*);
typedef HRESULT (D8API *PFN_DRAW_INDEXED)(Obj8*, DWORD, UINT, UINT, UINT, UINT);
typedef HRESULT (D8API *PFN_GET_RS)(Obj8*, DWORD, DWORD*);
typedef HRESULT (D8API *PFN_GET_TRANSFORM)(Obj8*, DWORD, Matrix8*);
typedef HRESULT (D8API *PFN_MULT_TRANSFORM)(Obj8*, DWORD, const Matrix8*);
typedef HRESULT (D8API *PFN_SB_TOKEN_OUT)(Obj8*, DWORD*);
typedef HRESULT (D8API *PFN_SB_TOKEN)(Obj8*, DWORD);
typedef HRESULT (D8API *PFN_SB_CREATE)(Obj8*, DWORD, DWORD*);
typedef HRESULT (D8API *PFN_PALETTE)(Obj8*, UINT, PALETTEENTRY*);
typedef HRESULT (D8API *PFN_PALETTE_NUM)(Obj8*, UINT);
typedef HRESULT (D8API *PFN_GET_PALETTE_NUM)(Obj8*, UINT*);
typedef HRESULT (D8API *PFN_DRAW_UP)(Obj8*, DWORD, UINT, const void*, UINT);
typedef HRESULT (D8API *PFN_PROCESS)(Obj8*, UINT, UINT, UINT, Obj8*, DWORD);
typedef HRESULT (D8API *PFN_PRESENT)(Obj8*, const RECT*, const RECT*, HWND, const void*);
typedef ULONG (D8API *PFN_RELEASE)(Obj8*);
typedef Obj8* (D8API *PFN_CREATE8)(UINT);

struct Vertex8 { float x, y, z; DWORD color; float u, v; };

static HRESULT create_device(Obj8* d3d, HWND w, PP8* pp, Obj8** out)
{
    return ((PFN_CREATE_DEVICE)d3d->vtbl[15])(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, pp, out);
}
static HRESULT get_caps(Obj8* dev, DWORD* caps) { return ((PFN_GET_CAPS)dev->vtbl[7])(dev, caps); }
static HRESULT get_creation(Obj8* dev, Creation8* cp) { return ((PFN_GET_CREATION)dev->vtbl[9])(dev, cp); }
static HRESULT create_texture(Obj8* dev, Obj8** out)
{
    return ((PFN_CREATE_TEXTURE)dev->vtbl[20])(dev, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, out);
}
static HRESULT level_desc(Obj8* tex, SurfaceDesc8* d) { return ((PFN_LEVEL_DESC)tex->vtbl[14])(tex, 0, d); }
static HRESULT lock_rect(Obj8* tex, LockedRect8* lr) { return ((PFN_LOCK_RECT)tex->vtbl[16])(tex, 0, lr, NULL, 0); }
static HRESULT unlock_rect(Obj8* tex) { return ((PFN_UNLOCK_RECT)tex->vtbl[17])(tex, 0); }
static HRESULT create_vb(Obj8* dev, Obj8** out)
{
    return ((PFN_CREATE_VB)dev->vtbl[23])(dev, 3 * sizeof(Vertex8), 0x8 /* WRITEONLY */, 0, D3DPOOL_MANAGED, out);
}
static HRESULT buf_lock(Obj8* b, UINT size, void** p) { return ((PFN_BUFFER_LOCK)b->vtbl[11])(b, 0, size, p, 0); }
static HRESULT buf_unlock(Obj8* b) { return ((PFN_BUFFER_UNLOCK)b->vtbl[12])(b); }
static HRESULT buf_desc(Obj8* b, VBDesc8* d) { return ((PFN_BUFFER_DESC)b->vtbl[13])(b, d); }
static HRESULT create_ib(Obj8* dev, Obj8** out)
{
    return ((PFN_CREATE_IB)dev->vtbl[24])(dev, 3 * sizeof(WORD), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, out);
}
static HRESULT create_vs(Obj8* dev, const DWORD* decl, DWORD* out)
{
    return ((PFN_CREATE_VS)dev->vtbl[75])(dev, decl, NULL, out, 0);
}
static HRESULT set_vs(Obj8* dev, DWORD h) { return ((PFN_SET_VS)dev->vtbl[76])(dev, h); }
static HRESULT get_vs(Obj8* dev, DWORD* h) { return ((PFN_GET_VS)dev->vtbl[77])(dev, h); }
static HRESULT get_vs_decl(Obj8* dev, DWORD h, void* p, DWORD* n) { return ((PFN_GET_VS_DECL)dev->vtbl[81])(dev, h, p, n); }
static HRESULT delete_vs(Obj8* dev, DWORD h) { return ((PFN_DELETE_VS)dev->vtbl[78])(dev, h); }
static HRESULT set_stream(Obj8* dev, Obj8* vb) { return ((PFN_SET_STREAM)dev->vtbl[83])(dev, 0, vb, sizeof(Vertex8)); }
static HRESULT set_indices(Obj8* dev, Obj8* ib, UINT base) { return ((PFN_SET_INDICES)dev->vtbl[85])(dev, ib, base); }
static HRESULT get_indices(Obj8* dev, Obj8** ib, UINT* base) { return ((PFN_GET_INDICES)dev->vtbl[86])(dev, ib, base); }
static HRESULT set_texture(Obj8* dev, Obj8* t) { return ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 0, t); }
static HRESULT set_tss(Obj8* dev, DWORD type, DWORD value) { return ((PFN_SET_TSS)dev->vtbl[63])(dev, 0, type, value); }
static HRESULT set_rs(Obj8* dev, DWORD state, DWORD value) { return ((PFN_SET_RS)dev->vtbl[50])(dev, state, value); }
static HRESULT set_transform(Obj8* dev, DWORD state, const Matrix8* m) { return ((PFN_SET_TRANSFORM)dev->vtbl[37])(dev, state, m); }
static HRESULT set_viewport(Obj8* dev, const Viewport8* vp) { return ((PFN_SET_VIEWPORT)dev->vtbl[40])(dev, vp); }
static HRESULT clear(Obj8* dev) { return ((PFN_CLEAR)dev->vtbl[36])(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF0D194C, 1.0f, 0); }
static HRESULT begin_scene(Obj8* dev) { return ((PFN_BEGIN_END)dev->vtbl[34])(dev); }
static HRESULT end_scene(Obj8* dev) { return ((PFN_BEGIN_END)dev->vtbl[35])(dev); }
static HRESULT draw_indexed(Obj8* dev) { return ((PFN_DRAW_INDEXED)dev->vtbl[71])(dev, D3DPT_TRIANGLELIST, 0, 3, 0, 1); }
static HRESULT present(Obj8* dev) { return ((PFN_PRESENT)dev->vtbl[15])(dev, NULL, NULL, NULL, NULL); }
static ULONG release(Obj8* o) { return ((PFN_RELEASE)o->vtbl[2])(o); }
static DWORD get_rs(Obj8* dev, DWORD state) { DWORD v = 0xDEAD; ((PFN_GET_RS)dev->vtbl[51])(dev, state, &v); return v; }
static HRESULT get_transform(Obj8* dev, DWORD state, Matrix8* m) { return ((PFN_GET_TRANSFORM)dev->vtbl[38])(dev, state, m); }
static HRESULT mult_transform(Obj8* dev, DWORD state, const Matrix8* m) { return ((PFN_MULT_TRANSFORM)dev->vtbl[39])(dev, state, m); }
static HRESULT begin_sb(Obj8* dev) { return ((PFN_BEGIN_END)dev->vtbl[52])(dev); }
static HRESULT end_sb(Obj8* dev, DWORD* t) { return ((PFN_SB_TOKEN_OUT)dev->vtbl[53])(dev, t); }
static HRESULT apply_sb(Obj8* dev, DWORD t) { return ((PFN_SB_TOKEN)dev->vtbl[54])(dev, t); }
static HRESULT capture_sb(Obj8* dev, DWORD t) { return ((PFN_SB_TOKEN)dev->vtbl[55])(dev, t); }
static HRESULT delete_sb(Obj8* dev, DWORD t) { return ((PFN_SB_TOKEN)dev->vtbl[56])(dev, t); }
static HRESULT create_sb(Obj8* dev, DWORD type, DWORD* t) { return ((PFN_SB_CREATE)dev->vtbl[57])(dev, type, t); }
static HRESULT set_palette(Obj8* dev, UINT n, PALETTEENTRY* p) { return ((PFN_PALETTE)dev->vtbl[66])(dev, n, p); }
static HRESULT get_palette(Obj8* dev, UINT n, PALETTEENTRY* p) { return ((PFN_PALETTE)dev->vtbl[67])(dev, n, p); }
static HRESULT set_palette_num(Obj8* dev, UINT n) { return ((PFN_PALETTE_NUM)dev->vtbl[68])(dev, n); }
static HRESULT get_palette_num(Obj8* dev, UINT* n) { return ((PFN_GET_PALETTE_NUM)dev->vtbl[69])(dev, n); }
static HRESULT draw_up(Obj8* dev, DWORD type, UINT n, const void* p, UINT stride) { return ((PFN_DRAW_UP)dev->vtbl[72])(dev, type, n, p, stride); }
static DWORD fbits(float f) { DWORD u; memcpy(&u, &f, 4); return u; }
static HRESULT process_vertices(Obj8* dev, UINT n, Obj8* dst) { return ((PFN_PROCESS)dev->vtbl[74])(dev, 0, 0, n, dst, 0); }

#define D3DRS_ZBIAS 47
#define D3DRS_FOGENABLE 28
#define D3DRS_POINTSIZE 154
#define D3DRS_POINTSPRITEENABLE 156
#define D3DSBT_ALL 1
#define D3DSBT_PIXELSTATE 2
#define D3DPT_POINTLIST 1
#define D3DFVF_XYZRHW 0x4
#define D3DFVF_DIFFUSE 0x40

/* the UE2-facing pieces: state blocks, ZBIAS, palettes and MultiplyTransform, printed so they compare with real D3D8 */
static void state_checks(Obj8* dev)
{
    set_rs(dev, D3DRS_FOGENABLE, 0);
    DWORD all = 0;
    HRESULT hr = create_sb(dev, D3DSBT_ALL, &all);
    set_rs(dev, D3DRS_FOGENABLE, 1);
    apply_sb(dev, all);
    printf("stateblock all %s fog %u\n", SUCCEEDED(hr) && all ? "ok" : "failed", get_rs(dev, D3DRS_FOGENABLE));
    set_rs(dev, D3DRS_FOGENABLE, 1);
    capture_sb(dev, all);
    set_rs(dev, D3DRS_FOGENABLE, 0);
    apply_sb(dev, all);
    printf("stateblock captured fog %u\n", get_rs(dev, D3DRS_FOGENABLE));
    set_rs(dev, D3DRS_FOGENABLE, 0);
    delete_sb(dev, all);

    /* recorded: the Set calls go into the block, not the device */
    DWORD recd = 0;
    begin_sb(dev);
    set_rs(dev, D3DRS_LIGHTING, 1);
    set_rs(dev, D3DRS_ZBIAS, 3);
    hr = end_sb(dev, &recd);
    printf("stateblock recorded %s lighting %u zbias %u\n", SUCCEEDED(hr) && recd ? "ok" : "failed", get_rs(dev, D3DRS_LIGHTING), get_rs(dev, D3DRS_ZBIAS));
    set_rs(dev, D3DRS_FOGENABLE, 1);
    apply_sb(dev, recd);
    printf("stateblock applied lighting %u zbias %u fog %u\n", get_rs(dev, D3DRS_LIGHTING), get_rs(dev, D3DRS_ZBIAS), get_rs(dev, D3DRS_FOGENABLE));
    delete_sb(dev, recd);
    set_rs(dev, D3DRS_FOGENABLE, 0);
    set_rs(dev, D3DRS_LIGHTING, 0);
    set_rs(dev, D3DRS_ZBIAS, 0);

    /* a pixel-state block holds pixel states such as ZWRITEENABLE but not LIGHTING */
    DWORD pix = 0;
    create_sb(dev, D3DSBT_PIXELSTATE, &pix);
    set_rs(dev, D3DRS_ZWRITEENABLE, 0);
    set_rs(dev, D3DRS_LIGHTING, 1);
    apply_sb(dev, pix);
    printf("stateblock pixel zwrite %u lighting %u\n", get_rs(dev, D3DRS_ZWRITEENABLE), get_rs(dev, D3DRS_LIGHTING));
    delete_sb(dev, pix);
    set_rs(dev, D3DRS_ZWRITEENABLE, 1);
    set_rs(dev, D3DRS_LIGHTING, 0);

    PALETTEENTRY pal[256];
    for (int i = 0; i < 256; i++) { pal[i].peRed = (BYTE)i; pal[i].peGreen = (BYTE)(255 - i); pal[i].peBlue = 7; pal[i].peFlags = 0xFF; }
    hr = set_palette(dev, 3, pal);
    PALETTEENTRY back[256] = {};
    get_palette(dev, 3, back);
    set_palette_num(dev, 3);
    UINT cur = 99;
    get_palette_num(dev, &cur);
    printf("palette %s entry 5 %u,%u,%u current %u\n", SUCCEEDED(hr) ? "ok" : "failed", back[5].peRed, back[5].peGreen, back[5].peBlue, cur);
    set_palette_num(dev, 0);

    /* MultiplyTransform is pMatrix times the current matrix */
    Matrix8 t = {}, sc = {}, got = {};
    t.m[0][0] = t.m[1][1] = t.m[2][2] = t.m[3][3] = 1.0f;
    t.m[3][0] = 2.0f;
    sc.m[0][0] = 3.0f; sc.m[1][1] = sc.m[2][2] = sc.m[3][3] = 1.0f;
    set_transform(dev, D3DTS_WORLD, &t);
    mult_transform(dev, D3DTS_WORLD, &sc);
    get_transform(dev, D3DTS_WORLD, &got);
    printf("multiply transform m00 %.1f m30 %.1f\n", got.m[0][0], got.m[3][0]);
}

/* IDirect3DSurface8 has no resource methods: GetDesc and LockRect are slots 8 and 9 (UE2's D3DDrv clears its render
   target through them) */
typedef struct { DWORD Format, Type, Usage, Pool; UINT Size; DWORD MultiSampleType; UINT Width, Height; } SurfDesc8;
typedef HRESULT (D8API *PFN_GET_DESC8)(Obj8*, SurfDesc8*);
static void surface_check(Obj8* dev)
{
    Obj8* rt = NULL;
    HRESULT hr = ((PFN_SB_TOKEN_OUT)dev->vtbl[32])(dev, (DWORD*)&rt);
    if (FAILED(hr) || !rt) { printf("render target failed %08lx\n", (unsigned long)hr); return; }
    SurfDesc8 d = {};
    hr = ((PFN_GET_DESC8)rt->vtbl[8])(rt, &d);
    printf("render target desc %s: %ux%u format %lu usage %lu\n", SUCCEEDED(hr) ? "ok" : "failed", d.Width, d.Height, (unsigned long)d.Format, (unsigned long)d.Usage);
    typedef HRESULT (D8API *PFN_SURF_LOCK)(Obj8*, LockedRect8*, const RECT*, DWORD);
    LockedRect8 lr = {};
    hr = ((PFN_SURF_LOCK)rt->vtbl[9])(rt, &lr, NULL, 0x10 /* READONLY */);
    printf("render target lock %s\n", SUCCEEDED(hr) && lr.pBits && lr.Pitch >= 640 * 4 ? "ok" : "failed");
    if (SUCCEEDED(hr)) ((PFN_RELEASE)rt->vtbl[10])(rt);   /* UnlockRect(): this only */
    release(rt);
}

/* a 40-pixel yellow point at (560, 60), drawn from an XYZRHW vertex without point sprites */
struct PointVertex8 { float x, y, z, rhw; DWORD color; };

/* the triangle's three vertices through ProcessVertices into an XYZRHW | DIFFUSE buffer (identity matrices, a
   640x360 viewport, lighting off: v0 lands at 320, 36). Current Windows' d3d8.dll refuses ProcessVertices with
   D3DERR_INVALIDCALL whatever the buffers, so there is no reference output: the line goes to stderr, outside the
   comparison, for the native and web runs to show */
static void process_check(Obj8* dev, const Vertex8* verts)
{
    /* a readable source: software vertex processing cannot read the WRITEONLY buffer the triangle was drawn from */
    Obj8* vb = NULL;
    if (FAILED(((PFN_CREATE_VB)dev->vtbl[23])(dev, 3 * sizeof(Vertex8), 0x10 /* SOFTWAREPROCESSING */, 0, D3DPOOL_MANAGED, &vb)) || !vb) {
        fprintf(stderr, "process source failed\n");
        return;
    }
    void* sp = NULL;
    if (SUCCEEDED(buf_lock(vb, 3 * sizeof(Vertex8), &sp))) { memcpy(sp, verts, 3 * sizeof(Vertex8)); buf_unlock(vb); }
    Obj8* dst = NULL;
    HRESULT hr = ((PFN_CREATE_VB)dev->vtbl[23])(dev, 3 * sizeof(PointVertex8), 0x10 /* SOFTWAREPROCESSING */, 0x4 | 0x40, 2 /* SYSTEMMEM */, &dst);
    if (FAILED(hr) || !dst) { fprintf(stderr, "process buffer failed %08lx\n", (unsigned long)hr); release(vb); return; }
    set_vs(dev, 0x2 | 0x40 | 0x100);     /* D3D8 processes FVF sources only: XYZ | DIFFUSE | TEX1, as Vertex8 lays them out */
    set_stream(dev, vb);
    set_rs(dev, D3DRS_LIGHTING, 0);
    hr = process_vertices(dev, 3, dst);
    PointVertex8* p = NULL;
    if (SUCCEEDED(hr) && SUCCEEDED(buf_lock(dst, 3 * sizeof(PointVertex8), (void**)&p)) && p) {
        fprintf(stderr, "process ok v0 %.1f %.1f %.2f %.2f %08lx v1 %.1f %.1f %08lx\n", p[0].x, p[0].y, p[0].z, p[0].rhw, (unsigned long)p[0].color,
               p[1].x, p[1].y, (unsigned long)p[1].color);
        buf_unlock(dst);
    } else {
        fprintf(stderr, "process failed %08lx\n", (unsigned long)hr);
    }
    release(dst);
    release(vb);
}
static HRESULT draw_point(Obj8* dev)
{
    PointVertex8 p = { 560.0f, 60.0f, 0.5f, 1.0f, 0xFFFFFF00 };
    set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    set_texture(dev, NULL);
    set_tss(dev, D3DTSS_COLOROP, 3 /* SELECTARG2 */);
    set_rs(dev, D3DRS_POINTSPRITEENABLE, 0);
    set_rs(dev, D3DRS_POINTSIZE, fbits(40.0f));
    return draw_up(dev, D3DPT_POINTLIST, 1, &p, sizeof p);
}

/* a lit point: a 40-pixel point at (80, 60) from an XYZ | NORMAL vertex (identity matrices), a red material and one
   white directional light shining straight at its normal, so it comes out red */
struct LitVertex8 { float x, y, z, nx, ny, nz; };
typedef HRESULT (D8API *PFN_SET_PTR)(Obj8*, const void*);
typedef HRESULT (D8API *PFN_SET_LIGHT)(Obj8*, DWORD, const void*);
typedef HRESULT (D8API *PFN_LIGHT_ENABLE)(Obj8*, DWORD, BOOL);
static HRESULT draw_lit_point(Obj8* dev)
{
    float mat[17] = { 1, 0, 0, 1 };                  /* diffuse red; ambient, specular, emissive zero */
    ((PFN_SET_PTR)dev->vtbl[42])(dev, mat);
    DWORD light[26] = { 3 /* DIRECTIONAL */ };
    float* lf = (float*)light;
    lf[1] = lf[2] = lf[3] = lf[4] = 1.0f;            /* diffuse white */
    lf[18] = 1.0f;                                   /* direction +z */
    lf[19] = 1000.0f;                                /* range */
    ((PFN_SET_LIGHT)dev->vtbl[44])(dev, 0, light);
    ((PFN_LIGHT_ENABLE)dev->vtbl[46])(dev, 0, TRUE);
    set_rs(dev, D3DRS_LIGHTING, 1);
    set_vs(dev, 0x2 | 0x10);                         /* XYZ | NORMAL */
    LitVertex8 v = { -0.75f, 2.0f / 3.0f, 0.5f, 0.0f, 0.0f, -1.0f };
    HRESULT hr = draw_up(dev, D3DPT_POINTLIST, 1, &v, sizeof v);
    set_rs(dev, D3DRS_LIGHTING, 0);
    return hr;
}

/* a programmable vertex shader (vs.1.1) over two streams: positions in stream 0, colours in stream 1, and a constant
   the declaration loads. D3D8 bytecode has no dcl instructions (the declaration binds v0 and v5), so the colour only
   comes out right when the declaration reaches the shader: red from the stream plus blue from c4, magenta at (80, 306) */
typedef HRESULT (D8API *PFN_DRAW)(Obj8*, DWORD, UINT, UINT);
static HRESULT draw_vs_program(Obj8* dev)
{
    float pos[18] = { -0.9f, -0.5f, 0.5f, -0.6f, -0.5f, 0.5f, -0.9f, -0.9f, 0.5f,
                      -0.6f, -0.5f, 0.5f, -0.6f, -0.9f, 0.5f, -0.9f, -0.9f, 0.5f };
    DWORD col[6] = { 0xFFFF0000, 0xFFFF0000, 0xFFFF0000, 0xFFFF0000, 0xFFFF0000, 0xFFFF0000 };
    Obj8* vb[2] = {};
    HRESULT hr = ((PFN_CREATE_VB)dev->vtbl[23])(dev, sizeof pos, 0, 0, D3DPOOL_MANAGED, &vb[0]);
    if (SUCCEEDED(hr)) hr = ((PFN_CREATE_VB)dev->vtbl[23])(dev, sizeof col, 0, 0, D3DPOOL_MANAGED, &vb[1]);
    if (FAILED(hr)) { if (vb[0]) release(vb[0]); return hr; }
    void* p = NULL;
    if (SUCCEEDED(buf_lock(vb[0], sizeof pos, &p))) { memcpy(p, pos, sizeof pos); buf_unlock(vb[0]); }
    if (SUCCEEDED(buf_lock(vb[1], sizeof col, &p))) { memcpy(p, col, sizeof col); buf_unlock(vb[1]); }
    DWORD decl[] = {
        D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
        D3DVSD_STREAM(1), D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
        (4u << 29) | (1u << 25) | 4u, fbits(0.0f), fbits(0.0f), fbits(1.0f), fbits(0.0f),   /* D3DVSD_CONST(4, 1) */
        D3DVSD_END(),
    };
    const DWORD code[] = {
        0xFFFE0101,                                  /* vs.1.1 */
        0x00000001, 0xC00F0000, 0x90E40000,          /* mov oPos, v0 */
        0x00000002, 0xD00F0000, 0x90E40005, 0xA0E40004,  /* add oD0, v5, c4 */
        0x0000FFFF,
    };
    DWORD h = 0;
    hr = ((PFN_CREATE_VS)dev->vtbl[75])(dev, decl, code, &h, 0);
    printf("vertex shader program %s\n", SUCCEEDED(hr) && h ? "ok" : "failed");
    if (SUCCEEDED(hr) && h) {
        set_vs(dev, h);
        set_texture(dev, NULL);
        set_tss(dev, D3DTSS_COLOROP, 3 /* SELECTARG2 */);
        set_tss(dev, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        ((PFN_SET_STREAM)dev->vtbl[83])(dev, 0, vb[0], 12);
        ((PFN_SET_STREAM)dev->vtbl[83])(dev, 1, vb[1], 4);
        hr = ((PFN_DRAW)dev->vtbl[70])(dev, D3DPT_TRIANGLELIST, 0, 2);
        ((PFN_SET_STREAM)dev->vtbl[83])(dev, 1, NULL, 0);
        set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        delete_vs(dev, h);
    }
    release(vb[1]);
    release(vb[0]);
    return hr;
}

/* pixel shaders 1.1 and 1.4 after the fixed-function vertex stage: the white texture times the green vertex colour
   plus blue from a constant set through SetPixelShaderConstant, so both quads come out cyan, at (200, 310) and
   (320, 310). D3D8 has no other kind of pixel shader */
typedef HRESULT (D8API *PFN_CREATE_PS)(Obj8*, const DWORD*, DWORD*);
typedef HRESULT (D8API *PFN_SET_PS)(Obj8*, DWORD);
typedef HRESULT (D8API *PFN_SET_PSC)(Obj8*, DWORD, const void*, DWORD);
struct PsVertex8 { float x, y, z, rhw; DWORD c; float u, v; };
static HRESULT draw_ps_programs(Obj8* dev, Obj8* tex)
{
    const DWORD ps11[] = {
        0xFFFF0101,                                          /* ps.1.1 */
        0x00000042, 0xB00F0000,                              /* tex t0 */
        0x00000005, 0x800F0000, 0xB0E40000, 0x90E40000,      /* mul r0, t0, v0 */
        0x00000002, 0x800F0000, 0x80E40000, 0xA0E40001,      /* add r0, r0, c1 */
        0x0000FFFF,
    };
    const DWORD ps14[] = {
        0xFFFF0104,                                          /* ps.1.4 */
        0x00000042, 0x800F0000, 0xB0E40000,                  /* texld r0, t0 */
        0x00000005, 0x800F0000, 0x80E40000, 0x90E40000,      /* mul r0, r0, v0 */
        0x00000002, 0x800F0000, 0x80E40000, 0xA0E40001,      /* add r0, r0, c1 */
        0x0000FFFF,
    };
    const DWORD* code[2] = { ps11, ps14 };
    const float blue[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
    HRESULT result = S_OK;
    for (int k = 0; k < 2; k++) {
        DWORD h = 0;
        HRESULT hr = ((PFN_CREATE_PS)dev->vtbl[87])(dev, code[k], &h);
        printf("pixel shader 1.%d %s\n", k ? 4 : 1, SUCCEEDED(hr) && h ? "ok" : "failed");
        if (FAILED(hr) || !h) { result = hr; continue; }
        float x0 = k ? 300.0f : 180.0f, x1 = x0 + 40.0f, y0 = 290.0f, y1 = 330.0f;
        PsVertex8 q[6] = {
            { x0, y0, 0.5f, 1.0f, 0xFF00FF00, 0, 0 }, { x1, y0, 0.5f, 1.0f, 0xFF00FF00, 1, 0 }, { x0, y1, 0.5f, 1.0f, 0xFF00FF00, 0, 1 },
            { x1, y0, 0.5f, 1.0f, 0xFF00FF00, 1, 0 }, { x1, y1, 0.5f, 1.0f, 0xFF00FF00, 1, 1 }, { x0, y1, 0.5f, 1.0f, 0xFF00FF00, 0, 1 },
        };
        set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x100 /* TEX1 */);
        set_texture(dev, tex);
        ((PFN_SET_PS)dev->vtbl[88])(dev, h);
        ((PFN_SET_PSC)dev->vtbl[91])(dev, 1, blue, 1);
        hr = draw_up(dev, D3DPT_TRIANGLELIST, 2, q, sizeof(PsVertex8));
        if (FAILED(hr)) result = hr;
        ((PFN_SET_PS)dev->vtbl[88])(dev, 0);
        ((PFN_DELETE_VS)dev->vtbl[90])(dev, h);   /* DeletePixelShader has the same shape */
    }
    set_texture(dev, NULL);
    return result;
}

/* bump mapping: texbeml (ps.1.1) scales stage 1's white texture by t0.b * LSCALE (0.5) + LOFFSET (0), grey at
   (440, 310); bem (ps.1.4) moves the coordinates (0, 0) by stage 0's matrix (1, 0 / 0, 2) times (0.5, 0.25), so r0 is
   (0.5, 0.5, 0, 1) at (560, 310) */
struct BumpVertex8 { float x, y, z, rhw; DWORD c; float u0, v0, u1, v1; };
static HRESULT draw_bump(Obj8* dev, Obj8* tex)
{
    const DWORD beml[] = {
        0xFFFF0101,
        0x00000042, 0xB00F0000,                              /* tex t0 */
        0x00000044, 0xB00F0001, 0xB0E40000,                  /* texbeml t1, t0 */
        0x00000001, 0x800F0000, 0xB0E40001,                  /* mov r0, t1 */
        0x0000FFFF,
    };
    const DWORD bem[] = {
        0xFFFF0104,
        0x00000051, 0xA00F0003, fbits(0.0f), fbits(0.0f), fbits(0.0f), fbits(1.0f),     /* def c3, 0, 0, 0, 1 */
        0x00000051, 0xA00F0002, fbits(0.5f), fbits(0.25f), fbits(0.0f), fbits(0.0f),    /* def c2, 0.5, 0.25, 0, 0 */
        0x00000040, 0x80070001, 0xB0E40000,                  /* texcrd r1.rgb, t0 */
        0x00000040, 0x80070002, 0xB0E40001,                  /* texcrd r2.rgb, t1: (0.5, 0.25) on the bem quad */
        0x00000059, 0x80030000, 0x80E40001, 0x80E40002,      /* bem r0.rg, r1, r2 (first phase only) */
        0x0000FFFD,                                          /* phase */
        0x00000001, 0x80080000, 0xA0E40003,                  /* mov r0.a, c3 */
        0x00000001, 0x80040000, 0xA0E40003,                  /* mov r0.b, c3 */
        0x0000FFFF,
    };
    typedef HRESULT (D8API *PFN_TSS)(Obj8*, DWORD, DWORD, DWORD);
    PFN_TSS tss = (PFN_TSS)dev->vtbl[63];
    tss(dev, 1, 22, fbits(0.5f));                            /* stage 1 BUMPENVLSCALE */
    tss(dev, 1, 23, fbits(0.0f));                            /* BUMPENVLOFFSET */
    tss(dev, 0, 7, fbits(1.0f)); tss(dev, 0, 8, fbits(0.0f)); /* stage 0 BUMPENVMAT00, 01 */
    tss(dev, 0, 9, fbits(0.0f)); tss(dev, 0, 10, fbits(2.0f)); /* BUMPENVMAT10, 11 */
    const DWORD* code[2] = { beml, bem };
    HRESULT result = S_OK;
    for (int k = 0; k < 2; k++) {
        DWORD h = 0;
        HRESULT hr = ((PFN_CREATE_PS)dev->vtbl[87])(dev, code[k], &h);
        printf("bump shader %s %s\n", k ? "bem" : "texbeml", SUCCEEDED(hr) && h ? "ok" : "failed");
        if (FAILED(hr)) fprintf(stderr, "bump shader %d: %08lx\n", k, (unsigned long)hr);
        if (FAILED(hr) || !h) { result = hr; continue; }
        float x0 = k ? 540.0f : 420.0f, x1 = x0 + 40.0f, y0 = 290.0f, y1 = 330.0f;
        float u1 = k ? 0.5f : 0.0f, v1 = k ? 0.25f : 0.0f;
        BumpVertex8 q[6] = {
            { x0, y0, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 }, { x1, y0, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 }, { x0, y1, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 },
            { x1, y0, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 }, { x1, y1, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 }, { x0, y1, 0.5f, 1.0f, 0xFFFFFFFF, 0, 0, u1, v1 },
        };
        set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x200 /* TEX2 */);
        set_texture(dev, tex);
        ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 1, tex);
        ((PFN_SET_PS)dev->vtbl[88])(dev, h);
        hr = draw_up(dev, D3DPT_TRIANGLELIST, 2, q, sizeof(BumpVertex8));
        if (FAILED(hr)) result = hr;
        ((PFN_SET_PS)dev->vtbl[88])(dev, 0);
        ((PFN_DELETE_VS)dev->vtbl[90])(dev, h);
    }
    ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 1, NULL);
    set_texture(dev, NULL);
    return result;
}

/* the fixed-function transform with real matrices (the other draws use identities): a blue quad 0.1 wide around
   (0.05, 0, 1), world = a 90-degree turn about z then (0.6, 0.9, 0), view = (0, 0, 1) further away, projection
   w = z. Row vectors, as in D3D: the centre goes to (0.6, 0.95, 1), then (0.6, 0.95, 2), then ndc (0.3, 0.475),
   pixel (416, 95) */
struct XfVertex8 { float x, y, z; DWORD c; };
static HRESULT draw_transformed(Obj8* dev)
{
    Matrix8 world = {}, view = {}, proj = {}, ident = {};
    world.m[0][1] = 1.0f; world.m[1][0] = -1.0f; world.m[2][2] = 1.0f; world.m[3][0] = 0.6f; world.m[3][1] = 0.9f; world.m[3][3] = 1.0f;
    view.m[0][0] = view.m[1][1] = view.m[2][2] = view.m[3][3] = 1.0f; view.m[3][2] = 1.0f;
    proj.m[0][0] = proj.m[1][1] = 1.0f; proj.m[2][2] = 0.5f; proj.m[2][3] = 1.0f;
    ident.m[0][0] = ident.m[1][1] = ident.m[2][2] = ident.m[3][3] = 1.0f;
    const DWORD blue = 0xFF0000FF;
    XfVertex8 q[6] = {
        { 0.0f, -0.05f, 1.0f, blue }, { 0.1f, -0.05f, 1.0f, blue }, { 0.0f, 0.05f, 1.0f, blue },
        { 0.1f, -0.05f, 1.0f, blue }, { 0.1f, 0.05f, 1.0f, blue }, { 0.0f, 0.05f, 1.0f, blue },
    };
    set_transform(dev, D3DTS_WORLD, &world);
    set_transform(dev, D3DTS_VIEW, &view);
    set_transform(dev, D3DTS_PROJECTION, &proj);
    set_vs(dev, 0x2 | D3DFVF_DIFFUSE);
    set_texture(dev, NULL);
    set_tss(dev, D3DTSS_COLOROP, 3 /* SELECTARG2 */);
    set_tss(dev, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    HRESULT hr = draw_up(dev, D3DPT_TRIANGLELIST, 2, q, sizeof(XfVertex8));
    set_transform(dev, D3DTS_WORLD, &ident);
    set_transform(dev, D3DTS_VIEW, &ident);
    set_transform(dev, D3DTS_PROJECTION, &ident);
    return hr;
}

/* texture alpha through the stages: a red quad at (80, 200) whose alpha is MODULATE(texture, diffuse) of a fully
   transparent texture, alpha-blended, so the clear colour stays (UE2 draws its fonts this way) */
static HRESULT draw_alpha_modulate(Obj8* dev)
{
    Obj8* clear = NULL;
    HRESULT hr = create_texture(dev, &clear);
    if (FAILED(hr) || !clear) return hr;
    LockedRect8 lr = {};
    if (SUCCEEDED(lock_rect(clear, &lr))) {
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) *(DWORD*)((BYTE*)lr.pBits + y * lr.Pitch + x * 4) = 0x00FFFFFF;
        unlock_rect(clear);
    }
    PsVertex8 q[6] = {
        { 60, 180, 0.5f, 1.0f, 0xFFFF0000, 0, 0 }, { 100, 180, 0.5f, 1.0f, 0xFFFF0000, 1, 0 }, { 60, 220, 0.5f, 1.0f, 0xFFFF0000, 0, 1 },
        { 100, 180, 0.5f, 1.0f, 0xFFFF0000, 1, 0 }, { 100, 220, 0.5f, 1.0f, 0xFFFF0000, 1, 1 }, { 60, 220, 0.5f, 1.0f, 0xFFFF0000, 0, 1 },
    };
    set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x100);
    set_texture(dev, clear);
    set_tss(dev, D3DTSS_COLOROP, 3 /* SELECTARG2 */);
    set_tss(dev, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    set_tss(dev, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    set_tss(dev, 5 /* ALPHAARG1 */, D3DTA_TEXTURE);
    set_tss(dev, 6 /* ALPHAARG2 */, D3DTA_DIFFUSE);
    set_rs(dev, 27 /* ALPHABLENDENABLE */, 1);
    set_rs(dev, 19 /* SRCBLEND */, 5 /* SRCALPHA */);
    set_rs(dev, 20 /* DESTBLEND */, 6 /* INVSRCALPHA */);
    hr = draw_up(dev, D3DPT_TRIANGLELIST, 2, q, sizeof(PsVertex8));
    set_rs(dev, 27, 0);
    set_tss(dev, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    set_texture(dev, NULL);
    release(clear);
    return hr;
}

/* fixed-function stage ops UE2 renderers use: DOTPRODUCT3 of the texture factor and the diffuse colour, both
   (192, 128, 128), is 4 (0.253^2 + ~0 + ~0) = grey ~65 at (30, 250); and BUMPENVMAP: a V8U8 bump texture with
   du = 0.5 moves stage 1's lookup from the red left half of its texture to the green right half, at (620, 220) */
typedef HRESULT (D8API *PFN_CREATE_TEX)(Obj8*, UINT, UINT, UINT, DWORD, DWORD, DWORD, Obj8**);
static HRESULT draw_stage_ops(Obj8* dev)
{
    typedef HRESULT (D8API *PFN_TSS)(Obj8*, DWORD, DWORD, DWORD);
    PFN_TSS tss = (PFN_TSS)dev->vtbl[63];
    set_texture(dev, NULL);
    set_rs(dev, 60 /* TEXTUREFACTOR */, 0xFFC08080);
    tss(dev, 0, D3DTSS_COLOROP, 24 /* DOTPRODUCT3 */);
    tss(dev, 0, D3DTSS_COLORARG1, 3 /* TFACTOR */);
    tss(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    PsVertex8 d3[6] = {
        { 15, 235, 0.5f, 1.0f, 0xFFC08080, 0, 0 }, { 45, 235, 0.5f, 1.0f, 0xFFC08080, 1, 0 }, { 15, 265, 0.5f, 1.0f, 0xFFC08080, 0, 1 },
        { 45, 235, 0.5f, 1.0f, 0xFFC08080, 1, 0 }, { 45, 265, 0.5f, 1.0f, 0xFFC08080, 1, 1 }, { 15, 265, 0.5f, 1.0f, 0xFFC08080, 0, 1 },
    };
    set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x100);
    HRESULT result = draw_up(dev, D3DPT_TRIANGLELIST, 2, d3, sizeof(PsVertex8));
    Obj8* bump = NULL;
    Obj8* rg = NULL;
    HRESULT hr = ((PFN_CREATE_TEX)dev->vtbl[20])(dev, 2, 2, 1, 0, 60 /* V8U8 */, D3DPOOL_MANAGED, &bump);
    if (SUCCEEDED(hr)) hr = ((PFN_CREATE_TEX)dev->vtbl[20])(dev, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &rg);
    printf("bump textures %s\n", SUCCEEDED(hr) ? "ok" : "failed");
    if (SUCCEEDED(hr)) {
        LockedRect8 lr = {};
        if (SUCCEEDED(lock_rect(bump, &lr))) {
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 2; x++) *(WORD*)((BYTE*)lr.pBits + y * lr.Pitch + x * 2) = 0x0040;   /* V 0, U 64 */
            unlock_rect(bump);
        }
        if (SUCCEEDED(lock_rect(rg, &lr))) {
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 2; x++) *(DWORD*)((BYTE*)lr.pBits + y * lr.Pitch + x * 4) = x ? 0xFF00FF00 : 0xFFFF0000;
            unlock_rect(rg);
        }
        ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 0, bump);
        ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 1, rg);
        tss(dev, 0, D3DTSS_COLOROP, 22 /* BUMPENVMAP */);
        tss(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        tss(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        tss(dev, 0, 7, fbits(1.0f)); tss(dev, 0, 8, fbits(0.0f)); tss(dev, 0, 9, fbits(0.0f)); tss(dev, 0, 10, fbits(1.0f));
        tss(dev, 1, D3DTSS_COLOROP, 2 /* SELECTARG1 */);
        tss(dev, 1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        tss(dev, 1, 11 /* TEXCOORDINDEX */, 1);
        tss(dev, 1, D3DTSS_MAGFILTER, D3DTEXF_POINT);
        tss(dev, 1, D3DTSS_MINFILTER, D3DTEXF_POINT);
        tss(dev, 1, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
        tss(dev, 1, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
        BumpVertex8 q[6] = {
            { 600, 200, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f }, { 640, 200, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f },
            { 600, 240, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f }, { 640, 200, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f },
            { 640, 240, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f }, { 600, 240, 0.5f, 1.0f, 0xFFFFFFFF, 0.25f, 0.25f, 0.25f, 0.25f },
        };
        set_vs(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x200);
        hr = draw_up(dev, D3DPT_TRIANGLELIST, 2, q, sizeof(BumpVertex8));
        if (FAILED(hr)) result = hr;
        tss(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        tss(dev, 1, 11, 1);
        ((PFN_SET_TEXTURE)dev->vtbl[61])(dev, 1, NULL);
    }
    if (bump) release(bump);
    if (rg) release(rg);
    tss(dev, 0, D3DTSS_COLOROP, 3 /* SELECTARG2 */);
    tss(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    set_texture(dev, NULL);
    return result;
}

/* the gamma ramp reads back as the identity until set; a windowed device keeps a new ramp but D3D does not apply it,
   so the frame (and the pixels the harness checks) must come out unchanged */
typedef HRESULT (D8API *PFN_SET_GAMMA)(Obj8*, DWORD, const WORD*);
typedef HRESULT (D8API *PFN_GET_GAMMA)(Obj8*, WORD*);
static void gamma_check(Obj8* dev)
{
    static WORD ramp[3 * 256];
    ((PFN_GET_GAMMA)dev->vtbl[19])(dev, ramp);
    /* current Windows reports 0, 1, ... 255 (8-bit values); a 16-bit identity is i * 257. Either rises steadily */
    int rising = ramp[0] == 0;
    for (int i = 1; i < 256; i++) if (ramp[i] <= ramp[i - 1]) rising = 0;
    printf("gamma identity %s\n", rising ? "yes" : "no");
    for (int i = 0; i < 3 * 256; i++) ramp[i] = (WORD)((i % 256) * 64);   /* a quarter as bright */
    ((PFN_SET_GAMMA)dev->vtbl[18])(dev, 0, ramp);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

int main()
{
    WNDCLASSW wc = {};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"uewasm_d3d8_smoke";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"d3d8", WS_POPUP, 0, 0, 640, 360, NULL, NULL, wc.hInstance, NULL);

    HMODULE dll = LoadLibraryA("d3d8.dll");
    PFN_CREATE8 create8 = dll ? (PFN_CREATE8)GetProcAddress(dll, "Direct3DCreate8") : NULL;
    printf("d3d8 smoke\n");
    printf("library %s\n", create8 ? "ok" : "failed");
    if (!create8) return 1;
    Obj8* d3d = create8(D3D_SDK_VERSION);
    printf("interface %s\n", d3d ? "ok" : "failed");
    if (!d3d) return 1;

    PP8 pp = {};
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 360;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    Obj8* dev = NULL;
    HRESULT hr = create_device(d3d, hwnd, &pp, &dev);
    printf("device %s\n", SUCCEEDED(hr) && dev ? "ok" : "failed");
    if (FAILED(hr) || !dev) return 1;

    DWORD caps[53] = {};
    get_caps(dev, caps);
    Creation8 cp = {};
    get_creation(dev, &cp);
    printf("caps %u creation %u/%u\n", caps[0], cp.AdapterOrdinal, cp.DeviceType);

    Obj8* tex = NULL;
    hr = create_texture(dev, &tex);
    if (SUCCEEDED(hr) && tex) {
        LockedRect8 lr = {};
        if (SUCCEEDED(lock_rect(tex, &lr))) {
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 2; x++)
                    *(DWORD*)((BYTE*)lr.pBits + y * lr.Pitch + x * 4) = 0xFFFFFFFF;
            unlock_rect(tex);
        }
        SurfaceDesc8 sd = {};
        level_desc(tex, &sd);
        printf("texture %ux%u fmt %u\n", sd.Width, sd.Height, sd.Format);
    } else {
        printf("texture failed %08lx\n", (unsigned long)hr);
    }

    Vertex8 verts[3] = {
        { 0.0f, 0.8f, 0.5f, 0xFFFF0000, 0.5f, 0.0f },
        { 0.7f, -0.6f, 0.5f, 0xFF00FF00, 1.0f, 1.0f },
        { -0.7f, -0.6f, 0.5f, 0xFF0000FF, 0.0f, 1.0f },
    };
    Obj8* vb = NULL;
    hr = create_vb(dev, &vb);
    if (SUCCEEDED(hr) && vb) {
        void* p = NULL;
        if (SUCCEEDED(buf_lock(vb, sizeof verts, &p))) {
            memcpy(p, verts, sizeof verts);
            buf_unlock(vb);
        }
        VBDesc8 vd = {};
        buf_desc(vb, &vd);
        printf("buffer %u fvf %u\n", vd.Size, vd.FVF);
    } else {
        printf("buffer failed %08lx\n", (unsigned long)hr);
    }

    Obj8* ib = NULL;
    hr = create_ib(dev, &ib);
    if (SUCCEEDED(hr) && ib) {
        void* p = NULL;
        if (SUCCEEDED(buf_lock(ib, 3 * sizeof(WORD), &p))) {
            WORD idx[3] = { 0, 1, 2 };
            memcpy(p, idx, sizeof idx);
            buf_unlock(ib);
        }
    }

    DWORD decl[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
        D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
        D3DVSD_REG(D3DVSDE_TEXCOORD0, D3DVSDT_FLOAT2),
        D3DVSD_END(),
    };
    DWORD vs = 0;
    hr = create_vs(dev, decl, &vs);
    printf("vertex shader %s\n", SUCCEEDED(hr) && vs ? "ok" : "failed");
    if (SUCCEEDED(hr) && vs) {
        set_vs(dev, vs);
        DWORD bound = 0;
        get_vs(dev, &bound);
        DWORD declbuf[16] = {};
        DWORD dsize = sizeof declbuf;
        HRESULT dh = get_vs_decl(dev, vs, declbuf, &dsize);
        printf("declaration %s %u bytes\n", SUCCEEDED(dh) ? "ok" : "failed", (unsigned)dsize);
        printf("bound %s\n", bound == vs ? "ok" : "failed");
    }

    if (vb && ib) {
        UINT base = 999;
        Obj8* gotib = NULL;
        set_indices(dev, ib, 0);
        get_indices(dev, &gotib, &base);
        printf("indices base %u\n", base);
        set_stream(dev, vb);
    }
    if (tex) set_texture(dev, tex);
    set_tss(dev, D3DTSS_COLOROP, D3DTOP_MODULATE);
    set_tss(dev, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    set_tss(dev, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    set_tss(dev, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    set_tss(dev, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    set_tss(dev, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    set_tss(dev, D3DTSS_ADDRESSW, D3DTADDRESS_CLAMP);
    set_tss(dev, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    set_tss(dev, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    set_tss(dev, D3DTSS_MIPFILTER, D3DTEXF_POINT);
    set_rs(dev, D3DRS_ZENABLE, 1);
    set_rs(dev, D3DRS_ZWRITEENABLE, 1);
    set_rs(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    set_rs(dev, D3DRS_LIGHTING, 0);
    Matrix8 ident = {};
    ident.m[0][0] = ident.m[1][1] = ident.m[2][2] = ident.m[3][3] = 1.0f;
    set_transform(dev, D3DTS_WORLD, &ident);
    set_transform(dev, D3DTS_VIEW, &ident);
    set_transform(dev, D3DTS_PROJECTION, &ident);
    Viewport8 vp = { 0, 0, 640, 360, 0.0f, 1.0f };
    set_viewport(dev, &vp);
    state_checks(dev);
    surface_check(dev);
    set_transform(dev, D3DTS_WORLD, &ident);

    hr = begin_scene(dev);
    clear(dev);
    hr = draw_indexed(dev);
    HRESULT ph = draw_point(dev);
    HRESULT lh = draw_lit_point(dev);
    HRESULT vh = draw_vs_program(dev);
    HRESULT psh = draw_ps_programs(dev, tex);
    HRESULT bh = draw_bump(dev, tex);
    HRESULT xh = draw_transformed(dev);
    HRESULT ah = draw_alpha_modulate(dev);
    HRESULT oh = draw_stage_ops(dev);
    end_scene(dev);
    printf("stage op draws %s\n", SUCCEEDED(oh) ? "ok" : "failed");
    printf("alpha modulate draw %s\n", SUCCEEDED(ah) ? "ok" : "failed");
    printf("transformed draw %s\n", SUCCEEDED(xh) ? "ok" : "failed");
    printf("bump draws %s\n", SUCCEEDED(bh) ? "ok" : "failed");
    printf("pixel shader draws %s\n", SUCCEEDED(psh) ? "ok" : "failed");
    printf("program draw %s\n", SUCCEEDED(vh) ? "ok" : "failed");
    printf("lit point %s\n", SUCCEEDED(lh) ? "ok" : "failed");
    gamma_check(dev);
    printf("draw %s\n", SUCCEEDED(hr) ? "ok" : "failed");
    printf("point %s\n", SUCCEEDED(ph) ? "ok" : "failed");
    process_check(dev, verts);
    hr = present(dev);
    printf("present %s\n", SUCCEEDED(hr) ? "ok" : "failed");

    if (vs) delete_vs(dev, vs);
    if (ib) release(ib);
    if (vb) release(vb);
    if (tex) release(tex);
    release(dev);
    release(d3d);
    if (dll) FreeLibrary(dll);
    DestroyWindow(hwnd);
    return 0;
}
