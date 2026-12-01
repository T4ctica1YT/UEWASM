/* Guards in front of a recompiled binkw32.dll (RAD's Bink video). The DLL itself runs as recompiled code; these see the
   handles BinkOpen gives out and keep a call on a handle that is not one of them away from Bink.

   Unreal Engine 2 needs it: FBinkMovie::PreRender, called from the renderer's movie drawing, raises MovieEnded at a
   movie's last frame; a script that starts the next movie from that event (Shrek 2's intro) deletes the movie object
   the renderer is still drawing, and the renderer goes on to BinkCopyToBuffer with whatever now sits in the freed
   object (Shrek 2: the next movie's path, so the "handle" is the UTF-16 text "s\"). On Windows that address happens to
   hold readable non-zero bytes and Bink draws nothing useful for one frame; in guest memory it reads zeros, and Bink
   divides by the zero width. A copy from a handle Bink never gave out returns 0, as Bink does for a null handle. */
#include "host.h"

extern const char* const rt_guard_names[];
extern const uint64_t rt_guard_orig[];
extern const size_t rt_guard_count;

static uint64_t orig(const char* name)
{
    for (size_t i = 0; i < rt_guard_count; i++)
        if (!strcmp(rt_guard_names[i], name)) return rt_guard_orig[i];
    return 0;
}

/* the export behind a guard, called with the guard's own arguments */
static uint64_t pass(CPU* c, const char* name, int n)
{
    uint64_t a[12];
    for (int i = 0; i < n; i++) a[i] = (uint32_t)ARG(i + 1);
    uint64_t f = orig(name);
    return f ? rt_invoke(c, f, n, a) : 0;
}

enum { MAXH = 64 };
static uint32_t live[MAXH];
static int opened;              /* BinkOpen came through the guard: handles are known */

static int known(uint32_t h)
{
    if (!opened) return 1;
    for (int i = 0; i < MAXH; i++)
        if (live[i] == h) return 1;
    return 0;
}

static int refuse(const char* what, uint32_t h)
{
    if (!h || known(h)) return 0;
    static int said;
    if (said++ < 4) host_log("[bink] %s on %08x, not an open Bink handle (a freed movie's): skipped", what, h);
    return 1;
}

HLE(guard_BinkOpen)
{
    uint32_t h = (uint32_t)pass(c, "guard_BinkOpen", 2);
    if (h) {
        opened = 1;
        for (int i = 0; i < MAXH; i++)
            if (!live[i]) { live[i] = h; break; }
    }
    RET(h);
}

HLE(guard_BinkClose)
{
    uint32_t h = (uint32_t)A1;
    if (refuse("BinkClose", h)) { RET(0); return; }
    for (int i = 0; i < MAXH; i++)
        if (live[i] == h) live[i] = 0;
    RET(pass(c, "guard_BinkClose", 1));
}

HLE(guard_BinkCopyToBuffer)
{
    if (refuse("BinkCopyToBuffer", (uint32_t)A1)) { RET(0); return; }
    RET(pass(c, "guard_BinkCopyToBuffer", 7));
}

HLE(guard_BinkCopyToBufferRect)
{
    if (refuse("BinkCopyToBufferRect", (uint32_t)A1)) { RET(0); return; }
    RET(pass(c, "guard_BinkCopyToBufferRect", 11));
}
