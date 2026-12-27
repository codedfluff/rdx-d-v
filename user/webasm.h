/* webasm.h - runs WebAssembly: reads and checks a module, links it with what
   it imports, and calls its functions. All of version 2 but for the vector
   (SIMD) instructions; one memory. Numbers are passed in cells of 64 bits:
   an i32 or f32 is in the low half, the rest is 0. */
#pragma once
#include "rdx.h"

enum { WASM_I32 = 0x7F, WASM_I64 = 0x7E, WASM_F32 = 0x7D, WASM_F64 = 0x7C, WASM_FUNCREF = 0x70, WASM_EXTERNREF = 0x6F };
enum { WASM_FUNC, WASM_TABLE, WASM_MEMORY, WASM_GLOBAL }; /* what is imported and exported */
#define WASM_PAGE 65536
#define WASM_MOST_PAGES 32767

typedef struct WasmType WasmType;         /* one for each kind of function there is: equal ones are the same */
struct WasmType { int params, results; unsigned char *types; /* parameters, then results */ WasmType *next; };
typedef struct WasmModule WasmModule;
typedef struct WasmInstance WasmInstance;

typedef struct WasmFunc WasmFunc;         /* (also what a funcref's cell points to; 0: null) */
struct WasmFunc {
    const WasmType *type;
    WasmInstance *in;                     /* NULL: a function of the host */
    int index;
    /* cells: the arguments, then (from the first again) the results. 0, or
       WASM_THROWN. */
    int (*host)(WasmFunc *f, u64 *cells);
    void *data;                           /* the host's */
    void *code;                           /* (wasm.c's) */
};
typedef struct { unsigned min, max; int has_max; } WasmLimits;
typedef struct { unsigned char *base; u64 len; u64 room; WasmLimits limits; void *data; } WasmMemory;
typedef struct { u64 *cells; unsigned len; WasmLimits limits; int type; void *data; } WasmTable;
typedef struct { u64 v; int type, mutable; void *data; } WasmGlobal;

typedef struct { const char *module, *name; int kind, type; const WasmType *func; WasmLimits limits; int mutable; } WasmImport;
typedef struct { const char *name; int kind, index; } WasmExport;

struct WasmInstance {
    WasmModule *module;
    WasmFunc **funcs;
    WasmTable **tables;
    WasmMemory *memory;
    WasmGlobal **globals;
    unsigned char *gone;                  /* element and data segments that were dropped */
    WasmFunc *own;                        /* (those made here) */
    int tables_n, globals_n, funcs_n;
    void *data;                           /* the host's */
    int own_n;                            /* how many functions are made here */
    int hosted;                           /* its memory, tables and globals are the host's to free */
};

/* Read a module; NULL: it is none, or not a right one (why: in `error`, 160 bytes). */
WasmModule *wasm_module(const unsigned char *bytes, size_t len, char *error);
void wasm_module_free(WasmModule *m);     /* (when no instance is left) */
int wasm_imports(const WasmModule *m, const WasmImport **list);
int wasm_exports(const WasmModule *m, const WasmExport **list);
/* What an export (or import) is, in full. */
const WasmType *wasm_func_type(const WasmModule *m, int index);
void wasm_about(const WasmModule *m, int kind, int index, int *type, int *mutable, WasmLimits *limits);
/* The custom sections called `name`, one after the other: 0 past the last. */
int wasm_custom(const WasmModule *m, const char *name, int nth, const unsigned char **data, size_t *len);

enum { WASM_OK, WASM_TRAP, WASM_THROWN /* by the host */, WASM_STACK /* too deep */, WASM_STOPPED, WASM_LINK };
/* An instance with what it imports, in the module's order: WasmFunc *,
   WasmTable *, WasmMemory *, WasmGlobal *. WASM_LINK: something does not
   fit. (Something made can be in use elsewhere although this fails: *out is
   there then, too.) */
int wasm_instance(WasmModule *m, void *const *imports, WasmInstance **out, char *error);
int wasm_start(WasmInstance *in, char *error); /* its segments and its start function */
void wasm_instance_free(WasmInstance *in);

/* cells: room for the arguments and for the results. */
int wasm_call(WasmFunc *f, u64 *cells, char *error);
/* Asked now and then while something runs: must it stop? */
extern int (*wasm_stop)(void);
/* Told when a memory has grown, before anybody uses it: its bytes may be elsewhere now. */
extern void (*wasm_memory_moved)(WasmMemory *m);
/* The cells in use now (some may be references), for a garbage collector. */
void wasm_stack(u64 **from, u64 **to);

const WasmType *wasm_type(const unsigned char *params, int np, const unsigned char *results, int nr);
WasmMemory *wasm_memory_new(WasmLimits l);
long long wasm_memory_grow(WasmMemory *m, unsigned pages); /* how many there were, or -1 */
void wasm_memory_free(WasmMemory *m);
WasmTable *wasm_table_new(int type, WasmLimits l, u64 fill);
long long wasm_table_grow(WasmTable *t, unsigned more, u64 fill);
void wasm_table_free(WasmTable *t);
