/* wasm - run a WebAssembly program (a .wasm file, as compilers make them
   for "wasm32-wasi"), or look into one.
   Usage: wasm FILE.wasm [ARGUMENTS]       run it
          wasm --info FILE.wasm            what it needs and what it offers
          wasm --call FUNCTION FILE.wasm [NUMBERS]   call one of its functions

   Such a program can only do what is offered to it here: read and write the
   terminal and the files of the current folder, read its arguments, the
   environment and the clock, get random numbers, and end. */
#include "rdx.h"
#include "webasm.h"

double atof(const char *s);
char *strdup(const char *s);

static WasmMemory *memory;
static int ended = -1; /* proc_exit's number */
static char **args;
static int args_n;

static const char *type_name(int t) { return t == WASM_I32 ? "i32" : t == WASM_I64 ? "i64" : t == WASM_F32 ? "f32" : t == WASM_F64 ? "f64" : t == WASM_FUNCREF ? "funcref" : "externref"; }

/* ---- what a program may ask for (WASI, "preview 1") ---- */

enum { E_OK = 0, E_ACCES = 2, E_BADF = 8, E_EXIST = 20, E_FAULT = 21, E_INVAL = 28, E_IO = 29, E_ISDIR = 31, E_NOENT = 44, E_NOSYS = 52, E_SPIPE = 70, E_CAPABLE = 76 };
#define FILES 64
static struct { int used, fd, folder; char path[256]; } files[FILES];
#define HERE 3 /* the descriptor of the current folder */

static void *at(u64 where, u64 n) { return (where & 0xFFFFFFFF) + n <= memory->len ? memory->base + (where & 0xFFFFFFFF) : NULL; }
static int put32(u64 where, unsigned v) {
    void *p = at(where, 4);
    if (p) memcpy(p, &v, 4);
    return p ? E_OK : E_FAULT;
}
static int put64(u64 where, u64 v) {
    void *p = at(where, 8);
    if (p) memcpy(p, &v, 8);
    return p ? E_OK : E_FAULT;
}

/* The name of a file under the folder; 0: it is not (or leads out of it). */
static int path_of(u64 folder, u64 s, u64 n, char *out) {
    const char *p = at(s, n);
    folder &= 0xFFFFFFFF;
    if (!p || folder >= FILES || !files[folder].used || !files[folder].folder || n == 0 || n > 200 || p[0] == '/') return 0;
    for (u64 i = 0; i < n; i++) if (!p[i] || (p[i] == '.' && i + 1 < n && p[i + 1] == '.' && (!i || p[i - 1] == '/') && (i + 2 == n || p[i + 2] == '/'))) return 0;
    snprintf(out, 256, "%s%s%.*s", files[folder].path, files[folder].path[0] ? "/" : "", (int)n, p);
    return 1;
}
static int list_size(char **list, int n, u64 *bytes) {
    *bytes = 0;
    for (int i = 0; i < n; i++) *bytes += strlen(list[i]) + 1;
    return n;
}
static int list_get(char **list, int n, u64 pointers, u64 text) {
    for (int i = 0; i < n; i++) {
        size_t len = strlen(list[i]) + 1;
        char *to = at(text, len);
        if (!to || put32(pointers + (u64)i * 4, (unsigned)text)) return E_FAULT;
        memcpy(to, list[i], len);
        text += len;
    }
    return E_OK;
}
static char *environment[256];
static int environment_n;

#define FN(name) static int name(u64 *c)
FN(args_sizes_get) { u64 b; int n = list_size(args, args_n, &b); return put32(c[0], (unsigned)n) | put32(c[1], (unsigned)b); }
FN(args_get) { return list_get(args, args_n, c[0], c[1]); }
FN(environ_sizes_get) { u64 b; int n = list_size(environment, environment_n, &b); return put32(c[0], (unsigned)n) | put32(c[1], (unsigned)b); }
FN(environ_get) { return list_get(environment, environment_n, c[0], c[1]); }
FN(clock_res_get) { return put64(c[1], 1000); }
FN(clock_time_get) { return put64(c[2], (unsigned)c[0] ? time_us() * 1000 : time_now() * 1000000000ull); }
FN(random_get) {
    void *p = at(c[0], (unsigned)c[1]);
    if (p) getrandom(p, (unsigned)c[1]);
    return p ? E_OK : E_FAULT;
}
FN(proc_exit) { return ended = (int)c[0] & 0xFF, -1; }
FN(sched_yield) { return (void)c, sleep_ms(0), E_OK; }
FN(not_there) { return (void)c, E_NOSYS; }

static int file_of(u64 fd) { return (fd & 0xFFFFFFFF) < FILES && files[fd].used && !files[fd].folder ? files[fd].fd : -1; }
static int pieces(u64 *c, int out) { /* fd, list, how many, where to put how much */
    int fd = file_of(c[0]);
    if (fd < 0) return E_BADF;
    u64 all = 0;
    for (unsigned i = 0; i < (unsigned)c[2]; i++) {
        unsigned *v = at(c[1] + (u64)i * 8, 8);
        void *p = v ? at(v[0], v[1]) : NULL;
        if (!p) return E_FAULT;
        if (!v[1]) continue;
        u64 want = v[1];
        i64 n = out ? fd_write(fd, p, want) : read(fd, p, want);
        if (n < 0) return E_IO;
        all += (u64)n;
        if ((u64)n < want) break;
    }
    return put32(c[3], (unsigned)all);
}
FN(fd_write_) { return pieces(c, 1); }
FN(fd_read_) { return pieces(c, 0); }
FN(fd_close_) {
    unsigned f = (unsigned)c[0];
    if (f >= FILES || !files[f].used) return E_BADF;
    if (f > 2 && !files[f].folder) close(files[f].fd);
    files[f].used = 0;
    return E_OK;
}
FN(fd_seek_) {
    int fd = file_of(c[0]);
    if (fd < 0) return E_BADF;
    if (c[0] < 3) return E_SPIPE;
    i64 r = file_seek(fd, (i64)c[1], (int)c[2]);
    return r < 0 ? E_INVAL : put64(c[3], (u64)r);
}
FN(fd_tell_) {
    int fd = file_of(c[0]);
    if (fd < 0) return E_BADF;
    i64 r = file_seek(fd, 0, 1);
    return r < 0 ? E_SPIPE : put64(c[1], (u64)r);
}
FN(fd_fdstat_get) {
    unsigned f = (unsigned)c[0];
    unsigned char *p = at(c[1], 24);
    if (f >= FILES || !files[f].used) return E_BADF;
    if (!p) return E_FAULT;
    memset(p, 0, 24);
    p[0] = files[f].folder ? 3 : f < 3 ? 2 : 4; /* folder, terminal, file */
    memset(p + 8, 0xFF, 16);
    if (f < 3) p[8] &= (unsigned char)~0x24; /* (no seeking) */
    return E_OK;
}
FN(fd_prestat_get) {
    unsigned char *p = at(c[1], 8);
    if ((unsigned)c[0] != HERE) return E_BADF;
    if (!p) return E_FAULT;
    memset(p, 0, 8);
    p[4] = 1;
    return E_OK;
}
FN(fd_prestat_dir_name) {
    char *p = at(c[1], 1);
    if ((unsigned)c[0] != HERE) return E_BADF;
    if (!p || (unsigned)c[2] < 1) return E_FAULT;
    *p = '.';
    return E_OK;
}
static int stat_out(u64 where, const file_info *i) {
    unsigned char *p = at(where, 64);
    if (!p) return E_FAULT;
    memset(p, 0, 64);
    p[16] = i->kind == KIND_FOLDER ? 3 : 4;
    u64 v = 1, t = i->changed * 1000000000ull;
    memcpy(p + 24, &v, 8);
    v = (u64)i->size;
    memcpy(p + 32, &v, 8);
    for (int k = 40; k < 64; k += 8) memcpy(p + k, &t, 8);
    return E_OK;
}
FN(fd_filestat_get) {
    unsigned f = (unsigned)c[0];
    file_info i;
    if (f >= FILES || !files[f].used) return E_BADF;
    memset(&i, 0, sizeof(i));
    if (f > 2 && file_look(files[f].path[0] ? files[f].path : ".", &i, 1) != 0) return E_IO;
    return stat_out(c[1], &i);
}
FN(path_filestat_get) {
    char path[256];
    file_info i;
    if (!path_of(c[0], c[2], (unsigned)c[3], path)) return E_CAPABLE;
    if (file_look(path, &i, 1) != 0) return E_NOENT;
    return stat_out(c[4], &i);
}
FN(path_open) { /* folder, how links are followed, path, length, how to open, rights, rights, flags, where to put it */
    char path[256];
    int flags = (int)c[4], f = 4;
    file_info i;
    if (!path_of(c[0], c[2], (unsigned)c[3], path)) return E_CAPABLE;
    int there = file_look(path, &i, 1) == 0, write = (c[5] & 0x40) != 0;
    while (f < FILES && files[f].used) f++;
    if (f == FILES) return E_IO;
    if (there && flags & 4) return E_EXIST;
    if (!there && !(flags & 1)) return E_NOENT;
    if (!(there && i.kind == KIND_FOLDER)) {
        if (flags & 2) return E_NOENT;
        int fd = open(path, !write ? OPEN_READ : c[7] & 1 ? OPEN_APPEND : flags & 8 || !there ? OPEN_WRITE : OPEN_CHANGE);
        if (fd < 0) return E_ACCES;
        files[f].fd = fd;
    }
    files[f].used = 1;
    files[f].folder = there && i.kind == KIND_FOLDER;
    snprintf(files[f].path, sizeof(files[f].path), "%s", path);
    return put32(c[8], (unsigned)f);
}
FN(path_create_directory) {
    char path[256];
    return !path_of(c[0], c[1], (unsigned)c[2], path) ? E_CAPABLE : mkdir(path) ? E_IO : E_OK;
}
FN(path_unlink_file) {
    char path[256];
    return !path_of(c[0], c[1], (unsigned)c[2], path) ? E_CAPABLE : file_delete(path) ? E_NOENT : E_OK;
}

static const struct { const char *name; int (*fn)(u64 *); const char *type; } WASI[] = { /* (i: i32, l: i64) */
    {"args_get", args_get, "ii"}, {"args_sizes_get", args_sizes_get, "ii"}, {"environ_get", environ_get, "ii"}, {"environ_sizes_get", environ_sizes_get, "ii"},
    {"clock_res_get", clock_res_get, "ii"}, {"clock_time_get", clock_time_get, "ili"}, {"random_get", random_get, "ii"}, {"proc_exit", proc_exit, "i"}, {"sched_yield", sched_yield, ""},
    {"fd_write", fd_write_, "iiii"}, {"fd_read", fd_read_, "iiii"}, {"fd_close", fd_close_, "i"}, {"fd_seek", fd_seek_, "ilii"}, {"fd_tell", fd_tell_, "ii"},
    {"fd_fdstat_get", fd_fdstat_get, "ii"}, {"fd_prestat_get", fd_prestat_get, "ii"}, {"fd_prestat_dir_name", fd_prestat_dir_name, "iii"}, {"fd_filestat_get", fd_filestat_get, "ii"},
    {"path_filestat_get", path_filestat_get, "iiiii"}, {"path_open", path_open, "iiiiillii"}, {"path_create_directory", path_create_directory, "iii"}, {"path_unlink_file", path_unlink_file, "iii"}};
#define WASI_N ((int)(sizeof(WASI) / sizeof(WASI[0])))

static int wasi_call(WasmFunc *f, u64 *cells) {
    if (!memory) return WASM_THROWN;
    int r = (f->index < 0 ? not_there : WASI[f->index].fn)(cells);
    if (ended >= 0) return WASM_THROWN;
    cells[0] = (unsigned)r;
    return 0;
}
static int nobody(WasmFunc *f, u64 *cells) {
    (void)cells;
    eprintf("wasm: the program needs %s, which is not here\n", (const char *)f->data);
    return WASM_THROWN;
}

/* What it imports: from WASI, or something that ends the program once it is used. */
static void *provide(const WasmImport *p) {
    static char name[128];
    snprintf(name, sizeof(name), "%.50s.%.60s", p->module, p->name);
    if (p->kind == WASM_FUNC) {
        WasmFunc *f = calloc(1, sizeof(WasmFunc));
        f->type = p->func, f->host = nobody, f->data = strdup(name), f->index = -1;
        if (!strncmp(p->module, "wasi_", 5)) {
            f->host = wasi_call;
            for (int i = 0; i < WASI_N; i++) {
                if (strcmp(WASI[i].name, p->name)) continue;
                int n = (int)strlen(WASI[i].type), fits = n == p->func->params;
                for (int k = 0; fits && k < n; k++) fits = p->func->types[k] == (WASI[i].type[k] == 'l' ? WASM_I64 : WASM_I32);
                if (fits) f->index = i;
            }
        }
        return f;
    }
    if (p->kind == WASM_MEMORY) return wasm_memory_new(p->limits);
    if (p->kind == WASM_TABLE) return wasm_table_new(p->type, p->limits, 0);
    WasmGlobal *g = calloc(1, sizeof(WasmGlobal));
    g->type = p->type, g->mutable = p->mutable;
    return g;
}

/* ---- numbers from and to text ---- */

static u64 cell_from(const char *s, int type) {
    if (!strncmp(s, "bits:", 5)) { /* (as they are) */
        u64 v = 0;
        for (s += 5; *s; s++) v = v << 4 | (unsigned)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
        return v;
    }
    if (type == WASM_F32 || type == WASM_F64) {
        double d = atof(s);
        float f = (float)d;
        u64 v = 0;
        if (type == WASM_F32) memcpy(&v, &f, 4);
        else memcpy(&v, &d, 8);
        return v;
    }
    int minus = *s == '-';
    u64 v = 0;
    for (s += minus; *s >= '0' && *s <= '9'; s++) v = v * 10 + (u64)(*s - '0');
    v = minus ? 0 - v : v;
    return type == WASM_I32 ? (unsigned)v : v;
}
static void cell_print(u64 v, int type, int bits) {
    float f;
    double d;
    memcpy(&f, &v, 4), memcpy(&d, &v, 8);
    if (bits) printf(type == WASM_F32 && f != f ? "nan" : type == WASM_F64 && d != d ? "nan" : "%llx", v);
    else if (type == WASM_I32) printf("%d", (int)v);
    else if (type == WASM_I64) printf("%lld", (i64)v);
    else printf("%g", type == WASM_F32 ? (double)f : d);
}

static const WasmExport *find(WasmModule *m, const char *name, int kind) {
    const WasmExport *e;
    int n = wasm_exports(m, &e);
    for (int i = 0; i < n; i++) if (e[i].kind == kind && !strcmp(e[i].name, name)) return &e[i];
    return NULL;
}

static int call(WasmInstance *in, WasmFunc *f, char **given, int n, int bits) {
    (void)in;
    char error[160] = "";
    if (n != f->type->params) return eprintf("wasm: it takes %d numbers\n", f->type->params), 1;
    u64 *cells = calloc((size_t)(f->type->params + f->type->results) + 1, 8);
    for (int i = 0; i < n; i++) cells[i] = cell_from(given[i], f->type->types[i]);
    int s = wasm_call(f, cells, error);
    if (s) printf("%s: %s", bits ? "trap" : "it failed", error);
    for (int i = 0; !s && i < f->type->results; i++) {
        if (i) printf(" ");
        cell_print(cells[i], f->type->types[f->type->params + i], bits);
    }
    printf("\n");
    free(cells);
    return s != 0;
}

/* (for tests) Calls, one a line: FUNCTION NUMBERS */
static void calls(WasmModule *m, WasmInstance *in, char *text) {
    while (*text) {
        char *word[64], *end = text;
        int n = 0;
        while (*end && *end != '\n') end++;
        char *next = *end ? end + 1 : end;
        *end = 0;
        for (char *p = text; *p && n < 64;) {
            while (*p == ' ' || *p == '\r') *p++ = 0;
            if (*p) word[n++] = p;
            while (*p && *p != ' ' && *p != '\r') p++;
        }
        const WasmExport *e = n ? find(m, word[0], WASM_FUNC) : NULL;
        if (e) call(in, in->funcs[e->index], word + 1, n - 1, 1);
        else if (n) printf("no function %s\n", word[0]);
        text = next;
    }
}

static int info(WasmModule *m) {
    static const char *const KINDS[] = {"function", "table", "memory", "global"};
    const WasmImport *in;
    const WasmExport *out;
    int n = wasm_imports(m, &in), k = wasm_exports(m, &out);
    for (int i = 0; i < n; i++) printf("needs   %-9s %s.%s\n", KINDS[in[i].kind], in[i].module, in[i].name);
    for (int i = 0; i < k; i++) {
        printf("offers  %-9s %s", KINDS[out[i].kind], out[i].name);
        if (out[i].kind == WASM_FUNC) {
            const WasmType *t = wasm_func_type(m, out[i].index);
            printf("(");
            for (int j = 0; j < t->params; j++) printf("%s%s", j ? ", " : "", type_name(t->types[j]));
            printf(")");
            for (int j = 0; j < t->results; j++) printf("%s%s", j ? ", " : " -> ", type_name(t->types[t->params + j]));
        }
        printf("\n");
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *function = NULL, *batch = NULL;
    int about = 0, k = 1;
    for (; k < argc && !strncmp(argv[k], "--", 2); k++) {
        if (!strcmp(argv[k], "--info")) about = 1;
        else if (!strcmp(argv[k], "--call") && k + 1 < argc) function = argv[++k];
        else if (!strcmp(argv[k], "--calls") && k + 1 < argc) batch = argv[++k];
        else break;
    }
    if (k >= argc) return eprintf("usage: wasm [--info | --call FUNCTION] FILE.wasm [ARGUMENTS]\n"), 2;
    file_info i;
    if (file_look(argv[k], &i, 1) != 0 || i.kind == KIND_FOLDER) return eprintf("wasm: there is no file %s\n", argv[k]), 1;
    char error[160], *bytes = malloc((size_t)i.size + 1);
    if (!bytes || file_read(argv[k], bytes, (size_t)i.size) != (i64)i.size) return eprintf("wasm: %s cannot be read\n", argv[k]), 1;
    WasmModule *m = wasm_module((unsigned char *)bytes, (size_t)i.size, error);
    free(bytes);
    if (!m) return (batch ? printf : eprintf)("wasm: %s is not a WebAssembly program: %s\n", argv[k], error), 1;
    if (about) return info(m);
    const WasmImport *want;
    int n = wasm_imports(m, &want);
    void **imports = calloc((size_t)n + 1, sizeof(void *));
    for (int j = 0; j < n; j++) if (!(imports[j] = provide(&want[j]))) return eprintf("wasm: not enough memory\n"), 1;
    args = argv + k, args_n = argc - k;
    static char entries[256][300];
    while (environment_n < 256 && env_entry(environment_n, entries[environment_n], 300) >= 0) environment[environment_n] = entries[environment_n], environment_n++;
    for (int j = 0; j < 3; j++) files[j].used = 1, files[j].fd = j;
    files[HERE].used = files[HERE].folder = 1;
    WasmInstance *in;
    if (wasm_instance(m, imports, &in, error)) return eprintf("wasm: %s\n", error), 1;
    memory = in->memory;
    int s = wasm_start(in, error);
    if (!s && (function || batch)) {
        if (batch) {
            char *text = file_look(batch, &i, 1) == 0 ? calloc((size_t)i.size + 1, 1) : NULL;
            if (!text || file_read(batch, text, (size_t)i.size) < 0) return 1;
            calls(m, in, text);
            return 0;
        }
        const WasmExport *e = find(m, function, WASM_FUNC);
        if (!e) return eprintf("wasm: it has no function %s\n", function), 1;
        return call(in, in->funcs[e->index], argv + k + 1, argc - k - 1, 0);
    }
    const WasmExport *start = find(m, "_start", WASM_FUNC);
    if (!s && !start) return eprintf("wasm: it is a library, not a program (see: wasm --info %s)\n", argv[k]), 1;
    u64 none[1] = {0};
    if (!s) s = wasm_call(in->funcs[start->index], none, error);
    if (ended >= 0) return ended;
    if (s == WASM_THROWN) return 1;
    if (s) return eprintf("wasm: the program failed: %s\n", error), 1;
    return 0;
}
