/* More Windows APIs games import: fibers, ANSI variants, profile (.ini) files, system queries, GDI and dialog
   drawing (headless here), device enumeration (no devices), and services a browser doesn't have, which fail the way
   Windows does when the feature is absent so callers take their fallback path. */
#include "host.h"
#include "sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

void hle_set_error(uint32_t e);
uint64_t handle_new(int kind, void* obj);
void hle_GetMonitorInfoW(CPU*);
void hle_EnumDisplaySettingsW(CPU*);
void hle_CreateDirectoryW(CPU*);
void hle_MoveFileExW(CPU*);
void hle_GetFileInformationByHandle(CPU*);
void hle_VirtualQuery(CPU*);
void hle_GetModuleFileNameW(CPU*);
void hle_RegEnumKeyExW(CPU*);
void hle_RegGetValueW(CPU*);
void hle_GetFileVersionInfoW(CPU*);
void hle_GetFileVersionInfoSizeW(CPU*);
void hle_VerQueryValueW(CPU*);
void hle_ShellExecuteW(CPU*);

static void read_a(uint64_t p, char* out, size_t cap) { size_t i = 0; for (; p && i + 1 < cap; i++) { out[i] = (char)LD8(p + i); if (!out[i]) return; } out[i] = 0; }
static void read_w(uint64_t p, char* out, size_t cap) { if (!p) { out[0] = 0; return; } wstr_to_utf8(p, out, cap); }
static size_t wlen(uint64_t p) { size_t n = 0; while (p && LD16(p + 2 * n)) n++; return n; }
/* an ANSI string argument as a temporary wide guest string (freed by the caller with g_free) */
static uint64_t a2w(uint64_t a)
{
    if (!a) return 0;
    char s[2048];
    read_a(a, s, sizeof s);
    uint64_t w = g_alloc(2 * strlen(s) + 2);
    utf8_to_wstr(s, w, strlen(s) + 1);
    return w;
}
static void w2a(uint64_t w, uint64_t a, size_t cap) { char s[2048]; read_w(w, s, sizeof s); size_t n = strlen(s); if (n + 1 > cap) n = cap ? cap - 1 : 0; if (cap) { memcpy(G2H(a), s, n); ST8(a + n, 0); } }

/* ---- fibers: each is a coroutine of its own; the thread's registers go with whichever fiber runs ---- */

typedef struct Fiber {
    uint64_t guest;             /* FIBER object: fiber data at +0 (GetFiberData reads it) */
    void* hctx;
    uint64_t start, stack;
    uint64_t r[16];
    XMM x[16];
    uint32_t mxcsr;
    int converted;              /* made from a thread by ConvertThreadToFiber */
} Fiber;
enum { NFIB = 1024 };
static Fiber* fibers[NFIB];

static Fiber* fib_of(uint64_t g) { for (int i = 0; i < NFIB; i++) if (fibers[i] && fibers[i]->guest == g) return fibers[i]; return NULL; }
static Fiber* fib_new(uint64_t data)
{
    for (int i = 0; i < NFIB; i++)
        if (!fibers[i]) {
            Fiber* f = calloc(1, sizeof *f);
            f->guest = g_calloc(64);
            ST64(f->guest, data);
            fibers[i] = f;
            return f;
        }
    return NULL;
}
static void fib_free(Fiber* f)
{
    for (int i = 0; i < NFIB; i++) if (fibers[i] == f) fibers[i] = NULL;
    if (!f->converted && f->hctx) host_ctx_free(f->hctx);
    if (f->stack) g_free(f->stack);
    g_free(f->guest);
    free(f);
}
/* NT_TIB.FiberData is TEB+0x20: GetCurrentFiber reads it inline */
static uint64_t cur_fiber_guest(CPU* c) { return LD64(c->gsbase + 0x20); }

static void fiber_entry(void* arg)
{
    Fiber* f = arg;
    CPU* c = sched_current_cpu();
    R(4) = (f->stack + LD64(f->guest + 8) - 64) & ~15ull;
    uint64_t data = LD64(f->guest);
    rt_invoke(c, f->start, 1, &data);
    /* a fiber routine that returns ends its thread */
    sched_exit_current(c, 0);
}

HLE(ConvertThreadToFiber)
{
    if (cur_fiber_guest(c) && fib_of(cur_fiber_guest(c))) { hle_set_error(1280); RET(0); return; }   /* ERROR_ALREADY_FIBER */
    Fiber* f = fib_new(A1);
    if (!f) { hle_set_error(8); RET(0); return; }
    f->converted = 1;
    f->hctx = sched_current()->ctx;
    ST64(c->gsbase + 0x20, f->guest);
    RET(f->guest);
}
HLE(ConvertThreadToFiberEx) { hle_ConvertThreadToFiber(c); }
HLE(ConvertFiberToThread)
{
    Fiber* f = fib_of(cur_fiber_guest(c));
    if (!f || !f->converted) { hle_set_error(1281); RET(0); return; }   /* ERROR_ALREADY_THREAD */
    ST64(c->gsbase + 0x20, 0);
    fib_free(f);
    RET(1);
}
static void create_fiber(CPU* c, uint64_t size, uint64_t start, uint64_t data)
{
    Fiber* f = fib_new(data);
    if (!f) { hle_set_error(8); RET(0); return; }
    if (size < (64u << 10)) size = 1u << 20;
    f->stack = g_alloc(size);
    ST64(f->guest + 8, size);
    f->start = start;
    f->hctx = host_ctx_new(fiber_entry, f, 2u << 20);
    if (!f->stack || !f->hctx) { fib_free(f); hle_set_error(8); RET(0); return; }
    RET(f->guest);
}
HLE(CreateFiber) { create_fiber(c, A1, A2, A3); }
HLE(CreateFiberEx) { create_fiber(c, A2 ? A2 : A1, A4, ARG(5)); }
HLE(SwitchToFiber)
{
    Fiber* to = fib_of(A1);
    Fiber* me = fib_of(cur_fiber_guest(c));
    if (!to || to == me) { RET(0); return; }
    if (me) { memcpy(me->r, c->r, sizeof me->r); memcpy(me->x, c->x, sizeof me->x); me->mxcsr = c->mxcsr; }
    ST64(c->gsbase + 0x20, to->guest);
    GThread* t = sched_current();
    t->ctx = to->hctx;
    host_ctx_switch(to->hctx);
    /* back on this fiber */
    if (me) { memcpy(c->r, me->r, sizeof me->r); memcpy(c->x, me->x, sizeof me->x); c->mxcsr = me->mxcsr; t->ctx = me->hctx; }
    RET(0);
}
HLE(DeleteFiber)
{
    Fiber* f = fib_of(A1);
    if (!f) { RET(0); return; }
    if (f->guest == cur_fiber_guest(c)) sched_exit_current(c, 0);
    fib_free(f);
    RET(0);
}
HLE(IsThreadAFiber) { RET(fib_of(cur_fiber_guest(c)) != NULL); }

/* ---- kernel32: processes, NUMA, memory, job objects ---- */

HLE(GetNumaProcessorNode) { if (A2) ST8(A2, 0); RET(1); }
HLE(GetNumaProcessorNodeEx) { if (A2) ST16(A2, 0); RET(1); }
int hle_cores(void);
static uint64_t all_cores_mask(void) { int n = hle_cores(); return n >= 64 ? ~0ull : (1ull << n) - 1; }
HLE(GetNumaNodeProcessorMask) { if ((uint8_t)A1) { RET(0); return; } if (A2) ST64(A2, all_cores_mask()); RET(1); }
/* GROUP_AFFINITY: mask, group, reserved */
HLE(GetNumaNodeProcessorMaskEx) { if ((uint16_t)A1) { RET(0); return; } if (A2) { memset(G2H(A2), 0, 16); ST64(A2, all_cores_mask()); } RET(1); }
HLE(GetThreadIdealProcessorEx) { if (A2) { ST16(A2, 0); ST8(A2 + 2, 0); } RET(1); }
HLE(IsProcessInJob) { if (A3) ST32(A3, 0); RET(1); }
HLE(QueryInformationJobObject) { hle_set_error(6); RET(0); }
static uint64_t mem_note;
HLE(CreateMemoryResourceNotification) { if (!mem_note) mem_note = handle_new(5, NULL); RET(mem_note); }
/* low memory: answer from the guest heap use */
HLE(QueryMemoryResourceNotification) { if (A2) ST32(A2, 0); RET(1); }
HLE(GetHandleInformation) { if (A2) ST32(A2, 0); RET(1); }
HLE(QueryUnbiasedInterruptTime) { if (A1) ST64(A1, host_ticks_ns() / 100); RET(1); }
HLE(GetSystemTimeAdjustment) { if (A1) ST32(A1, 156250); if (A2) ST32(A2, 156250); if (A3) ST32(A3, 1); RET(1); }
HLE(WaitForThreadpoolWaitCallbacks) { RET(0); }
HLE(WerRegisterRuntimeExceptionModule) { RET(0); }
HLE(SetConsoleOutputCP) { RET(1); }
HLE(SetConsoleTitleA) { RET(1); }
HLE(VirtualQueryEx) { R(1) = A2; R(2) = A3; R(8) = A4; hle_VirtualQuery(c); }
HLE(WriteProcessMemory)
{
    /* only into this process */
    if (A3 && A4) memmove(G2H(A2), G2H(A3), (size_t)A4);
    if (ARG(5)) ST64(ARG(5), A4);
    RET(1);
}
HLE(QueryFullProcessImageNameW)
{
    char s[600];
    snprintf(s, sizeof s, "C:\\%s", g_exe_rel);
    for (char* p = s; *p; p++) if (*p == '/') *p = '\\';
    uint32_t cap = A4 ? (uint32_t)LD32(A4) : 0, n = (uint32_t)strlen(s);
    if (n + 1 > cap) { hle_set_error(122); RET(0); return; }
    utf8_to_wstr(s, A3, cap);
    ST32(A4, n);
    RET(1);
}
HLE(QueryFullProcessImageNameA)
{
    char s[600];
    snprintf(s, sizeof s, "C:\\%s", g_exe_rel);
    for (char* p = s; *p; p++) if (*p == '/') *p = '\\';
    uint32_t cap = A4 ? (uint32_t)LD32(A4) : 0, n = (uint32_t)strlen(s);
    if (n + 1 > cap) { hle_set_error(122); RET(0); return; }
    memcpy(G2H(A3), s, n + 1);
    ST32(A4, n);
    RET(1);
}
/* process creation attributes: accepted and ignored (CreateProcess fails here anyway) */
HLE(InitializeProcThreadAttributeList) { if (A4) { if (!A1) { ST64(A4, 64 + 32 * (uint64_t)A2); hle_set_error(122); RET(0); return; } } RET(1); }
HLE(UpdateProcThreadAttribute) { RET(1); }
HLE(DeleteProcThreadAttributeList) { RET(0); }

/* toolhelp module walk: no snapshot of other processes, and modules of this one aren't listed */
HLE(Module32FirstW) { hle_set_error(18); RET(0); }
HLE(Module32NextW) { hle_set_error(18); RET(0); }
HLE(Module32First) { hle_set_error(18); RET(0); }
HLE(Module32Next) { hle_set_error(18); RET(0); }

/* named pipes: no other processes to talk to */
HLE(CreateNamedPipeW) { hle_set_error(50); RET((uint64_t)-1); }
HLE(CreateNamedPipeA) { hle_set_error(50); RET((uint64_t)-1); }
HLE(WaitNamedPipeW) { hle_set_error(2); RET(0); }
HLE(TransactNamedPipe) { hle_set_error(6); RET(0); }
HLE(SetNamedPipeHandleState) { hle_set_error(6); RET(0); }
HLE(ConnectNamedPipe) { hle_set_error(6); RET(0); }
HLE(DisconnectNamedPipe) { RET(1); }

/* ---- files ---- */

/* FILETIME from BY_HANDLE_FILE_INFORMATION: creation +4, access +12, write +20 */
HLE(GetFileTime)
{
    uint64_t ct = A2, at = A3, wt = A4;
    uint64_t info = g_alloc(64);
    R(2) = info;
    hle_GetFileInformationByHandle(c);
    int ok = (int)R(0);
    if (ok) { if (ct) ST64(ct, LD64(info + 4)); if (at) ST64(at, LD64(info + 12)); if (wt) ST64(wt, LD64(info + 20)); }
    g_free(info);
    RET(ok);
}
/* path, prefix, number .tmp; with no unique number given, the file is created so the name stays taken */
HLE(GetTempFileNameW)
{
    static uint32_t counter;
    char dir[600], pre[16], name[700], host[1200];
    read_w(A1, dir, sizeof dir); read_w(A2, pre, sizeof pre);
    pre[3] = 0;
    uint32_t u = (uint32_t)A3 & 0xFFFF;
    extern void guest_to_host(const char* guest, char* out, size_t cap);
    for (int tries = 0; tries < 65535; tries++) {
        uint32_t n = u ? u : (uint32_t)((host_ticks_ns() / 1000 + ++counter) & 0xFFFF);
        if (!n) continue;
        size_t l = strlen(dir);
        snprintf(name, sizeof name, "%s%s%s%04X.tmp", dir, l && dir[l - 1] != 92 ? "\\" : "", pre, n);
        if (u) { u = n; break; }
        guest_to_host(name, host, sizeof host);
        HostStat st;
        if (host_stat(host, &st)) continue;
        FILE* f = fopen(host, "wb");
        if (f) fclose(f);
        u = n;
        break;
    }
    utf8_to_wstr(name, A4, 260);
    RET(u);
}
HLE(GetTempFileNameA)
{
    uint64_t p = a2w(A1), pre = a2w(A2), out = g_alloc(520);
    R(1) = p; R(2) = pre; R(9) = out;
    hle_GetTempFileNameW(c);
    uint64_t r = R(0);
    if (r) w2a(out, A4, 260);
    g_free(p); g_free(pre); g_free(out);
    RET(r);
}
HLE(MoveFileExA) { uint64_t a = a2w(A1), b = a2w(A2); R(1) = a; R(2) = b; hle_MoveFileExW(c); g_free(a); g_free(b); }
HLE(ReplaceFileW)
{
    /* replaced <- replacement (no backup kept) */
    R(1) = A2; R(2) = A1; R(8) = 1;
    hle_MoveFileExW(c);
}
HLE(CreateDirectoryExW) { R(1) = A2; R(2) = A3; hle_CreateDirectoryW(c); }

/* ---- profile (.ini) files: read from the game's files, writes accepted and dropped ---- */

static int ini_get(const char* file, const char* sec, const char* key, char* out, size_t cap)
{
    char host[1200];
    extern void guest_to_host(const char* guest, char* out, size_t cap);
    guest_to_host(file, host, sizeof host);
    FILE* f = fopen(host, "rb");
    if (!f) return 0;
    char line[1024];
    int in = !sec, found = 0;
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        char* e = p + strlen(p);
        while (e > p && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        if (*p == '[') { char* q = strchr(p, ']'); if (q) *q = 0; in = sec && !strcasecmp(p + 1, sec); continue; }
        if (!in || *p == ';' || *p == '#') continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = p; char* ke = eq; while (ke > k && ke[-1] == ' ') *--ke = 0;
        char* v = eq + 1; while (*v == ' ') v++;
        if (key && !strcasecmp(k, key)) { snprintf(out, cap, "%s", v); found = 1; break; }
    }
    fclose(f);
    return found;
}
HLE(GetPrivateProfileStringW)
{
    char sec[256], key[256], def[1024], file[600], val[1024];
    read_w(A1, sec, sizeof sec); read_w(A2, key, sizeof key); read_w(A3, def, sizeof def); read_w(ARG(6), file, sizeof file);
    uint32_t cap = (uint32_t)ARG(5);
    if (!cap) { RET(0); return; }
    const char* v = (A1 && A2 && ini_get(file, sec, key, val, sizeof val)) ? val : (A3 ? def : "");
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", v);
    size_t n = strlen(tmp);
    if (n + 1 > cap) n = cap - 1;
    tmp[n] = 0;
    utf8_to_wstr(tmp, A4, cap);
    RET(n);
}
HLE(GetPrivateProfileStringA)
{
    char sec[256], key[256], def[1024], file[600], val[1024];
    read_a(A1, sec, sizeof sec); read_a(A2, key, sizeof key); read_a(A3, def, sizeof def); read_a(ARG(6), file, sizeof file);
    uint32_t cap = (uint32_t)ARG(5);
    if (!cap) { RET(0); return; }
    const char* v = (A1 && A2 && ini_get(file, sec, key, val, sizeof val)) ? val : (A3 ? def : "");
    size_t n = strlen(v);
    if (n + 1 > cap) n = cap - 1;
    memcpy(G2H(A4), v, n);
    ST8(A4 + n, 0);
    RET(n);
}
HLE(GetPrivateProfileIntW)
{
    char sec[256], key[256], file[600], val[64];
    read_w(A1, sec, sizeof sec); read_w(A2, key, sizeof key); read_w(A4, file, sizeof file);
    RET(ini_get(file, sec, key, val, sizeof val) ? (uint64_t)(uint32_t)strtol(val, NULL, 0) : (uint32_t)A3);
}
HLE(GetPrivateProfileIntA)
{
    char sec[256], key[256], file[600], val[64];
    read_a(A1, sec, sizeof sec); read_a(A2, key, sizeof key); read_a(A4, file, sizeof file);
    RET(ini_get(file, sec, key, val, sizeof val) ? (uint64_t)(uint32_t)strtol(val, NULL, 0) : (uint32_t)A3);
}
HLE(WritePrivateProfileStringW) { RET(1); }
HLE(WritePrivateProfileStringA) { RET(1); }

/* ---- ntdll ---- */

HLE(RtlInitUnicodeString)
{
    /* UNICODE_STRING: Length, MaximumLength (bytes), Buffer at +8 */
    size_t n = wlen(A2);
    ST16(A1, (uint16_t)(2 * n)); ST16(A1 + 2, (uint16_t)(A2 ? 2 * n + 2 : 0)); ST64(A1 + 8, A2);
    RET(0);
}
HLE(RtlInitAnsiString) { size_t n = A2 ? strlen((const char*)G2H(A2)) : 0; ST16(A1, (uint16_t)n); ST16(A1 + 2, (uint16_t)(A2 ? n + 1 : 0)); ST64(A1 + 8, A2); RET(0); }
HLE(RtlNtStatusToDosError)
{
    uint32_t s = (uint32_t)A1;
    uint32_t e = s == 0 ? 0 : s == 0xC0000034 ? 2 : s == 0xC000003A ? 3 : s == 0xC0000022 ? 5 : s == 0xC0000008 ? 6 : s == 0xC0000017 ? 8
               : s == 0xC000000D ? 87 : s == 0xC0000023 ? 122 : s == 0xC0000011 ? 38 : s == 0x00000103 ? 997 : s == 0xC0000002 ? 1 : 317;
    RET(e);
}
HLE(NtSetInformationThread) { RET(0); }

/* ---- shell paths ---- */

static uint64_t strip_spec(uint64_t p, int keep_root_slash)
{
    size_t n = wlen(p), last = (size_t)-1;
    for (size_t i = 0; i < n; i++) { uint16_t ch = (uint16_t)LD16(p + 2 * i); if (ch == '\\' || ch == '/') last = i; }
    if (last == (size_t)-1) { if (n) { ST16(p, 0); return 1; } return 0; }
    size_t cut = last;
    if (keep_root_slash && (last == 2 && LD16(p + 2) == ':')) cut = last + 1;
    if (last == 0) cut = 1;
    if (cut >= n) return 0;
    ST16(p + 2 * cut, 0);
    return 1;
}
HLE(PathRemoveFileSpecW) { RET(A1 ? strip_spec(A1, 1) : 0); }
HLE(PathCchRemoveFileSpec) { RET(A1 && strip_spec(A1, 1) ? 0 : 1); }   /* S_OK, or S_FALSE when nothing was removed */
HLE(PathCchRemoveBackslash)
{
    size_t n = wlen(A1);
    if (n > 3 && (LD16(A1 + 2 * (n - 1)) == '\\')) { ST16(A1 + 2 * (n - 1), 0); RET(0); return; }
    RET(1);
}
/* ShellExecute: a web address opens in a new browser tab (sign-in pages, store links); anything else there's nothing to
   launch for (SE_ERR_FNF). Success is a value above 32. */
static uint32_t shell_open(const char* file) { return file && host_open_url(file) ? 42 : 2; }
HLE(ShellExecuteA) { RET(shell_open(A3 ? GSTR(A3) : NULL)); }
HLE(ShellExecuteW) { char f[2048] = ""; if (A3) wstr_to_utf8(A3, f, sizeof f); RET(shell_open(f)); }
/* SHELLEXECUTEINFOW: cbSize, fMask, hwnd, lpVerb, lpFile, lpParameters, lpDirectory, nShow, hInstApp */
HLE(ShellExecuteExW)
{
    uint64_t i = A1;
    if (!i) { hle_set_error(87); RET(0); return; }
    char f[2048] = "";
    uint64_t file = LDP(i + (RT_G32 ? 16 : 24));
    if (file) wstr_to_utf8(file, f, sizeof f);
    uint32_t r = shell_open(f);
    STP(i + (RT_G32 ? 32 : 56), r);
    if (r <= 32) { hle_set_error(2); RET(0); return; }
    RET(1);
}
HLE(SHCreateItemFromParsingName) { if (A4) ST64(A4, 0); RET(0x80004001); }

/* ---- version info, ANSI ---- */
HLE(GetFileVersionInfoSizeA) { if (A2) ST32(A2, 0); hle_set_error(1812); RET(0); }
HLE(GetFileVersionInfoA) { hle_set_error(1812); RET(0); }
HLE(GetFileVersionInfoSizeExW) { R(1) = A2; R(2) = A3; hle_GetFileVersionInfoSizeW(c); }
HLE(GetFileVersionInfoExW) { R(1) = A2; R(2) = A3; R(8) = A4; R(9) = ARG(5); hle_GetFileVersionInfoW(c); }
HLE(VerQueryValueA) { if (A3) ST64(A3, 0); if (A4) ST32(A4, 0); RET(0); }

/* ---- registry, ANSI and the rest: an empty registry ---- */
HLE(RegGetValueA) { RET(2); }
HLE(RegEnumKeyExA) { RET(259); }
HLE(RegQueryInfoKeyW)
{
    /* subkeys, max subkey len, max class len, values, max value name, max value data, security, last write */
    uint64_t outs[] = { ARG(5), ARG(6), ARG(7), ARG(8), ARG(9), ARG(10), ARG(11) };
    for (int i = 0; i < 7; i++) if (outs[i]) ST32(outs[i], 0);
    if (A3) ST32(A3, 0);
    if (ARG(12)) ST64(ARG(12), 0);
    RET(0);
}
HLE(RegQueryInfoKeyA) { hle_RegQueryInfoKeyW(c); }
HLE(RegSetKeyValueW) { RET(0); }
HLE(RegDeleteTreeW) { RET(0); }
HLE(RegNotifyChangeKeyValue) { RET(0); }

/* ---- advapi32: tracing, security descriptors, privileges ---- */
HLE(EventRegister) { if (A4) ST64(A4, 0x5E7E0001); RET(0); }
HLE(EventUnregister) { RET(0); }
HLE(EventSetInformation) { RET(0); }
HLE(EventActivityIdControl) { if (A2) memset(G2H(A2), 0, 16); RET(0); }
HLE(EventWrite) { RET(0); }
HLE(EventEnabled) { RET(0); }
HLE(LookupPrivilegeValueW) { if (A3) { ST32(A3, 20); ST32(A3 + 4, 0); } RET(1); }
HLE(BuildExplicitAccessWithNameW) { if (A1) memset(G2H(A1), 0, 48); RET(0); }
HLE(BuildSecurityDescriptorW) { if (ARG(8)) ST32(ARG(8), 0); if (ARG(9)) ST64(ARG(9), 0); RET(50); }
HLE(ConvertStringSecurityDescriptorToSecurityDescriptorW) { hle_set_error(50); RET(0); }

/* ---- appmodel / WinRT: not a packaged app, no WinRT ---- */
HLE(GetCurrentPackageFullName) { if (A1) ST32(A1, 0); RET(15700); }   /* APPMODEL_ERROR_NO_PACKAGE */
HLE(GetCurrentPackageId) { if (A1) ST32(A1, 0); RET(15700); }
HLE(GetCurrentPackageFamilyName) { if (A1) ST32(A1, 0); RET(15700); }
HLE(RoGetActivationFactory) { if (A3) ST64(A3, 0); RET(0x80040154); }
HLE(RoInitialize) { RET(0); }
HLE(RoUninitialize) { RET(0); }
/* HSTRINGs: +0 flags (1 = a reference to the caller's buffer), +4 length, +8 characters; NULL is the empty string */
HLE(WindowsCreateStringReference)
{
    uint64_t hdr = A3, out = A4;
    uint32_t n = (uint32_t)A2;
    if (!out || (n && !A1) || !hdr) { RET(0x80070057); return; }
    if (!n) { ST64(out, 0); RET(0); return; }
    ST32(hdr, 1); ST32(hdr + 4, n); ST64(hdr + 8, A1);
    ST64(out, hdr);
    RET(0);
}
HLE(WindowsCreateString)
{
    uint32_t n = (uint32_t)A2;
    if (!A3 || (n && !A1)) { RET(0x80070057); return; }
    if (!n) { ST64(A3, 0); RET(0); return; }
    uint64_t h = g_alloc(16 + 2ull * n + 2);
    ST32(h, 0); ST32(h + 4, n); ST64(h + 8, h + 16);
    memcpy(G2H(h + 16), G2H(A1), 2ull * n);
    ST16(h + 16 + 2ull * n, 0);
    ST64(A3, h);
    RET(0);
}
HLE(WindowsDeleteString) { if (A1 && !(LD32(A1) & 1)) g_free(A1); RET(0); }
HLE(WindowsGetStringLen) { RET(A1 ? LD32(A1 + 4) : 0); }
HLE(WindowsGetStringRawBuffer)
{
    static uint64_t empty;
    if (!empty) empty = g_calloc(2);
    if (A2) ST32(A2, A1 ? (uint32_t)LD32(A1 + 4) : 0);
    RET(A1 ? LD64(A1 + 8) : empty);
}
HLE(WindowsDuplicateString)
{
    if (!A2) { RET(0x80070057); return; }
    if (!A1) { ST64(A2, 0); RET(0); return; }
    uint32_t n = (uint32_t)LD32(A1 + 4);
    uint64_t h = g_alloc(16 + 2ull * n + 2);
    ST32(h, 0); ST32(h + 4, n); ST64(h + 8, h + 16);
    memcpy(G2H(h + 16), G2H(LD64(A1 + 8)), 2ull * n);
    ST16(h + 16 + 2ull * n, 0);
    ST64(A2, h);
    RET(0);
}
HLE(WindowsIsStringEmpty) { RET(!A1 || !LD32(A1 + 4)); }

/* ---- memory mapping ---- */
void hle_MapViewOfFile(CPU*);
HLE(MapViewOfFileEx) { hle_MapViewOfFile(c); }
HLE(OpenSemaphoreW) { hle_set_error(2); RET(0); }

/* ---- DPI ---- */
HLE(GetDpiForMonitor) { if (A3) ST32(A3, 96); if (A4) ST32(A4, 96); RET(0); }
HLE(GetProcessDpiAwareness) { if (A2) ST32(A2, 2); RET(0); }

/* ---- power, TPM, hardware enumeration: nothing to report ---- */
HLE(CallNtPowerInformation) { if (A4 && ARG(5)) memset(G2H(A4), 0, (size_t)(uint32_t)ARG(5)); RET(0xC00000BB); }
HLE(Tbsi_GetDeviceInfo) { RET(0x8028400F); }   /* TBS_E_TPM_NOT_FOUND */
HLE(CM_Get_Device_ID_List_SizeW) { if (A1) ST32(A1, 1); RET(0); }
HLE(CM_Get_Device_ID_ListW) { if (A2 && A3) ST16(A2, 0); RET(0); }
HLE(CM_Locate_DevNodeW) { if (A1) ST32(A1, 0); RET(13); }    /* CR_NO_SUCH_DEVNODE */
HLE(CM_Get_DevNode_PropertyW) { RET(13); }
HLE(CM_MapCrToWin32Err) { RET((uint32_t)A1 ? (uint32_t)A2 : 0); }
HLE(SetupDiGetClassDevsA) { RET((uint64_t)-1); }
HLE(SetupDiEnumDeviceInterfaces) { hle_set_error(259); RET(0); }
HLE(SetupDiGetDeviceInterfaceDetailW) { hle_set_error(259); RET(0); }
HLE(SetupDiGetDevicePropertyW) { hle_set_error(1168); RET(0); }
HLE(SetupDiGetDeviceRegistryPropertyW) { hle_set_error(13); RET(0); }
HLE(SetupDiOpenDeviceInterfaceW) { hle_set_error(13); RET(0); }
HLE(SetupGetInfDriverStoreLocationW) { hle_set_error(2); RET(0); }
HLE(HidD_GetHidGuid) { if (A1) { static const uint8_t g[16] = { 0xB2, 0x55, 0x1E, 0x4D, 0x6F, 0xF1, 0xCF, 0x11, 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 }; memcpy(G2H(A1), g, 16); } RET(0); }
HLE(HidD_GetAttributes) { RET(0); }
HLE(HidD_GetFeature) { RET(0); }
HLE(HidD_FlushQueue) { RET(0); }

/* ---- networking helpers ---- */
HLE(IcmpCreateFile) { RET((uint64_t)-1); }
HLE(IcmpCloseHandle) { RET(1); }
HLE(IcmpSendEcho) { hle_set_error(11050); RET(0); }
HLE(GetCurrentThreadCompartmentId) { RET(1); }
HLE(SetCurrentThreadCompartmentId) { RET(0); }
HLE(if_nametoindex) { RET(0); }
HLE(WSAIoctl) { hle_set_error(10045); RET((uint64_t)-1); }
HLE(WSARecv) { hle_set_error(10045); RET((uint64_t)-1); }
HLE(WSASend) { hle_set_error(10045); RET((uint64_t)-1); }
HLE(WSASendDisconnect) { hle_set_error(10045); RET((uint64_t)-1); }

/* ---- crypto: no certificate stores or keys ---- */
HLE(CertCreateContext) { RET(0); }
HLE(CertGetEnhancedKeyUsage) { hle_set_error(0x80092004); RET(0); }
HLE(CertGetIntendedKeyUsage) { RET(0); }
HLE(CertSetCertificateContextProperty) { RET(1); }
HLE(CryptAcquireCertificatePrivateKey) { hle_set_error(0x8009200B); RET(0); }
HLE(PFXExportCertStoreEx) { RET(0); }
HLE(NCryptFreeObject) { RET(0); }
HLE(NCryptGetProperty) { RET(0x80090029); }

/* ---- user32: dialogs, menus, accelerators (none here), drawing helpers ---- */
HLE(LoadAcceleratorsW) { RET(0x7A000001); }
HLE(LoadAcceleratorsA) { RET(0x7A000001); }
HLE(DestroyAcceleratorTable) { RET(1); }
HLE(TranslateAcceleratorW) { RET(0); }
HLE(TranslateAcceleratorA) { RET(0); }
HLE(IsDialogMessageW) { RET(0); }
HLE(CreateDialogParamW) { hle_set_error(1813); RET(0); }   /* no dialog resources: callers report and carry on */
HLE(CreateDialogIndirectParamW) { hle_set_error(1813); RET(0); }
HLE(DialogBoxIndirectParamW) { hle_set_error(1813); RET((uint64_t)-1); }
HLE(GetDlgItemTextW) { if (A3 && A4) ST16(A3, 0); RET(0); }
HLE(CreatePopupMenu) { RET(0x7A000101); }
HLE(CreateMenu) { RET(0x7A000102); }
HLE(DestroyMenu) { RET(1); }
HLE(DeleteMenu) { RET(1); }
HLE(InsertMenuItemW) { RET(1); }
HLE(AppendMenuW) { RET(1); }
HLE(TrackPopupMenu) { RET(0); }
HLE(TrackPopupMenuEx) { RET(0); }
HLE(GetSysColor)
{
    static const uint32_t col[31] = { 0xC8C8C8, 0x000000, 0xD1B499, 0xDBCDBF, 0xF0F0F0, 0xFFFFFF, 0x646464, 0x000000, 0x000000, 0x000000,
                                      0xB4B4B4, 0xFCF7F4, 0xABABAB, 0xD77800, 0xFFFFFF, 0xF0F0F0, 0xA0A0A0, 0x6D6D6D, 0x000000, 0x000000,
                                      0xFFFFFF, 0x696969, 0xE3E3E3, 0x000000, 0xE1FFFF, 0x000000, 0xCC6600, 0xEAD1B9, 0xF2E4D7, 0xD77800, 0xF0F0F0 };
    RET((uint32_t)A1 < 31 ? col[(uint32_t)A1] : 0);
}
HLE(GetSysColorBrush) { RET(0x7A000200 + ((uint32_t)A1 & 0xFF)); }
HLE(PtInRect)
{
    int32_t x = (int32_t)(uint32_t)A2, y = (int32_t)(A2 >> 32);
    RET(A1 && x >= (int32_t)LD32(A1) && x < (int32_t)LD32(A1 + 8) && y >= (int32_t)LD32(A1 + 4) && y < (int32_t)LD32(A1 + 12));
}
HLE(IntersectRect)
{
    int32_t l = (int32_t)LD32(A2) > (int32_t)LD32(A3) ? (int32_t)LD32(A2) : (int32_t)LD32(A3);
    int32_t t = (int32_t)LD32(A2 + 4) > (int32_t)LD32(A3 + 4) ? (int32_t)LD32(A2 + 4) : (int32_t)LD32(A3 + 4);
    int32_t r = (int32_t)LD32(A2 + 8) < (int32_t)LD32(A3 + 8) ? (int32_t)LD32(A2 + 8) : (int32_t)LD32(A3 + 8);
    int32_t b = (int32_t)LD32(A2 + 12) < (int32_t)LD32(A3 + 12) ? (int32_t)LD32(A2 + 12) : (int32_t)LD32(A3 + 12);
    if (l >= r || t >= b) { memset(G2H(A1), 0, 16); RET(0); return; }
    ST32(A1, (uint32_t)l); ST32(A1 + 4, (uint32_t)t); ST32(A1 + 8, (uint32_t)r); ST32(A1 + 12, (uint32_t)b);
    RET(1);
}
/* one window, no child windows; client and screen coordinates coincide */
HLE(MapWindowPoints) { RET(0); }
HLE(EnumChildWindows) { RET(0); }
HLE(FindWindowExA) { RET(0); }
HLE(FindWindowExW) { RET(0); }
HLE(FindWindowA) { RET(0); }
HLE(FindWindowW) { RET(0); }
HLE(DrawTextW) { RET(16); }
HLE(DrawTextExW) { RET(16); }
HLE(DrawIconEx) { RET(1); }
HLE(FillRect) { RET(1); }
HLE(PrintWindow) { RET(0); }
HLE(GetDCEx) { void hle_GetDC(CPU*); hle_GetDC(c); }
HLE(GetKeyboardLayoutList) { if (A1 && A2) ST64(A2, 0x04090409); RET(1); }
HLE(ActivateKeyboardLayout) { RET(0x04090409); }
HLE(AddClipboardFormatListener) { RET(1); }
HLE(RemoveClipboardFormatListener) { RET(1); }
static uint32_t next_msg = 0xC000;
HLE(RegisterWindowMessageW) { RET(next_msg++); }
HLE(RegisterWindowMessageA) { RET(next_msg++); }
HLE(GetPointerType) { if (A2) ST32(A2, 4); RET(1); }   /* PT_MOUSE */
HLE(GetPointerTouchInfo) { hle_set_error(87); RET(0); }
HLE(GetPointerPenInfo) { hle_set_error(87); RET(0); }
HLE(SetWindowTheme) { RET(0); }
/* MONITORINFOEXA: cbSize 72, the device name in ANSI */
HLE(GetMonitorInfoA)
{
    uint64_t mi = A2;
    uint32_t sz = mi ? (uint32_t)LD32(mi) : 0;
    if (sz >= 72) ST32(mi, 40);
    hle_GetMonitorInfoW(c);
    if (sz >= 72) { ST32(mi, sz); memcpy(G2H(mi + 40), "\\\\.\\DISPLAY1", 13); }
}
/* DEVMODEA: names of 32 chars where DEVMODEW has 32 wide chars */
HLE(EnumDisplaySettingsA)
{
    uint64_t dma = A3, dmw = g_calloc(220);
    ST16(dmw + 68, 220);
    R(1) = 0; R(8) = dmw;
    hle_EnumDisplaySettingsW(c);
    if (R(0) && dma) {
        memcpy(G2H(dma), "WebGPU", 7);
        memcpy(G2H(dma + 32), G2H(dmw + 64), 70);
        ST16(dma + 36, 156);
        memcpy(G2H(dma + 134), G2H(dmw + 198), 22);
    }
    g_free(dmw);
}

/* ---- gdi32: drawing goes nowhere (games draw with the GPU) ---- */
HLE(CreateCompatibleBitmap) { RET(0x7A000301); }
HLE(CreateFontW) { RET(0x7A000302); }
HLE(CreatePen) { RET(0x7A000303); }
HLE(CreateSolidBrush) { RET(0x7A000304); }
HLE(ExtTextOutW) { RET(1); }
/* bitmaps the game loads through GDI (its splash logo, window icons): the pixels are kept so GetDIBits can hand them
   back. Nothing is ever drawn with them here */
typedef struct GBmp { uint32_t w, h, stride, bits; uint16_t bpp; } GBmp;
#define GBMP_MAX 32
#define GBMP_HANDLE(i) (0x7A000400u + 4u * (uint32_t)(i))
static GBmp gbmp[GBMP_MAX];
static uint32_t bmp_row(uint32_t w, uint32_t bpp) { return ((w * bpp + 31) / 32) * 4; }
static GBmp* gbmp_of(uint64_t h)
{
    uint32_t v = (uint32_t)h;
    if (v < 0x7A000400u || v >= 0x7A000400u + 4u * GBMP_MAX || ((v - 0x7A000400u) & 3)) return NULL;
    GBmp* b = &gbmp[(v - 0x7A000400u) / 4];
    return b->w ? b : NULL;
}
/* HBITMAP CreateDIBitmap(HDC, const BITMAPINFOHEADER*, DWORD, const void*, const BITMAPINFO*, UINT) */
HLE(CreateDIBitmap)
{
    uint64_t hdr = A2, data = A4;
    if (!hdr) { RET(0); return; }
    int32_t hs = (int32_t)LD32(hdr + 8);
    uint32_t w = (uint32_t)LD32(hdr + 4), h = hs < 0 ? (uint32_t)-hs : (uint32_t)hs, bpp = (uint32_t)LD16(hdr + 14);
    if (!w || !h || !bpp || bpp > 32) { RET(0); return; }
    int slot = -1;
    for (int i = 0; i < GBMP_MAX && slot < 0; i++) if (!gbmp[i].w) slot = i;
    if (slot < 0) { RET(0); return; }
    GBmp* b = &gbmp[slot];
    b->w = w; b->h = h; b->bpp = (uint16_t)bpp; b->stride = bmp_row(w, bpp);
    b->bits = g_calloc((uint64_t)b->stride * h);
    if (!b->bits) { memset(b, 0, sizeof *b); RET(0); return; }
    if (data) memcpy(G2H(b->bits), G2H(data), (size_t)b->stride * h);
    RET(GBMP_HANDLE(slot));
}
/* BITMAP: type, width, height, width bytes, planes, bits per pixel, bits pointer */
static uint64_t bitm(uint64_t h, uint64_t cb, uint64_t o)
{
    GBmp* b = gbmp_of(h);
    if (!b || !o) return 0;
    uint64_t sz = RT_G32 ? 24 : 32;
    if (cb < sz) return 0;
    memset(G2H(o), 0, (size_t)sz);
    ST32(o + 4, b->w);
    ST32(o + 8, b->h);
    ST32(o + 12, b->stride);
    ST16(o + 16, 1);
    ST16(o + 18, b->bpp);
    if (RT_G32) ST32(o + 20, b->bits); else ST64(o + 24, b->bits);
    return sz;
}
HLE(GetObjectA) { RET(bitm(A1, A2, A3)); }
HLE(GetObjectW) { RET(bitm(A1, A2, A3)); }
/* HBITMAP bits into the caller's buffer: source rows are bottom-up as a DIB has them */
HLE(GetDIBits)
{
    GBmp* b = gbmp_of(A2);
    uint64_t out = ARG(5), bmi = ARG(6);
    uint32_t start = (uint32_t)A3, lines = (uint32_t)A4, want = bmi ? (uint32_t)LD16(bmi + 14) : 0;
    if (!b || !bmi || !RT_G32) { RET(0); return; }
    if (!want) want = 32;
    if (want != 24 && want != 32) { RET(0); return; }
    uint32_t dstrow = bmp_row(b->w, want);
    if (bmi) {
        ST32(bmi + 0, 40);
        ST32(bmi + 4, (uint32_t)(int32_t)b->w);
        ST32(bmi + 8, (uint32_t)(int32_t)b->h);
        ST16(bmi + 12, 1);
        ST16(bmi + 14, (uint16_t)want);
        ST32(bmi + 16, 0);
        ST32(bmi + 20, dstrow * b->h);
    }
    if (!lines || !out) { RET(b->h); return; }
    if (start >= b->h) { RET(0); return; }
    if (lines > b->h - start) lines = b->h - start;
    for (uint32_t y = 0; y < lines; y++) {
        const uint8_t* s = G2H(b->bits) + (size_t)b->stride * y;
        uint8_t* d = G2H(out) + (size_t)dstrow * y;
        for (uint32_t x = 0; x < b->w; x++) {
            uint8_t r = 0, g = 0, bl = 0, a = 255;
            if (b->bpp == 32) { bl = s[4 * x]; g = s[4 * x + 1]; r = s[4 * x + 2]; a = s[4 * x + 3]; }
            else if (b->bpp == 24) { bl = s[3 * x]; g = s[3 * x + 1]; r = s[3 * x + 2]; }
            else if (b->bpp == 16) { uint16_t v = (uint16_t)(s[2 * x] | (s[2 * x + 1] << 8)); r = (uint8_t)((v >> 10 & 31) * 255 / 31); g = (uint8_t)((v >> 5 & 31) * 255 / 31); bl = (uint8_t)((v & 31) * 255 / 31); }
            else if (b->bpp == 8) { bl = g = r = s[x]; }
            if (want == 32) { d[4 * x] = bl; d[4 * x + 1] = g; d[4 * x + 2] = r; d[4 * x + 3] = a; }
            else { d[3 * x] = bl; d[3 * x + 1] = g; d[3 * x + 2] = r; }
        }
    }
    RET(lines);
}
HLE(DeleteObject)
{
    GBmp* b = gbmp_of(A1);
    if (!b) { RET(1); return; }
    g_free(b->bits);
    memset(b, 0, sizeof *b);
    RET(1);
}
HLE(GetPixel) { RET(0); }
HLE(GetTextMetricsW) { if (A2) { memset(G2H(A2), 0, 60); ST32(A2, 16); ST32(A2 + 4, 13); ST32(A2 + 8, 3); ST32(A2 + 20, 7); ST32(A2 + 24, 14); ST32(A2 + 28, 400); } RET(1); }
HLE(LineTo) { RET(1); }
HLE(MoveToEx) { if (A4) { ST32(A4, 0); ST32(A4 + 4, 0); } RET(1); }
HLE(Polygon) { RET(1); }
HLE(Rectangle) { RET(1); }
HLE(RoundRect) { RET(1); }
HLE(AddFontMemResourceEx) { if (A4) ST32(A4, 1); RET(0x7A000305); }
HLE(RemoveFontMemResourceEx) { RET(1); }

/* ---- gdiplus: image decoding isn't offered ---- */
HLE(GdiplusStartup) { if (A1) ST64(A1, 1); RET(0); }
HLE(GdiplusShutdown) { RET(0); }
HLE(GdipAlloc) { RET(g_alloc(A1 ? A1 : 1)); }
HLE(GdipFree) { if (A1) g_free(A1); RET(0); }
HLE(GdipLoadImageFromStream) { if (A2) ST64(A2, 0); RET(6); }    /* NotImplemented */
HLE(GdipLoadImageFromStreamICM) { if (A2) ST64(A2, 0); RET(6); }
HLE(GdipCloneImage) { if (A2) ST64(A2, 0); RET(6); }
HLE(GdipDisposeImage) { RET(0); }
HLE(GdipCreateFromHDC) { if (A2) ST64(A2, 0); RET(6); }
HLE(GdipDeleteGraphics) { RET(0); }
HLE(GdipDrawImageRectI) { RET(6); }

/* ---- audio compression manager: the decoders Windows ships for game audio (MS ADPCM, IMA ADPCM) to 16-bit PCM, and
   PCM to PCM (8/16-bit, mono/stereo, and sample rate by linear interpolation). Encoding to ADPCM is not offered: games
   convert their own sounds to PCM, not the other way. ---- */
enum { ACMERR_NOTPOSSIBLE = 512, MMSYSERR_INVALHANDLE = 5, MMSYSERR_INVALPARAM = 11 };
typedef struct {
    int used;
    uint16_t stag, sch, sbits, salign, spb;     /* source: format tag, channels, bits, block align, samples per block */
    uint32_t srate;
    int16_t coef[32][2];                        /* MS ADPCM predictor coefficients */
    int ncoef;
    uint16_t dch, dbits, dalign;
    uint32_t drate;
} AcmStream;
static AcmStream acm_s[64];

static const int16_t MSADPCM_COEF[7][2] = { { 256, 0 }, { 512, -256 }, { 0, 0 }, { 192, 64 }, { 240, 0 }, { 460, -208 }, { 392, -232 } };
static const int16_t MSADPCM_ADAPT[16] = { 230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230 };
static const int16_t IMA_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
    1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int8_t IMA_INDEX[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
static int16_t clamp16(int v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

/* WAVEFORMATEX at w: tag, channels, rate, avg bytes, block align, bits, then cbSize and the format's extra bytes */
static int acm_read_src(AcmStream* s, uint64_t w)
{
    s->stag = (uint16_t)LD16(w); s->sch = (uint16_t)LD16(w + 2); s->srate = (uint32_t)LD32(w + 4);
    s->salign = (uint16_t)LD16(w + 12); s->sbits = (uint16_t)LD16(w + 14);
    if (!s->sch || s->sch > 2 || !s->srate) return 0;
    if (s->stag == 1) return s->sbits == 8 || s->sbits == 16;
    if (s->stag == 2) {
        /* MS ADPCM: cbSize, wSamplesPerBlock, wNumCoef, then the coefficient pairs */
        uint16_t extra = (uint16_t)LD16(w + 16);
        s->spb = extra >= 2 ? (uint16_t)LD16(w + 18) : 0;
        s->ncoef = extra >= 4 ? (int)LD16(w + 20) : 0;
        if (s->ncoef < 7 || s->ncoef > 32 || extra < 4 + 4 * s->ncoef) {
            s->ncoef = 7;
            memcpy(s->coef, MSADPCM_COEF, sizeof MSADPCM_COEF);
        } else {
            for (int i = 0; i < s->ncoef; i++) { s->coef[i][0] = (int16_t)LD16(w + 22 + 4ull * i); s->coef[i][1] = (int16_t)LD16(w + 24 + 4ull * i); }
        }
        if (!s->spb) s->spb = (uint16_t)((s->salign - 7 * s->sch) * 8 / (4 * s->sch) + 2);
        return s->salign > 7u * s->sch && s->sbits == 4;
    }
    if (s->stag == 0x11) {
        /* IMA ADPCM: cbSize, wSamplesPerBlock */
        s->spb = (uint16_t)LD16(w + 18);
        if (!s->spb) s->spb = (uint16_t)((s->salign - 4 * s->sch) * 8 / (4 * s->sch) + 1);
        return s->salign > 4u * s->sch && s->sbits == 4;
    }
    return 0;
}
static int acm_read_dst(AcmStream* s, uint64_t w)
{
    if (LD16(w) != 1) return 0;
    s->dch = (uint16_t)LD16(w + 2); s->drate = (uint32_t)LD32(w + 4); s->dbits = (uint16_t)LD16(w + 14);
    s->dalign = (uint16_t)(s->dch * s->dbits / 8);
    if (!s->dch || s->dch > 2 || (s->dbits != 8 && s->dbits != 16) || !s->drate) return 0;
    /* the ADPCM decoders keep channels and rate and give 16-bit samples, as Windows' do */
    if (s->stag != 1 && (s->dch != s->sch || s->drate != s->srate || s->dbits != 16)) return 0;
    return 1;
}

/* one MS ADPCM block to interleaved 16-bit samples; returns the frames written */
static uint32_t msadpcm_block(const AcmStream* s, const uint8_t* in, uint32_t n, int16_t* out)
{
    int ch = s->sch, pred[2], delta[2], s1[2], s2[2];
    if (n < 7u * ch) return 0;
    const uint8_t* p = in;
    for (int c = 0; c < ch; c++) pred[c] = *p++ < s->ncoef ? in[c] : 0;
    for (int c = 0; c < ch; c++) { delta[c] = (int16_t)(p[0] | p[1] << 8); p += 2; }
    for (int c = 0; c < ch; c++) { s1[c] = (int16_t)(p[0] | p[1] << 8); p += 2; }
    for (int c = 0; c < ch; c++) { s2[c] = (int16_t)(p[0] | p[1] << 8); p += 2; }
    uint32_t frames = s->spb, f = 0;
    for (int c = 0; c < ch; c++) out[c] = (int16_t)s2[c];
    for (int c = 0; c < ch; c++) out[ch + c] = (int16_t)s1[c];
    f = 2;
    uint32_t nib = 0, avail = (uint32_t)(in + n - p) * 2;
    while (f < frames && nib + (uint32_t)ch <= avail) {
        for (int c = 0; c < ch; c++, nib++) {
            int code = (p[nib >> 1] >> ((nib & 1) ? 0 : 4)) & 15;
            int sc = code & 8 ? code - 16 : code;
            int pr = (s1[c] * s->coef[pred[c]][0] + s2[c] * s->coef[pred[c]][1]) >> 8;   /* an arithmetic shift, as Windows' decoder rounds */
            int v = clamp16(pr + sc * delta[c]);
            s2[c] = s1[c]; s1[c] = v;
            delta[c] = delta[c] * MSADPCM_ADAPT[code] / 256;
            if (delta[c] < 16) delta[c] = 16;
            out[f * ch + c] = (int16_t)v;
        }
        f++;
    }
    return f;
}
/* one IMA ADPCM block: a header per channel, then 4-byte groups of eight samples per channel, low nibble first */
static uint32_t imaadpcm_block(const AcmStream* s, const uint8_t* in, uint32_t n, int16_t* out)
{
    int ch = s->sch, smp[2], idx[2];
    if (n < 4u * ch) return 0;
    for (int c = 0; c < ch; c++) {
        smp[c] = (int16_t)(in[4 * c] | in[4 * c + 1] << 8);
        idx[c] = in[4 * c + 2] > 88 ? 88 : in[4 * c + 2];
        out[c] = (int16_t)smp[c];
    }
    const uint8_t* p = in + 4 * ch;
    uint32_t frames = s->spb, f = 1, groups = (uint32_t)(in + n - p) / (4u * ch);
    for (uint32_t g = 0; g < groups && f < frames; g++) {
        for (int c = 0; c < ch; c++) {
            const uint8_t* q = p + (g * (uint32_t)ch + (uint32_t)c) * 4;
            for (int k = 0; k < 8 && f + (uint32_t)k < frames; k++) {
                int code = (q[k >> 1] >> ((k & 1) ? 4 : 0)) & 15, step = IMA_STEP[idx[c]];
                int d = step >> 3;
                if (code & 1) d += step >> 2;
                if (code & 2) d += step >> 1;
                if (code & 4) d += step;
                smp[c] = clamp16(code & 8 ? smp[c] - d : smp[c] + d);
                idx[c] += IMA_INDEX[code];
                if (idx[c] < 0) idx[c] = 0;
                if (idx[c] > 88) idx[c] = 88;
                out[(f + (uint32_t)k) * (uint32_t)ch + (uint32_t)c] = (int16_t)smp[c];
            }
        }
        f += 8;
        if (f > frames) f = frames;
    }
    return f;
}

static AcmStream* acm_get(uint64_t h) { return h >= 1 && h <= 64 && acm_s[h - 1].used ? &acm_s[h - 1] : NULL; }
/* destination bytes for n source bytes (and back), rounded the way the conversion produces them */
static uint32_t acm_dst_bytes(const AcmStream* s, uint32_t n)
{
    if (s->stag != 1) return n / s->salign * s->spb * s->dalign;
    uint64_t frames = n / (s->sch * s->sbits / 8);
    return (uint32_t)((frames * s->drate + s->srate - 1) / s->srate * s->dalign);
}
static uint32_t acm_src_bytes(const AcmStream* s, uint32_t n)
{
    if (s->stag != 1) return (n / s->dalign + s->spb - 1) / s->spb * s->salign;
    uint64_t frames = n / s->dalign;
    return (uint32_t)(frames * s->srate / s->drate * (s->sch * s->sbits / 8));
}

HLE(acmStreamOpen)
{
    uint64_t out = A1, src = A3, dst = A4;
    uint32_t flags = (uint32_t)ARG(8);
    if (out) STP(out, 0);
    if (!src || !dst) { RET(MMSYSERR_INVALPARAM); return; }
    AcmStream t;
    memset(&t, 0, sizeof t);
    if (!acm_read_src(&t, src) || !acm_read_dst(&t, dst)) { RET(ACMERR_NOTPOSSIBLE); return; }
    if (flags & 1) { RET(0); return; }               /* ACM_STREAMOPENF_QUERY */
    for (int i = 0; i < 64; i++)
        if (!acm_s[i].used) { acm_s[i] = t; acm_s[i].used = 1; if (out) STP(out, (uint64_t)i + 1); RET(0); return; }
    RET(7);                                           /* MMSYSERR_NOMEM */
}
HLE(acmStreamClose) { AcmStream* s = acm_get(A1); if (s) s->used = 0; RET(s ? 0 : MMSYSERR_INVALHANDLE); }
HLE(acmStreamSize)
{
    AcmStream* s = acm_get(A1);
    if (!s || !A3) { RET(s ? MMSYSERR_INVALPARAM : MMSYSERR_INVALHANDLE); return; }
    uint32_t n = (uint32_t)A2, r = ((uint32_t)A4 & 0xF) == 1 ? acm_src_bytes(s, n) : acm_dst_bytes(s, n);   /* ACM_STREAMSIZEF_DESTINATION */
    ST32(A3, r);
    RET(r ? 0 : ACMERR_NOTPOSSIBLE);
}
/* ACMSTREAMHEADER: cbStruct, fdwStatus, dwUser, pbSrc, cbSrcLength, cbSrcLengthUsed, dwSrcUser, pbDst, cbDstLength,
   cbDstLengthUsed, dwDstUser (the user fields and buffers pointer-sized) */
#define ASH_SRC(h) ((h) + (RT_G32 ? 12 : 16))
#define ASH_SRCLEN(h) ((h) + (RT_G32 ? 16 : 24))
#define ASH_SRCUSED(h) ((h) + (RT_G32 ? 20 : 28))
#define ASH_DST(h) ((h) + (RT_G32 ? 28 : 40))
#define ASH_DSTLEN(h) ((h) + (RT_G32 ? 32 : 48))
#define ASH_DSTUSED(h) ((h) + (RT_G32 ? 36 : 52))
HLE(acmStreamPrepareHeader) { if (!acm_get(A1) || !A2) { RET(MMSYSERR_INVALHANDLE); return; } ST32(A2 + 4, (uint32_t)LD32(A2 + 4) | 0x20000); RET(0); }
HLE(acmStreamUnprepareHeader) { if (!acm_get(A1) || !A2) { RET(MMSYSERR_INVALHANDLE); return; } ST32(A2 + 4, (uint32_t)LD32(A2 + 4) & ~0x20000u); RET(0); }
HLE(acmStreamConvert)
{
    AcmStream* s = acm_get(A1);
    uint64_t h = A2;
    if (!s || !h) { RET(MMSYSERR_INVALHANDLE); return; }
    if (!(LD32(h + 4) & 0x20000)) { RET(0x201); return; }   /* ACMERR_UNPREPARED */
    const uint8_t* in = (const uint8_t*)G2H(LDP(ASH_SRC(h)));
    uint8_t* out = (uint8_t*)G2H(LDP(ASH_DST(h)));
    uint32_t inlen = (uint32_t)LD32(ASH_SRCLEN(h)), outlen = (uint32_t)LD32(ASH_DSTLEN(h)), iu = 0, ou = 0;
    if (s->stag != 1) {
        int16_t* blk = malloc((size_t)s->spb * s->sch * 2);
        while (blk && iu + s->salign <= inlen && ou + (uint32_t)s->spb * s->dalign <= outlen) {
            uint32_t fr = s->stag == 2 ? msadpcm_block(s, in + iu, s->salign, blk) : imaadpcm_block(s, in + iu, s->salign, blk);
            memcpy(out + ou, blk, (size_t)fr * s->dalign);
            iu += s->salign; ou += fr * s->dalign;
        }
        free(blk);
    } else {
        /* PCM: each destination frame from the source position it maps to, interpolated linearly when the rate changes */
        uint32_t sfb = s->sch * s->sbits / 8, sframes = inlen / sfb, dframes = outlen / s->dalign;
        for (uint32_t f = 0; f < dframes; f++) {
            uint64_t num = (uint64_t)f * s->srate;
            uint32_t i0 = (uint32_t)(num / s->drate);
            if (i0 >= sframes) break;
            uint32_t frac = (uint32_t)(num % s->drate);
            int v[2];
            for (int c = 0; c < 2; c++) {
                int sc = c < s->sch ? c : 0, a, b;
                const uint8_t* p0 = in + (uint64_t)i0 * sfb, *p1 = in + (uint64_t)(i0 + 1 < sframes ? i0 + 1 : i0) * sfb;
                if (s->sbits == 8) { a = (p0[sc] - 128) << 8; b = (p1[sc] - 128) << 8; }
                else { a = (int16_t)(p0[2 * sc] | p0[2 * sc + 1] << 8); b = (int16_t)(p1[2 * sc] | p1[2 * sc + 1] << 8); }
                v[c] = frac ? a + (int)(((int64_t)(b - a) * frac) / s->drate) : a;
            }
            if (s->dch == 1 && s->sch == 2) v[0] = (v[0] + v[1]) / 2;
            for (int c = 0; c < s->dch; c++) {
                int x = s->dch == 2 && s->sch == 1 ? v[0] : v[c];
                if (s->dbits == 8) out[ou++] = (uint8_t)((x >> 8) + 128);
                else { out[ou++] = (uint8_t)x; out[ou++] = (uint8_t)(x >> 8); }
            }
            iu = (uint32_t)(((uint64_t)(f + 1) * s->srate + s->drate - 1) / s->drate) * sfb;
        }
        if (iu > sframes * sfb) iu = sframes * sfb;
    }
    ST32(ASH_SRCUSED(h), iu);
    ST32(ASH_DSTUSED(h), ou);
    ST32(h + 4, (uint32_t)LD32(h + 4) | 0x10000);   /* ACMSTREAMHEADER_STATUSF_DONE */
    RET(0);
}
/* the PCM format a source decodes to: ADPCM keeps channels and rate at 16 bits; PCM is offered as it is */
HLE(acmFormatSuggest)
{
    uint64_t src = A2, dst = A3;
    AcmStream t;
    memset(&t, 0, sizeof t);
    if (!src || !dst || (uint32_t)A4 < 16 || !acm_read_src(&t, src)) { RET(ACMERR_NOTPOSSIBLE); return; }
    uint16_t bits = t.stag == 1 ? t.sbits : 16;
    ST16(dst, 1); ST16(dst + 2, t.sch); ST32(dst + 4, t.srate);
    ST32(dst + 8, t.srate * t.sch * bits / 8); ST16(dst + 12, (uint16_t)(t.sch * bits / 8)); ST16(dst + 14, bits);
    if ((uint32_t)A4 >= 18) ST16(dst + 16, 0);
    RET(0);
}
/* ACM_METRIC_MAX_SIZE_FORMAT (50): the largest format structure, MS ADPCM's with its seven coefficient pairs */
HLE(acmMetrics)
{
    if ((uint32_t)A2 == 50 && A3) { ST32(A3, 50); RET(0); return; }
    if (A3) ST32(A3, 0);
    RET(ACMERR_NOTPOSSIBLE);
}
HLE(timeGetDevCaps) { if (A1 && (uint32_t)A2 >= 8) { ST32(A1, 1); ST32(A1 + 4, 1000000); } RET(0); }

/* ---- DirectSound enumeration (capture itself is in hle_dsound.c): one output device ---- */
/* as Windows does: the primary driver (NULL GUID) first, then the device under its own GUID; a FALSE return stops it.
   UE2's audio setup and the OpenAL router it loads pick their output device from this list */
static void ds_enumerate(CPU* c, int wide)
{
    static const uint8_t guid[16] = { 0x55, 0x45, 0x57, 0x41, 0x53, 0x4D, 0x44, 0x53, 0x8A, 0x10, 0x00, 0xA0, 0xC9, 0x0D, 0x53, 0x01 };
    uint64_t cb = A1, ctx = A2;
    if (!cb) { RET(0x80070057); return; }
    uint64_t g = g_calloc(16 + 3 * 128);
    if (!g) { RET(0x8007000E); return; }
    memcpy(G2H(g), guid, 16);
    const char* names[2] = { "Primary Sound Driver", "Web Audio Output" };
    for (int i = 0; i < 2; i++) {
        uint64_t desc = g + 16, mod = g + 16 + 256;
        if (wide) { utf8_to_wstr(names[i], desc, 64); utf8_to_wstr(i ? "uewasm.audio" : "", mod, 64); }
        else { strcpy((char*)G2H(desc), names[i]); strcpy((char*)G2H(mod), i ? "uewasm.audio" : ""); }
        uint64_t a[4] = { i ? g : 0, desc, mod, ctx };
        if (!(uint32_t)rt_invoke(c, cb, 4, a)) break;
    }
    g_free(g);
    RET(0);
}
HLE(DirectSoundEnumerateW) { ds_enumerate(c, 1); }
/* capture devices: with ?mic=1 the primary capture driver and the browser's microphone; none otherwise */
static void dsc_enumerate(CPU* c, int wide)
{
    static const uint8_t guid[16] = { 0x55, 0x45, 0x57, 0x41, 0x53, 0x4D, 0x49, 0x43, 0x8A, 0x10, 0x00, 0xA0, 0xC9, 0x0D, 0x53, 0x02 };
    uint64_t cb = A1, ctx = A2;
    if (!cb) { RET(0x80070057); return; }
    if (host_query_int("mic") <= 0) { RET(0); return; }
    uint64_t g = g_calloc(16 + 3 * 128);
    if (!g) { RET(0x8007000E); return; }
    memcpy(G2H(g), guid, 16);
    const char* names[2] = { "Primary Sound Capture Driver", "Web Microphone" };
    for (int i = 0; i < 2; i++) {
        uint64_t desc = g + 16, mod = g + 16 + 256;
        if (wide) { utf8_to_wstr(names[i], desc, 64); utf8_to_wstr(i ? "uewasm.mic" : "", mod, 64); }
        else { strcpy((char*)G2H(desc), names[i]); strcpy((char*)G2H(mod), i ? "uewasm.mic" : ""); }
        uint64_t a[4] = { i ? g : 0, desc, mod, ctx };
        if (!(uint32_t)rt_invoke(c, cb, 4, a)) break;
    }
    g_free(g);
    RET(0);
}
HLE(DirectSoundCaptureEnumerateW) { dsc_enumerate(c, 1); }
HLE(DirectSoundCaptureEnumerateA) { dsc_enumerate(c, 0); }
HLE(DirectSoundEnumerateA) { ds_enumerate(c, 0); }

/* ---- other graphics APIs games probe for ---- */
HLE(DXVA2CreateDirect3DDeviceManager9) { if (A1) ST32(A1, 0); if (A2) ST64(A2, 0); RET(0x80004001); }
HLE(D3D12SerializeRootSignature) { if (A3) ST64(A3, 0); if (A4) ST64(A4, 0); RET(0x80004001); }
HLE(D3D12SerializeVersionedRootSignature) { if (A2) ST64(A2, 0); if (A3) ST64(A3, 0); RET(0x80004001); }
HLE(D3DDisassemble) { if (ARG(5)) ST64(ARG(5), 0); RET(0x80004001); }

/* ---- COM helpers ---- */
static int hexv(int ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1; }
HLE(CLSIDFromString)
{
    char s[64];
    read_w(A1, s, sizeof s);
    /* {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx} */
    if (strlen(s) != 38 || s[0] != '{') { RET(0x800401F3); return; }
    uint8_t g[16]; int k = 0; uint8_t raw[16]; int nib = -1;
    for (int i = 1; i < 37 && k < 16; i++) {
        if (s[i] == '-') continue;
        int v = hexv(s[i]);
        if (v < 0) { RET(0x800401F3); return; }
        if (nib < 0) nib = v; else { raw[k++] = (uint8_t)(nib << 4 | v); nib = -1; }
    }
    if (k != 16) { RET(0x800401F3); return; }
    g[0] = raw[3]; g[1] = raw[2]; g[2] = raw[1]; g[3] = raw[0]; g[4] = raw[5]; g[5] = raw[4]; g[6] = raw[7]; g[7] = raw[6];
    memcpy(g + 8, raw + 8, 8);
    memcpy(G2H(A2), g, 16);
    RET(0);
}
HLE(CoCreateFreeThreadedMarshaler) { if (A2) ST64(A2, 0); RET(0x80004001); }
HLE(PropVariantCopy) { memcpy(G2H(A1), G2H(A2), 24); RET(0); }
HLE(PSStringFromPropertyKey) { if (A2 && A3) ST16(A2, 0); RET(0x80004001); }

/* ---- dbghelp: PE header walking works; symbols and stack walks aren't available ---- */
HLE(ImageNtHeader) { RET(A1 && LD16(A1) == 0x5A4D ? A1 + LD32(A1 + 0x3C) : 0); }
/* the data directory entry's address and size */
static uint64_t dir_entry(uint64_t base, uint32_t idx, uint64_t sizep)
{
    if (!base || LD16(base) != 0x5A4D) return 0;
    uint64_t nt = base + LD32(base + 0x3C), opt = nt + 24;
    uint32_t n = (uint32_t)LD32(opt + 108);
    if (idx >= n) return 0;
    uint32_t rva = (uint32_t)LD32(opt + 112 + 8 * idx), sz = (uint32_t)LD32(opt + 116 + 8 * idx);
    if (sizep) ST32(sizep, sz);
    return rva ? base + rva : 0;
}
HLE(ImageDirectoryEntryToData) { RET(dir_entry(A1, (uint32_t)A3, A4)); }
HLE(ImageDirectoryEntryToDataEx) { if (ARG(5)) ST64(ARG(5), 0); RET(dir_entry(A1, (uint32_t)A3, A4)); }
HLE(ImageRvaToVa) { RET(A2 + (uint32_t)A3); }
HLE(SymFromAddr) { hle_set_error(487); RET(0); }
HLE(SymFromAddrW) { hle_set_error(487); RET(0); }
HLE(SymGetLineFromAddrW64) { hle_set_error(487); RET(0); }
HLE(SymLoadModuleExW) { RET(0); }
HLE(SymLoadModuleEx) { RET(0); }
HLE(SymLoadModule64) { RET(0); }
HLE(SymUnloadModule64) { RET(1); }
HLE(SymSetSearchPathW) { RET(1); }
HLE(SymGetSearchPathW) { if (A2 && A3) ST16(A2, 0); RET(1); }
HLE(SymEnumSymbolsW) { RET(1); }
HLE(SymFromNameW) { RET(0); }
HLE(EnumerateLoadedModulesW64) { RET(1); }
HLE(EnumerateLoadedModules64) { RET(1); }
HLE(StackWalkEx) { RET(0); }
HLE(SymGetTypeInfo) { RET(0); }
HLE(SymSetContext) { RET(1); }
HLE(UnDecorateSymbolName) { char s[512]; read_a(A1, s, sizeof s); uint32_t n = (uint32_t)strlen(s); if (n + 1 > (uint32_t)A3) n = (uint32_t)A3 ? (uint32_t)A3 - 1 : 0; if (A3) { memcpy(G2H(A2), s, n); ST8(A2 + n, 0); } RET(n); }
HLE(UnDecorateSymbolNameW) { size_t n = wlen(A1); if (n + 1 > (uint32_t)A3) n = (uint32_t)A3 ? (uint32_t)A3 - 1 : 0; if (A3) { memcpy(G2H(A2), G2H(A1), 2 * n); ST16(A2 + 2 * n, 0); } RET(n); }

/* ---- newer entry points games look up with GetProcAddress ---- */
void hle_FlsGetValue(CPU*);
void hle_GetTempPathW(CPU*);
HLE(FlsGetValue2) { hle_FlsGetValue(c); }
HLE(GetTempPath2W) { hle_GetTempPathW(c); }
HLE(GetTempPath2A) { uint64_t w = g_alloc(1040); uint64_t cap = A1, out = A2; R(1) = 520; R(2) = w; hle_GetTempPathW(c); uint64_t n = R(0); if (n && n < cap) w2a(w, out, cap); g_free(w); RET(n); }
/* AppPolicy*: a desktop process (0 = the classic behaviour) */
HLE(AppPolicyGetThreadInitializationType) { if (A2) ST32(A2, 0); RET(0); }
HLE(AppPolicyGetProcessTerminationMethod) { if (A2) ST32(A2, 0); RET(0); }
HLE(AppPolicyGetWindowingModel) { if (A2) ST32(A2, 1); RET(0); }   /* ClassicDesktop */
HLE(AppPolicyGetShowDeveloperDiagnostic) { if (A2) ST32(A2, 1); RET(0); }
/* version checks pass: the reported Windows (10) is new enough for whatever is asked */
HLE(RtlGetDeviceFamilyInfoEnum) { if (A1) ST64(A1, 0x000A000047BA0000ull); if (A2) ST32(A2, 3); if (A3) ST32(A3, 1); RET(0); }   /* Windows.Desktop */
HLE(AddDllDirectory) { RET(0x7A000401); }
HLE(RemoveDllDirectory) { RET(1); }
HLE(SetDefaultDllDirectories) { RET(1); }

/* ---- input helpers ---- */
void hle_MapVirtualKeyW(CPU*);
void hle_ToUnicode(CPU*);
HLE(MapVirtualKeyExW) { hle_MapVirtualKeyW(c); }
HLE(MapVirtualKeyExA) { hle_MapVirtualKeyW(c); }
HLE(ToUnicodeEx) { hle_ToUnicode(c); }
HLE(XInputGetKeystroke) { RET(4306); }   /* ERROR_EMPTY: no queued pad keystrokes */
/* winmm joysticks (UE1/UE2's WinDrv reads its joystick this way): the browser's gamepads 0-3 as joysticks 0-3, laid
   out the way Windows presents an Xbox controller. Joystick 0 always answers (centred until a pad appears: the browser
   only reveals a pad after it is touched, later than games look); 1-3 only while connected. */
int pad_get(int i, uint16_t* buttons, uint8_t* triggers, int16_t* sticks);
static int joy_read(uint32_t id, uint32_t axes[6], uint32_t* btns, uint32_t* pov)
{
    uint16_t b = 0;
    uint8_t t[2] = { 0, 0 };
    int16_t s[4] = { 0, 0, 0, 0 };
    if (id >= 4) return 0;
    if (!pad_get((int)id, &b, t, s) && id) return 0;
    axes[0] = (uint32_t)(s[0] + 32768);                         /* X: left stick */
    axes[1] = (uint32_t)(32767 - s[1]);                         /* Y: down is positive */
    axes[2] = (uint32_t)(32767 + (t[0] - t[1]) * 128);          /* Z: left trigger up, right trigger down, as Windows does */
    axes[3] = (uint32_t)(32767 - s[3]);                         /* R: right stick Y */
    axes[4] = (uint32_t)(s[2] + 32768);                         /* U: right stick X */
    axes[5] = 32767;
    static const uint16_t map[10] = { 0x1000, 0x2000, 0x4000, 0x8000, 0x100, 0x200, 0x20, 0x10, 0x40, 0x80 };   /* A B X Y LB RB Back Start LS RS */
    *btns = 0;
    for (int i = 0; i < 10; i++) if (b & map[i]) *btns |= 1u << i;
    int up = b & 1, down = (b >> 1) & 1, left = (b >> 2) & 1, right = (b >> 3) & 1;
    int dx = right - left, dy = down - up;
    static const uint32_t dirs[3][3] = { { 31500, 0, 4500 }, { 27000, 0xFFFF, 9000 }, { 22500, 18000, 13500 } };
    *pov = dirs[dy + 1][dx + 1];
    return 1;
}
HLE(joyGetNumDevs) { RET(16); }
HLE(joyGetPosEx)
{
    uint32_t ax[6], btn, pov;
    if (!A2 || !joy_read((uint32_t)A1, ax, &btn, &pov)) { RET(167); return; }   /* JOYERR_UNPLUGGED */
    for (int i = 0; i < 6; i++) ST32(A2 + 8 + 4ull * i, ax[i]);
    ST32(A2 + 32, btn);
    uint32_t n = 0;
    for (uint32_t v = btn; v; v &= v - 1) n++;
    ST32(A2 + 36, n);
    ST32(A2 + 40, pov);
    RET(0);
}
HLE(joyGetPos)
{
    uint32_t ax[6], btn, pov;
    if (!A2 || !joy_read((uint32_t)A1, ax, &btn, &pov)) { RET(167); return; }
    ST32(A2, ax[0]); ST32(A2 + 4, ax[1]); ST32(A2 + 8, ax[2]); ST32(A2 + 12, btn & 15);
    RET(0);
}
/* JOYCAPS: ids, product name, axis ranges, buttons, polling periods, R/U/V ranges, caps, axes, buttons, registry key */
static void joy_caps(CPU* c, int wide)
{
    uint32_t ax[6], btn, pov;
    uint64_t p = A2;
    if (!p || !joy_read((uint32_t)A1, ax, &btn, &pov)) { RET(167); return; }
    uint32_t nb = wide ? 64 : 32, size = wide ? 728 : 404;
    if ((uint32_t)A3 && (uint32_t)A3 < size) size = (uint32_t)A3;
    memset(G2H(p), 0, size);
    ST16(p, 0x045E); ST16(p + 2, 0x028E);                    /* Microsoft, Xbox 360 controller */
    if (wide) utf8_to_wstr("Web Gamepad", p + 4, 32); else strcpy((char*)G2H(p + 4), "Web Gamepad");
    uint64_t q = p + 4 + nb;
    ST32(q + 4, 65535); ST32(q + 12, 65535); ST32(q + 20, 65535);     /* X, Y, Z: 0-65535 */
    ST32(q + 24, 10);                                                 /* buttons */
    ST32(q + 28, 10); ST32(q + 32, 1000);                             /* polling period, ms */
    ST32(q + 40, 65535); ST32(q + 48, 65535); ST32(q + 56, 65535);    /* R, U, V */
    ST32(q + 60, 0x01 | 0x02 | 0x04 | 0x10 | 0x40);                   /* JOYCAPS_HASZ | HASR | HASU | HASPOV | POVCTS */
    ST32(q + 64, 6); ST32(q + 68, 5); ST32(q + 72, 32);               /* max axes, axes, max buttons */
    RET(0);
}
HLE(joyGetDevCapsW) { joy_caps(c, 1); }
HLE(joyGetDevCapsA) { joy_caps(c, 0); }
HLE(joySetCapture) { RET(167); }
HLE(joyReleaseCapture) { RET(0); }
HLE(SetHandleCount) { RET(A1); }   /* obsolete: the count asked for */

/* ---- ANSI twins of wide-only APIs: a game may import either spelling, and a missing one is an
 * "unsupported" stub that fails forever (FindFirstFileExA made Stray spin). Same behaviour as the W versions. ---- */
HLE(CopyFileW); HLE(CopyFileA); HLE(CreateDirectoryA); HLE(CreateMutexExW); HLE(CreateSemaphoreExW);
HLE(OpenMutexW); HLE(OpenEventW); HLE(OpenSemaphoreW); HLE(GetDiskFreeSpaceExW); HLE(CreateDialogParamW);
HLE(CopyFileExA) { R(8) = (uint32_t)ARG(6) & 1; hle_CopyFileA(c); }
HLE(CreateDirectoryExA) { R(1) = A2; R(2) = A3; hle_CreateDirectoryA(c); }
HLE(CreateMutexExA) { hle_CreateMutexExW(c); }
HLE(CreateSemaphoreExA) { hle_CreateSemaphoreExW(c); }
HLE(OpenMutexA) { hle_OpenMutexW(c); }
HLE(OpenEventA) { hle_OpenEventW(c); }
HLE(OpenSemaphoreA) { hle_OpenSemaphoreW(c); }
HLE(GetDiskFreeSpaceExA) { hle_GetDiskFreeSpaceExW(c); }
HLE(CreateDialogParamA) { hle_CreateDialogParamW(c); }
HLE(CreateWaitableTimerExA) { hle_set_error(50); RET(0); }
/* same layout as the W one in hle_file.c: serial is A4, ARG(5) the max component length, sizes only written within */
HLE(GetVolumeInformationA)
{
    if (A2 && (uint32_t)A3) ST8(A2, 0);
    if (A4) ST32(A4, 0x1234);
    if (ARG(5)) ST32(ARG(5), 255);
    if (ARG(6)) ST32(ARG(6), 7);
    uint64_t fs = ARG(7); uint32_t fsn = (uint32_t)ARG(8);
    if (fs && fsn) { if (fsn >= 5) memcpy(G2H(fs), "NTFS", 5); else ST8(fs, 0); }
    RET(1);
}
/* length without the terminator on success, the size needed (with it) when cch is short; src and buf may be the same */
HLE(GetLongPathNameA)
{
    if (!A1) { hle_set_error(87); RET(0); return; }
    size_t n = strlen(GSTR(A1));
    uint32_t cch = (uint32_t)A3;
    if (cch <= n || !A2) { RET(n + 1); return; }
    memmove(G2H(A2), G2H(A1), n + 1);
    RET(n);
}
HLE(GetDllDirectoryA) { if ((uint32_t)A1 && A2) ST8(A2, 0); RET(0); }
HLE(SetDllDirectoryA) { RET(1); }
HLE(GetSystemWindowsDirectoryA)
{
    static const char dir[] = "C:\\Windows";
    if ((uint32_t)A2 < sizeof dir) { RET(sizeof dir); return; }
    memcpy(G2H(A1), dir, sizeof dir);
    RET(sizeof dir - 1);
}
HLE(LoadStringA) { if (A3 && A4) ST8(A3, 0); RET(0); }
STUB(RegDeleteKeyA, 0)
STUB(CreateSymbolicLinkA, 0)
STUB(CreateHardLinkA, 0)

/* ---- the rest of what Unreal Engine 2's Window.dll, WinDrv and Game.exe import: mostly the
   editor's menus and dialogs, which a game never opens, plus a few calls the game itself makes at start-up ---- */
void hle_PostThreadMessageW(CPU*);
void hle_DefWindowProcW(CPU*);
void hle_GetTextExtentPoint32W(CPU*);
void hle_StringFromGUID2(CPU*);
HLE(PostThreadMessageA) { hle_PostThreadMessageW(c); }
HLE(DefMDIChildProcW) { hle_DefWindowProcW(c); }
HLE(DefMDIChildProcA) { hle_DefWindowProcW(c); }
HLE(GetTextExtentPoint32A) { hle_GetTextExtentPoint32W(c); }
HLE(GetCursor) { RET(0x10003); }                      /* the arrow cursor's handle */
HLE(SetKeyboardState) { RET(1); }
/* GetProcessWorkingSetSize(process, SIZE_T* min, SIZE_T* max): Windows' defaults */
HLE(GetProcessWorkingSetSize) { if (A2) STP(A2, 200u << 10); if (A3) STP(A3, 1380u << 10); RET(1); }
/* global atoms: a fresh one each time (string atoms run from 0xC000) */
static uint32_t next_atom = 0xC000;
HLE(GlobalAddAtomW) { RET(next_atom < 0xFFFF ? next_atom++ : 0); }
HLE(GlobalAddAtomA) { RET(next_atom < 0xFFFF ? next_atom++ : 0); }
HLE(GlobalDeleteAtom) { RET(0); }
/* StringFromCLSID(clsid, LPOLESTR*): "{...}" in memory the caller frees with CoTaskMemFree */
HLE(StringFromCLSID)
{
    uint64_t out = A2, s = g_alloc(80);
    if (!out || !s) { RET(0x8007000E); return; }
    CPU t = *c;
    t.r[1] = A1; t.r[2] = s; t.r[8] = 39;               /* StringFromGUID2(clsid, buffer, 39), arguments as rt_hle32 widens them */
    hle_StringFromGUID2(&t);
    STP(out, s);
    RET(0);
}
HLE(DrawTextA) { RET(16); }                             /* the height of one line of text */
HLE(DrawTextExA) { RET(16); }
HLE(ExtTextOutA) { RET(1); }
HLE(DrawFocusRect) { RET(1); }
HLE(DrawEdge) { RET(1); }
HLE(SetROP2) { RET(13); }                               /* the previous mode: R2_COPYPEN */
HLE(CreateDCA) { RET(0x70003); }                        /* as CreateDCW: the screen's device context */
/* menus: none are shown, so a menu has no items and changes to it succeed */
static uint64_t next_menu = 0x7A000200;
HLE(LoadMenuW) { RET(next_menu++); }
HLE(LoadMenuA) { RET(next_menu++); }
HLE(SetMenu) { RET(1); }
HLE(GetSubMenu) { RET(0); }
HLE(GetMenuItemCount) { RET(0); }
HLE(GetMenuState) { RET(0xFFFFFFFFu); }                 /* no such item */
HLE(GetMenuItemInfoW) { RET(0); }
HLE(GetMenuItemInfoA) { RET(0); }
HLE(SetMenuItemInfoW) { RET(1); }
HLE(SetMenuItemInfoA) { RET(1); }
HLE(InsertMenuItemA) { RET(1); }
/* deferred window positions: windows here have no layout to batch */
HLE(BeginDeferWindowPos) { RET(0x7B000001); }
HLE(EndDeferWindowPos) { RET(1); }
HLE(CreateDialogIndirectParamA) { RET(0); }
HLE(GetDlgCtrlID) { RET(0); }
HLE(ChooseColorA) { RET(0); }                           /* cancelled */
HLE(Shell_NotifyIconA) { RET(1); }
HLE(Shell_NotifyIconW) { RET(1); }
