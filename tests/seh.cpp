/* MSVC exception paths: SEH (__try/__except, __finally) mixed with C++ try/catch,
   destructors during unwinding, and a second throw that travels past a C++
   frame into an outer _except_handler3 frame (the pattern Shrek 2 hits at
   startup). Every step goes to stderr so a hang says where it stopped.
   32-bit only: the runtime unwinds x86 handler chains (fs:[0]); x64 unwinding from .pdata is not implemented, so a
   64-bit build prints a skip line, as mmx.c does. Run it with `uewtest run seh --x86`. */
#include <cstdio>
#include <windows.h>

#if defined(_M_IX86)

#define TRACE(...) do { fprintf(stderr, __VA_ARGS__); fflush(stderr); } while (0)

static int steps = 0;

struct Dtor {
    int id;
    explicit Dtor(int i) : id(i) {}
    ~Dtor() { TRACE("dtor %d\n", id); }
};

static void thrower(int which)
{
    TRACE("throw %d\n", which);
    throw which;
}

/* C++ try/catch with a live object, then a second throw after the catch */
static int cxx_fn(int v)
{
    Dtor d(v);
    try {
        thrower(v);
    } catch (int e) {
        TRACE("cxx caught %d\n", e);
        steps++;
    }
    thrower(v + 100);
    return 0;
}

/* SEH frame: hands the exception on after the C++ frames gave up */
static int seh_outer(int (*fn)(int), int v)
{
    __try {
        return fn(v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        TRACE("seh caught %lx\n", (unsigned long)GetExceptionCode());
        steps++;
        return -1;
    }
}

/* __finally runs while an exception passes through */
static int seh_finally(int v)
{
    __try {
        __try {
            thrower(v);
        } __finally {
            TRACE("finally %d\n", v);
            steps++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        TRACE("finally outer caught\n");
        steps++;
        return -2;
    }
    return 0;
}

/* rethrow from a nested catch, then catch it again further out */
static int rethrow(int v)
{
    try {
        try {
            thrower(v);
        } catch (int e) {
            TRACE("rethrow %d\n", e);
            throw e + 1;
        }
    } catch (int e) {
        TRACE("outer catch %d\n", e);
        steps++;
        return v;
    }
    return 0;
}

int main()
{
    TRACE("main: cxx+seh\n");
    Dtor guard(0);
    int r = seh_outer(cxx_fn, 7);
    TRACE("seh_outer -> %d (steps %d)\n", r, steps);
    TRACE("main: finally\n");
    seh_finally(9);
    TRACE("main: rethrow\n");
    rethrow(20);
    TRACE("done, steps %d\n", steps);
    return steps == 5 ? 0 : 1;
}
#else
int main() { puts("seh: 32-bit only"); return 0; }
#endif
