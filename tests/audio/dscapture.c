// DirectSound capture as a voice-chat client uses it: enumerate capture devices, create a 16 kHz mono 16-bit capture
// buffer, start it looping with a position notification, wait, then lock what was captured and measure its loudest
// sample. `uewtest mic` runs the web build with ?mic=1 in a browser whose fake microphone plays a tone, and checks the
// "heard" line; without the switch the build has no capture device, as the last lines show.
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <stdio.h>

#pragma comment(lib, "dsound.lib")
#pragma comment(lib, "dxguid.lib")

static int g_devices;
static BOOL CALLBACK on_capture(LPGUID guid, LPCSTR desc, LPCSTR module, LPVOID ctx)
{
    (void)guid; (void)module; (void)ctx;
    printf("capture device: %s\n", desc);
    g_devices++;
    return TRUE;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    DirectSoundCaptureEnumerateA(on_capture, NULL);
    printf("capture devices %d\n", g_devices);
    IDirectSoundCapture8* dsc = NULL;
    HRESULT hr = DirectSoundCaptureCreate8(NULL, &dsc, NULL);
    if (FAILED(hr) || !dsc) { printf("no capture device (%08lx)\n", (unsigned long)hr); return 0; }

    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0 };
    DSCBUFFERDESC d = { sizeof d };
    d.dwBufferBytes = 32000;                     /* one second */
    d.lpwfxFormat = &wf;
    IDirectSoundCaptureBuffer* buf = NULL;
    hr = dsc->lpVtbl->CreateCaptureBuffer(dsc, &d, &buf, NULL);
    printf("capture buffer %s\n", SUCCEEDED(hr) && buf ? "ok" : "failed");
    if (!buf) return 0;
    HANDLE half = CreateEventW(NULL, FALSE, FALSE, NULL);
    IDirectSoundNotify* nt = NULL;
    buf->lpVtbl->QueryInterface(buf, &IID_IDirectSoundNotify, (void**)&nt);
    if (nt) { DSBPOSITIONNOTIFY pn = { 16000, half }; nt->lpVtbl->SetNotificationPositions(nt, 1, &pn); nt->lpVtbl->Release(nt); }

    buf->lpVtbl->Start(buf, DSCBSTART_LOOPING);
    int peak = 0, notified = 0;
    for (int round = 0; round < 40 && peak < 2000; round++) {
        if (WaitForSingleObject(half, 250) == WAIT_OBJECT_0) notified = 1;
        void *p1 = NULL, *p2 = NULL;
        DWORD n1 = 0, n2 = 0;
        if (SUCCEEDED(buf->lpVtbl->Lock(buf, 0, 32000, &p1, &n1, &p2, &n2, DSCBLOCK_ENTIREBUFFER))) {
            for (DWORD i = 0; i + 1 < n1; i += 2) { int v = abs(*(short*)((char*)p1 + i)); if (v > peak) peak = v; }
            buf->lpVtbl->Unlock(buf, p1, n1, p2, n2);
        }
    }
    DWORD cap = 0, rd = 0, st = 0;
    buf->lpVtbl->GetCurrentPosition(buf, &cap, &rd);
    buf->lpVtbl->GetStatus(buf, &st);
    buf->lpVtbl->Stop(buf);
    printf("capture status %s, notified %s\n", st & DSCBSTATUS_CAPTURING ? "capturing" : "stopped", notified ? "yes" : "no");
    printf("capture heard sound: %s (peak %d)\n", peak >= 2000 ? "yes" : "no", peak);
    buf->lpVtbl->Release(buf);
    dsc->lpVtbl->Release(dsc);
    return 0;
}
