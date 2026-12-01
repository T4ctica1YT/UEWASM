// Joysticks as UE1/UE2-era engines read them: winmm's joyGetDevCaps/joyGetPosEx and a DirectInput 8 game controller
// (EnumDevices, EnumObjects with DIPROP_RANGE per axis, DIJOYSTATE, buffered data). Whether a controller is plugged in
// depends on the machine, so what was found goes to stderr (shown, not compared); stdout only says the calls returned.
#define DIRECTINPUT_VERSION 0x0800
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <dinput.h>
#include <stdio.h>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dinput8.lib")
#pragma comment(lib, "dxguid.lib")

static GUID g_pad;
static int g_found;

static BOOL CALLBACK on_device(LPCDIDEVICEINSTANCEW d, LPVOID ref)
{
    (void)ref;
    fprintf(stderr, "dinput device %ls type %08lx\n", d->tszInstanceName, (unsigned long)d->dwDevType);
    if (!g_found) { g_pad = d->guidInstance; g_found = 1; }
    return DIENUM_CONTINUE;
}
static BOOL CALLBACK on_axis(LPCDIDEVICEOBJECTINSTANCEW o, LPVOID ref)
{
    IDirectInputDevice8W* dev = (IDirectInputDevice8W*)ref;
    DIPROPRANGE r = { { sizeof r, sizeof r.diph, o->dwType, DIPH_BYID }, -1000, 1000 };
    HRESULT hr = dev->lpVtbl->SetProperty(dev, DIPROP_RANGE, &r.diph);
    fprintf(stderr, "dinput axis %ls offset %lu range %s\n", o->tszName, (unsigned long)o->dwOfs, SUCCEEDED(hr) ? "set" : "refused");
    return DIENUM_CONTINUE;
}

int main(void)
{
    UINT n = joyGetNumDevs();
    JOYCAPSW caps;
    MMRESULT cr = joyGetDevCapsW(0, &caps, sizeof caps);
    JOYINFOEX ji = { sizeof ji, JOY_RETURNALL };
    MMRESULT pr = joyGetPosEx(0, &ji);
    if (cr == JOYERR_NOERROR) fprintf(stderr, "winmm joystick 0 %ls: %u buttons, %u axes\n", caps.szPname, caps.wNumButtons, caps.wNumAxes);
    if (pr == JOYERR_NOERROR) fprintf(stderr, "winmm position x %lu y %lu z %lu buttons %lx pov %lu\n", (unsigned long)ji.dwXpos, (unsigned long)ji.dwYpos,
                                      (unsigned long)ji.dwZpos, (unsigned long)ji.dwButtons, (unsigned long)ji.dwPOV);
    else fprintf(stderr, "winmm joystick 0: none (%u)\n", pr);
    printf("winmm devices %s\n", n ? "listed" : "none");

    IDirectInput8W* di = NULL;
    HRESULT hr = DirectInput8Create(GetModuleHandleW(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void**)&di, NULL);
    printf("dinput %s\n", SUCCEEDED(hr) && di ? "ok" : "failed");
    if (!di) return 0;
    di->lpVtbl->EnumDevices(di, DI8DEVCLASS_GAMECTRL, on_device, NULL, DIEDFL_ATTACHEDONLY);
    if (g_found) {
        IDirectInputDevice8W* dev = NULL;
        hr = di->lpVtbl->CreateDevice(di, &g_pad, &dev, NULL);
        if (SUCCEEDED(hr) && dev) {
            dev->lpVtbl->SetDataFormat(dev, &c_dfDIJoystick);
            dev->lpVtbl->EnumObjects(dev, on_axis, dev, DIDFT_AXIS);
            DIPROPDWORD buf = { { sizeof buf, sizeof buf.diph, 0, DIPH_DEVICE }, 32 };
            dev->lpVtbl->SetProperty(dev, DIPROP_BUFFERSIZE, &buf.diph);
            DIDEVCAPS dc = { sizeof dc };
            dev->lpVtbl->GetCapabilities(dev, &dc);
            fprintf(stderr, "dinput caps %lu axes %lu buttons %lu povs\n", (unsigned long)dc.dwAxes, (unsigned long)dc.dwButtons, (unsigned long)dc.dwPOVs);
            dev->lpVtbl->Acquire(dev);
            dev->lpVtbl->Poll(dev);
            DIJOYSTATE js;
            hr = dev->lpVtbl->GetDeviceState(dev, sizeof js, &js);
            if (SUCCEEDED(hr))
                fprintf(stderr, "dinput state x %ld y %ld z %ld rx %ld ry %ld pov %lx button0 %u\n", js.lX, js.lY, js.lZ, js.lRx, js.lRy,
                        (unsigned long)js.rgdwPOV[0], js.rgbButtons[0]);
            DIDEVICEOBJECTDATA ev[32];
            DWORD got = 32;
            dev->lpVtbl->GetDeviceData(dev, sizeof ev[0], ev, &got, 0);
            fprintf(stderr, "dinput buffered events %lu\n", (unsigned long)got);
            dev->lpVtbl->Unacquire(dev);
            dev->lpVtbl->Release(dev);
        }
    } else {
        fprintf(stderr, "dinput: no game controller\n");
    }
    di->lpVtbl->Release(di);
    printf("done\n");
    return 0;
}
