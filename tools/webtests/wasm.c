/* What tools/webtests/wasm.html runs, made with
     clang --target=wasm32 -O2 -nostdlib -Wl,--no-entry,--export-table,--growable-table,--allow-undefined -Wl,-z,stack-size=8192 -o wasm.wasm wasm.c
     python -c "import base64; print(base64.b64encode(open('wasm.wasm','rb').read()).decode())" */
#define OUT(name) __attribute__((export_name(name)))
#define IN(name) __attribute__((import_module("page"), import_name(name)))
typedef unsigned u32;
typedef unsigned long long u64;
IN("tell") void tell(int a, double b, float c, u64 d);
IN("square") double square(double x);
IN("later") int later(int x);
static u32 counter;
OUT("add") int add(int a, int b) { return a + b; }
OUT("wide") u64 wide(u64 a, int by) { return (a << by) ^ 0x8000000000000001ull; }
OUT("half") float half(float x) { return x * 0.5f; }
OUT("call_out") double call_out(int n) {
    double s = 0;
    tell(-1, 0.1, 0.1f, 1ull << 63);
    for (int i = 0; i < n; i++) s += square(i);
    return s;
}
OUT("down") int down(int n) { counter++; return n ? later(n - 1) + 1 : 0; }
OUT("divide") int divide(int a, int b) { return a / b; }
OUT("peek") int peek(u32 at) { return *(volatile int *)at; }
OUT("spin") int spin(int n) { volatile int x = 0; while (n) x++; return x; }
OUT("deep") __attribute__((noinline)) int deep(int n) { return (deep(n + 1) ^ n) + 1; }
static int one(int x) { return x + 1; }
static int two(int x) { return x * 2; }
static float other(float x) { return x; }
static int (*volatile picks[])(int) = {one, two, (int (*)(int))other};
OUT("pick") int pick(int i, int x) { return picks[i](x); }
OUT("grow") int grow(int pages) { return __builtin_wasm_memory_grow(0, pages); }
static unsigned char bytes[256];
OUT("bytes") unsigned char *where(void) { return bytes; }
/* pictures: a sum over an area, and a plasma for the canvas */
OUT("crc") u32 crc(const unsigned char *p, int n) {
    u32 c = ~0u;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return ~c;
}
static u32 picture[160 * 100];
static double wave(double x) { x -= (int)(x / 6.283185307179586) * 6.283185307179586; if (x < 0) x += 6.283185307179586; x -= 3.141592653589793; double q = x * x; return -x * (1 - q / 6 * (1 - q / 20 * (1 - q / 42 * (1 - q / 72 * (1 - q / 110))))); }
OUT("paint") u32 *paint(double t) {
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 160; x++) {
            double v = wave(x * 0.06 + t) + wave(y * 0.09 - t) + wave((x + y) * 0.05 + t * 1.5) + 3;
            u32 r = (u32)(v * 42), g = (u32)(255 - v * 30), b = (u32)(128 + 40 * wave(v * 2));
            picture[y * 160 + x] = 0xFF000000u | b << 16 | g << 8 | r;
        }
    return picture;
}
