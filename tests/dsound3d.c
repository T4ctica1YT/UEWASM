// DirectSound device enumeration and DirectSound3D, as UE2 audio code and the OpenAL router use them: the primary
// driver listed first, a listener on the primary buffer, a 3D secondary buffer's parameters set and read back, the
// documented defaults, and no 3D interface on a buffer created without DSBCAPS_CTRL3D. Printed so the original exe, the
// native recompile and the web build can be compared line by line.
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <stdio.h>

#pragma comment(lib, "dsound.lib")
#pragma comment(lib, "user32.lib")

static int g_devices, g_primary_first;

static BOOL CALLBACK on_device(LPGUID guid, LPCSTR desc, LPCSTR module, LPVOID ctx)
{
    (void)desc; (void)module;
    if (g_devices == 0) g_primary_first = guid == NULL;
    g_devices++;
    *(int*)ctx += 1;
    return TRUE;
}

static void show3(const char* what, D3DVECTOR v) { printf("%s %.2f %.2f %.2f\n", what, v.x, v.y, v.z); }

int main(void)
{
    int seen = 0;
    HRESULT hr = DirectSoundEnumerateA(on_device, &seen);
    printf("enumerate %s, primary first %s, some devices %s\n", SUCCEEDED(hr) ? "ok" : "failed", g_primary_first ? "yes" : "no",
           seen >= 1 ? "yes" : "no");

    IDirectSound8* ds = NULL;
    hr = DirectSoundCreate8(NULL, &ds, NULL);
    if (FAILED(hr) || !ds) { printf("no DirectSound device (%08lx)\n", (unsigned long)hr); return 0; }
    ds->lpVtbl->SetCooperativeLevel(ds, GetDesktopWindow(), DSSCL_PRIORITY);

    DSBUFFERDESC pd = { sizeof pd };
    pd.dwFlags = DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D;
    IDirectSoundBuffer* prim = NULL;
    hr = ds->lpVtbl->CreateSoundBuffer(ds, &pd, &prim, NULL);
    printf("primary %s\n", SUCCEEDED(hr) && prim ? "ok" : "failed");
    IDirectSound3DListener* lis = NULL;
    if (prim) prim->lpVtbl->QueryInterface(prim, &IID_IDirectSound3DListener, (void**)&lis);
    printf("listener %s\n", lis ? "ok" : "failed");
    if (lis) {
        DS3DLISTENER lp = { sizeof lp };
        lis->lpVtbl->GetAllParameters(lis, &lp);
        printf("listener defaults distance %.2f rolloff %.2f doppler %.2f\n", lp.flDistanceFactor, lp.flRolloffFactor, lp.flDopplerFactor);
        show3("listener front", lp.vOrientFront);
        show3("listener top", lp.vOrientTop);
        lis->lpVtbl->SetPosition(lis, 1.0f, 2.0f, 3.0f, DS3D_IMMEDIATE);
        lis->lpVtbl->SetOrientation(lis, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, DS3D_IMMEDIATE);
        lis->lpVtbl->SetRolloffFactor(lis, 2.0f, DS3D_IMMEDIATE);
        D3DVECTOR p, f, t;
        float roll = 0;
        lis->lpVtbl->GetPosition(lis, &p);
        lis->lpVtbl->GetOrientation(lis, &f, &t);
        lis->lpVtbl->GetRolloffFactor(lis, &roll);
        show3("listener position", p);
        show3("listener front now", f);
        printf("listener rolloff now %.2f\n", roll);
        lis->lpVtbl->CommitDeferredSettings(lis);
    }

    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0 };
    DSBUFFERDESC bd = { sizeof bd };
    bd.dwFlags = DSBCAPS_CTRL3D | DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLFREQUENCY;
    bd.dwBufferBytes = 22050;
    bd.lpwfxFormat = &wf;
    IDirectSoundBuffer* buf = NULL;
    hr = ds->lpVtbl->CreateSoundBuffer(ds, &bd, &buf, NULL);
    printf("3d buffer %s\n", SUCCEEDED(hr) && buf ? "ok" : "failed");
    IDirectSound3DBuffer* b3 = NULL;
    if (buf) buf->lpVtbl->QueryInterface(buf, &IID_IDirectSound3DBuffer, (void**)&b3);
    printf("3d interface %s\n", b3 ? "ok" : "failed");
    if (b3) {
        DS3DBUFFER p = { sizeof p };
        b3->lpVtbl->GetAllParameters(b3, &p);
        printf("buffer defaults min %.2f max %.0f mode %lu cone %lu/%lu outside %ld\n", p.flMinDistance, p.flMaxDistance,
               (unsigned long)p.dwMode, (unsigned long)p.dwInsideConeAngle, (unsigned long)p.dwOutsideConeAngle, (long)p.lConeOutsideVolume);
        show3("buffer cone", p.vConeOrientation);
        b3->lpVtbl->SetPosition(b3, -4.0f, 0.5f, 8.0f, DS3D_IMMEDIATE);
        b3->lpVtbl->SetMinDistance(b3, 2.5f, DS3D_IMMEDIATE);
        b3->lpVtbl->SetMaxDistance(b3, 100.0f, DS3D_IMMEDIATE);
        b3->lpVtbl->SetMode(b3, DS3DMODE_HEADRELATIVE, DS3D_IMMEDIATE);
        b3->lpVtbl->SetConeAngles(b3, 90, 180, DS3D_IMMEDIATE);
        D3DVECTOR pos;
        float mn = 0, mx = 0;
        DWORD mode = 99, ci = 0, co = 0;
        b3->lpVtbl->GetPosition(b3, &pos);
        b3->lpVtbl->GetMinDistance(b3, &mn);
        b3->lpVtbl->GetMaxDistance(b3, &mx);
        b3->lpVtbl->GetMode(b3, &mode);
        b3->lpVtbl->GetConeAngles(b3, &ci, &co);
        show3("buffer position", pos);
        printf("buffer min %.2f max %.2f mode %lu cone %lu/%lu\n", mn, mx, (unsigned long)mode, (unsigned long)ci, (unsigned long)co);
        b3->lpVtbl->Release(b3);
    }

    bd.dwFlags = DSBCAPS_CTRLVOLUME;
    wf.nChannels = 2; wf.nBlockAlign = 4; wf.nAvgBytesPerSec = 88200;
    IDirectSoundBuffer* flat = NULL;
    ds->lpVtbl->CreateSoundBuffer(ds, &bd, &flat, NULL);
    void* none = NULL;
    hr = flat ? flat->lpVtbl->QueryInterface(flat, &IID_IDirectSound3DBuffer, &none) : E_FAIL;
    printf("2d buffer 3d interface %08lx\n", (unsigned long)hr);

    if (flat) flat->lpVtbl->Release(flat);
    if (buf) buf->lpVtbl->Release(buf);
    if (lis) lis->lpVtbl->Release(lis);
    if (prim) prim->lpVtbl->Release(prim);
    ds->lpVtbl->Release(ds);
    return 0;
}
