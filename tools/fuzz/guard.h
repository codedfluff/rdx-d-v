/* guard.h - for the targets of tools/fuzz: says where it was when a check in
   the code stopped it or the stack ran out, also on the stack of a coroutine,
   where neither Windows nor libFuzzer looks. */
#define API __declspec(dllimport)
API void *AddVectoredExceptionHandler(unsigned, int (*)(void **));
API void *CreateFileA(const char *, unsigned, unsigned, void *, unsigned, unsigned, void *);
API int WriteFile(void *, const void *, unsigned, unsigned *, void *);
API void *GetStdHandle(unsigned);
API int TerminateProcess(void *, unsigned);
API unsigned GetEnvironmentVariableA(const char *, char *, unsigned);
API void *CreateThread(void *, u64, unsigned (*)(void *), void *, unsigned, unsigned *);
API void *OpenThread(unsigned, int, unsigned);
API unsigned GetCurrentThreadId(void);
API unsigned SuspendThread(void *);
API int GetThreadContext(void *, void *);
API void Sleep(unsigned);
API u64 GetTickCount64(void);
API void *RtlLookupFunctionEntry(u64, u64 *, void *);
API void *RtlVirtualUnwind(unsigned, u64, u64, void *, void *, void **, u64 *, void *);
void __sanitizer_symbolize_pc(void *, const char *, char *, size_t);

static const unsigned char *guard_data; /* what is being tried */
static size_t guard_size;
static volatile u64 guard_since; /* when it was begun */
static void *guard_main;

__attribute__((no_sanitize("address"))) static void guard_say(const char *what, const u64 *context) {
    static char line[4200], where[4000], path[600];
    static int again;
    if (again++) return;
    static __declspec(align(16)) u64 now[1232 / 8];
    for (int i = 0; i < 1232 / 8; i++) now[i] = context[i];
    void *err = GetStdHandle((unsigned)-12);
    unsigned done;
    int n = snprintf(line, sizeof(line), "==0==ERROR: %s\n", what);
    WriteFile(err, line, (unsigned)n, &done, 0);
    unsigned len = GetEnvironmentVariableA("FUZZ_BAD", path, sizeof(path));
    if (len && len < sizeof(path)) {
        void *f = CreateFileA(path, 0x40000000, 0, 0, 2, 0x80, 0);
        WriteFile(f, guard_data, (unsigned)guard_size, &done, 0);
    }
    for (int i = 0; i < 40; i++) {
        u64 pc = now[0xF8 / 8], base, established;
        if (pc < 0x10000) break;
        memset(where, 0, sizeof(where));
        __sanitizer_symbolize_pc((void *)(pc - (i > 0)), "0x0 in %f %s:%l", where, sizeof(where));
        for (char *one = where; *one && one < where + sizeof(where) - 1; one += strlen(one) + 1) { /* (those put into each other) */
            n = snprintf(line, sizeof(line), "    #%d %s\n", i, one);
            WriteFile(err, line, (unsigned)n, &done, 0);
        }
        void *entry = RtlLookupFunctionEntry(pc, &base, 0), *data;
        if (entry) RtlVirtualUnwind(0, base, pc, entry, now, &data, &established, 0);
        else {
            now[0xF8 / 8] = *(u64 *)now[0x98 / 8];
            now[0x98 / 8] += 8;
        }
    }
    TerminateProcess((void *)-1, 77);
}

static int guard_crashed(void **info) {
    unsigned code = *(unsigned *)info[0];
    if (code == 0xC000001D) guard_say("stopped by a check (an index outside of its array, or the program gave up)", info[1]);
    if (code == 0xC00000FD) guard_say("the stack is used up", info[1]);
    return 0;
}

static unsigned guard_watch(void *arg) { /* what takes too long, and where it is then */
    static __declspec(align(16)) u64 context[1232 / 8];
    for (;;) {
        Sleep(500);
        u64 since = guard_since; /* (read once: it becomes 0 when the try ends) */
        if (!since || GetTickCount64() - since < 8000) continue;
        SuspendThread(guard_main);
        ((unsigned *)context)[0x30 / 4] = 0x10000B;
        GetThreadContext(guard_main, context);
        guard_say("takes too long", context);
    }
}

static void guard_try(const unsigned char *data, size_t size) {
    if (!guard_main) {
        AddVectoredExceptionHandler(0, guard_crashed);
        guard_main = OpenThread(0x1FFFFF, 0, GetCurrentThreadId());
        CreateThread(0, 0, guard_watch, 0, 0, 0);
    }
    guard_data = data;
    guard_size = size;
    guard_since = GetTickCount64();
}
static void guard_done(void) { guard_since = 0; }
