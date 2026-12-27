/* softgl.c - the web's OpenGL without a graphics card; see softgl.h. This
   half keeps the state: objects, formats, buffers, textures, framebuffers,
   programs. The drawing is in softgl_draw.h, the shaders' part in glsl.c. */
#include "softgl.h"

double pow(double x, double y);
char *strdup(const char *s);

static int texture_ready(Gl *g, GlTextureObj *t, const GlSampling *s, int *base, int *last);
#define GLSL_VECTORS_ONLY
#include "glsl_run.h"
#include "softgl_draw.h"

enum { BAD_ENUM = 0x500, BAD_VALUE, BAD_OPERATION, NO_MEMORY = 0x505, BAD_FRAMEBUFFER };
void gl_fail(Gl *g, int error) { if (!g->error) g->error = error; }
int gl_error(Gl *g) { int e = g->error; g->error = 0; return e; }

/* ---- objects ---- */

static const size_t SIZES[] = {0, sizeof(GlBuffer), sizeof(GlTextureObj), sizeof(GlRenderbuffer), sizeof(GlFramebuffer), sizeof(GlShader), sizeof(GlProgram), sizeof(GlVao), sizeof(GlSampler), sizeof(GlQuery), sizeof(GlSync), sizeof(GlFeedback)};
static void sampling_new(GlSampling *s) { *s = (GlSampling){0x2702, 0x2601, {0x2901, 0x2901, 0x2901}, 0, 0x203, -1000, 1000}; }
static void vao_new(GlVao *v) { for (int i = 0; i < 16; i++) v->a[i].size = 4, v->a[i].type = 0x1406; }
static void framebuffer_new(GlFramebuffer *f) { f->draw[0] = 0x8CE0, f->draws = 1, f->read = 0x8CE0; }

void *gl_make(Gl *g, int kind) {
    GlObj *o = calloc(1, SIZES[kind]);
    if (!o) return gl_fail(g, NO_MEMORY), NULL;
    o->kind = kind, o->refs = 1, o->gl = g;
    o->next = g->objects, o->back = &g->objects;
    if (g->objects) g->objects->back = &o->next;
    g->objects = o;
    if (kind == GO_TEXTURE) sampling_new(&((GlTextureObj *)o)->s), ((GlTextureObj *)o)->most = 1000;
    if (kind == GO_SAMPLER) sampling_new(&((GlSampler *)o)->s);
    if (kind == GO_VAO) vao_new((GlVao *)o);
    if (kind == GO_FRAMEBUFFER) framebuffer_new((GlFramebuffer *)o);
    return o;
}
static void image_free(GlImage *m) { free(m->px), free(m->stencil), memset(m, 0, sizeof(*m)); }
static void code_drop(GlCode *c) { if (c && --c->refs == 0) glsl_free(c->s), free(c); }
static void attachment_clear(GlAttachment *a) { gl_drop(a->t), gl_drop(a->r), memset(a, 0, sizeof(*a)); }
static void program_clear(GlProgram *p) { /* what linking made */
    for (int i = 0; i < 2; i++) code_drop(p->code[i]), p->code[i] = NULL, free(p->memory[i]), p->memory[i] = NULL;
    free(p->uniforms), free(p->attribs), free(p->vary), free(p->caught);
    p->uniforms = NULL, p->attribs = NULL, p->vary = NULL, p->caught = NULL;
    p->uniforms_n = p->locations = p->blocks_n = p->attribs_n = p->vary_n = p->caught_n = p->caught_words = p->linked = 0;
}
int (*gl_stop)(void);
void (*gl_gone)(GlObj *o);
void gl_drop(void *what) {
    GlObj *o = what;
    if (!o || --o->refs > 0) return;
    if (o->js && gl_gone) gl_gone(o);
    switch (o->kind) {
    case GO_BUFFER: free(((GlBuffer *)o)->data); break;
    case GO_TEXTURE: for (int i = 0; i < 6 * GL_LEVELS; i++) image_free(&((GlTextureObj *)o)->img[i / GL_LEVELS][i % GL_LEVELS]); break;
    case GO_RENDERBUFFER: image_free(&((GlRenderbuffer *)o)->img); break;
    case GO_FRAMEBUFFER: {
        GlFramebuffer *f = (GlFramebuffer *)o;
        for (int i = 0; i < 8; i++) attachment_clear(&f->color[i]);
        attachment_clear(&f->depth), attachment_clear(&f->stencil);
        break;
    }
    case GO_SHADER: free(((GlShader *)o)->source), free(((GlShader *)o)->log), code_drop(((GlShader *)o)->code); break;
    case GO_PROGRAM: {
        GlProgram *p = (GlProgram *)o;
        program_clear(p);
        gl_drop(p->shader[0]), gl_drop(p->shader[1]);
        for (int i = 0; i < p->feedback_n; i++) free(p->feedback[i]);
        free(p->feedback), free(p->log);
        break;
    }
    case GO_VAO: for (int i = 0; i < 16; i++) gl_drop(((GlVao *)o)->a[i].buffer); gl_drop(((GlVao *)o)->elements); break;
    case GO_FEEDBACK: for (int i = 0; i < 4; i++) gl_drop(((GlFeedback *)o)->to[i].b); gl_drop(((GlFeedback *)o)->general), gl_drop(((GlFeedback *)o)->program); break;
    }
    if (o->back) {
        *o->back = o->next;
        if (o->next) o->next->back = o->back;
        free(o);
    }
}
static void hold(void *slot, void *what) {
    GlObj **s = slot, *was = *s;
    if (what) ((GlObj *)what)->refs++, ((GlObj *)what)->bound = 1;
    *s = what;
    gl_drop(was);
}

void gl_delete(Gl *g, GlObj *o) {
    if (!o || o->deleted) return;
    o->deleted = 1;
    switch (o->kind) {
    case GO_BUFFER: {
        GlBuffer **at[] = {&g->array, &g->copy_read, &g->copy_write, &g->pack, &g->unpack, &g->uniform, &g->vao->elements, &g->feedback->general};
        for (int i = 0; i < 8; i++) if ((GlObj *)*at[i] == o) hold(at[i], NULL);
        for (int i = 0; i < 24; i++) if ((GlObj *)g->uniforms[i].b == o) hold(&g->uniforms[i].b, NULL);
        for (int i = 0; i < 4; i++) if ((GlObj *)g->feedback->to[i].b == o) hold(&g->feedback->to[i].b, NULL);
        for (int i = 0; i < 16; i++) if ((GlObj *)g->vao->a[i].buffer == o) hold(&g->vao->a[i].buffer, NULL);
        break;
    }
    case GO_TEXTURE: case GO_RENDERBUFFER:
        for (int d = 0; d < 4; d++) for (int i = 0; i < 32; i++) if ((GlObj *)g->bound[d][i] == o) hold(&g->bound[d][i], NULL);
        if ((GlObj *)g->renderbuffer == o) hold(&g->renderbuffer, NULL);
        for (int k = 0; k < 2; k++) {
            GlFramebuffer *f = k ? g->read : g->draw;
            if (f == &g->screen) continue;
            for (int i = 0; i < 10; i++) {
                GlAttachment *a = i < 8 ? &f->color[i] : i == 8 ? &f->depth : &f->stencil;
                if ((GlObj *)a->t == o || (GlObj *)a->r == o) attachment_clear(a);
            }
        }
        break;
    case GO_FRAMEBUFFER:
        if ((GlObj *)g->draw == o) hold(&g->draw, &g->screen);
        if ((GlObj *)g->read == o) hold(&g->read, &g->screen);
        break;
    case GO_VAO: if ((GlObj *)g->vao == o) gl_bind_vao(g, NULL); break;
    case GO_SAMPLER: for (int i = 0; i < 32; i++) if ((GlObj *)g->sampler[i] == o) hold(&g->sampler[i], NULL); break;
    case GO_QUERY: for (int i = 0; i < 2; i++) if ((GlObj *)g->query[i] == o) hold(&g->query[i], NULL); break;
    case GO_FEEDBACK: if ((GlObj *)g->feedback == o) gl_bind_feedback(g, NULL); break;
    }
    gl_drop(o);
}

/* ---- formats ---- */

#define N8 GS_RGBA8
static const GlFormat FORMATS[] = {
    /* id, format, type, kept as, channels, srgb, renders (2: with an extension), filters (2: with one), bits */
    {0x8058, 0x1908, 0x1401, N8, 15, 0, 1, 1, 8, 8, 8, 8, 0, 0, 0}, {0x8051, 0x1907, 0x1401, N8, 7, 0, 1, 1, 8, 8, 8, 0, 0, 0, 0}, {0x822B, 0x8227, 0x1401, N8, 3, 0, 1, 1, 8, 8, 0, 0, 0, 0, 0}, {0x8229, 0x1903, 0x1401, N8, 1, 0, 1, 1, 8, 0, 0, 0, 0, 0, 0},
    {0x8D62, 0x1907, 0x8363, N8, 7, 0, 1, 1, 5, 6, 5, 0, 0, 0, 0}, {0x8056, 0x1908, 0x8033, N8, 15, 0, 1, 1, 4, 4, 4, 4, 0, 0, 0}, {0x8057, 0x1908, 0x8034, N8, 15, 0, 1, 1, 5, 5, 5, 1, 0, 0, 0},
    {0x8C41, 0x1907, 0x1401, N8, 7, 1, 0, 1, 8, 8, 8, 0, 0, 0, 0}, {0x8C43, 0x1908, 0x1401, N8, 15, 1, 1, 1, 8, 8, 8, 8, 0, 0, 0},
    {0x1906, 0x1906, 0x1401, N8, 8, 0, 0, 1, 0, 0, 0, 8, 0, 0, 0}, {0x1909, 0x1909, 0x1401, N8, 7, 0, 0, 1, 8, 0, 0, 0, 0, 0, 0}, {0x190A, 0x190A, 0x1401, N8, 15, 0, 0, 1, 8, 0, 0, 8, 0, 0, 0},
    {0x8F94, 0x1903, 0x1400, GS_FLOAT, 1, 0, 0, 1, 8, 0, 0, 0, 0, 0, 1}, {0x8F95, 0x8227, 0x1400, GS_FLOAT, 3, 0, 0, 1, 8, 8, 0, 0, 0, 0, 1}, {0x8F96, 0x1907, 0x1400, GS_FLOAT, 7, 0, 0, 1, 8, 8, 8, 0, 0, 0, 1}, {0x8F97, 0x1908, 0x1400, GS_FLOAT, 15, 0, 0, 1, 8, 8, 8, 8, 0, 0, 1},
    {0x8059, 0x1908, 0x8368, GS_FLOAT, 15, 0, 1, 1, 10, 10, 10, 2, 0, 0, 0}, {0x8C3A, 0x1907, 0x8C3B, GS_FLOAT, 7, 0, 2, 1, 11, 11, 10, 0, 0, 0, 0}, {0x8C3D, 0x1907, 0x8C3E, GS_FLOAT, 7, 0, 0, 1, 9, 9, 9, 0, 0, 0, 0},
    {0x822D, 0x1903, 0x140B, GS_FLOAT, 1, 0, 2, 1, 16, 0, 0, 0, 0, 0, 0}, {0x822F, 0x8227, 0x140B, GS_FLOAT, 3, 0, 2, 1, 16, 16, 0, 0, 0, 0, 0}, {0x881B, 0x1907, 0x140B, GS_FLOAT, 7, 0, 0, 1, 16, 16, 16, 0, 0, 0, 0}, {0x881A, 0x1908, 0x140B, GS_FLOAT, 15, 0, 2, 1, 16, 16, 16, 16, 0, 0, 0},
    {0x822E, 0x1903, 0x1406, GS_FLOAT, 1, 0, 2, 2, 32, 0, 0, 0, 0, 0, 0}, {0x8230, 0x8227, 0x1406, GS_FLOAT, 3, 0, 2, 2, 32, 32, 0, 0, 0, 0, 0}, {0x8815, 0x1907, 0x1406, GS_FLOAT, 7, 0, 0, 2, 32, 32, 32, 0, 0, 0, 0}, {0x8814, 0x1908, 0x1406, GS_FLOAT, 15, 0, 2, 2, 32, 32, 32, 32, 0, 0, 0},
    {0x81A5, 0x1902, 0x1403, GS_DEPTH, 0, 0, 1, 0, 0, 0, 0, 0, 16, 0, 0}, {0x81A6, 0x1902, 0x1405, GS_DEPTH, 0, 0, 1, 0, 0, 0, 0, 0, 24, 0, 0}, {0x8CAC, 0x1902, 0x1406, GS_DEPTH, 0, 0, 1, 0, 0, 0, 0, 0, 32, 0, 0}, {0x88F0, 0x84F9, 0x84FA, GS_DEPTH, 0, 0, 1, 0, 0, 0, 0, 0, 24, 8, 0},
    {0x8CAD, 0x84F9, 0x8DAD, GS_DEPTH, 0, 0, 1, 0, 0, 0, 0, 0, 32, 8, 0}, {0x8D48, 0x1802, 0x1401, GS_STENCIL, 0, 0, 1, 0, 0, 0, 0, 0, 0, 8, 0},
#define WHOLE(i8, u8, i16, u16, i32, u32, f, c, a, b_, c_, d_) \
    {i8, f, 0x1400, GS_INT, c, 0, 1, 0, a * 8, b_ * 8, c_ * 8, d_ * 8, 0, 0, 0}, {u8, f, 0x1401, GS_UINT, c, 0, 1, 0, a * 8, b_ * 8, c_ * 8, d_ * 8, 0, 0, 0}, {i16, f, 0x1402, GS_INT, c, 0, 1, 0, a * 16, b_ * 16, c_ * 16, d_ * 16, 0, 0, 0}, \
    {u16, f, 0x1403, GS_UINT, c, 0, 1, 0, a * 16, b_ * 16, c_ * 16, d_ * 16, 0, 0, 0}, {i32, f, 0x1404, GS_INT, c, 0, 1, 0, a * 32, b_ * 32, c_ * 32, d_ * 32, 0, 0, 0}, {u32, f, 0x1405, GS_UINT, c, 0, 1, 0, a * 32, b_ * 32, c_ * 32, d_ * 32, 0, 0, 0}
    WHOLE(0x8231, 0x8232, 0x8233, 0x8234, 0x8235, 0x8236, 0x8D94, 1, 1, 0, 0, 0), WHOLE(0x8237, 0x8238, 0x8239, 0x823A, 0x823B, 0x823C, 0x8228, 3, 1, 1, 0, 0),
    WHOLE(0x8D8F, 0x8D7D, 0x8D89, 0x8D77, 0x8D83, 0x8D71, 0x8D98, 7, 1, 1, 1, 0), WHOLE(0x8D8E, 0x8D7C, 0x8D88, 0x8D76, 0x8D82, 0x8D70, 0x8D99, 15, 1, 1, 1, 1),
    {0x906F, 0x8D99, 0x8368, GS_UINT, 15, 0, 1, 0, 10, 10, 10, 2, 0, 0, 0},
    /* (the first web version with floats, by their own numbers) */
    {-1, 0x1908, 0x1406, GS_FLOAT, 15, 0, 2, 2, 32, 32, 32, 32, 0, 0, 0}, {-2, 0x1907, 0x1406, GS_FLOAT, 7, 0, 0, 2, 32, 32, 32, 0, 0, 0, 0}, {-3, 0x1906, 0x1406, GS_FLOAT, 8, 0, 0, 2, 0, 0, 0, 32, 0, 0, 0}, {-4, 0x1909, 0x1406, GS_FLOAT, 7, 0, 0, 2, 32, 0, 0, 0, 0, 0, 0}, {-5, 0x190A, 0x1406, GS_FLOAT, 15, 0, 0, 2, 32, 0, 0, 32, 0, 0, 0}};
#define FORMATS_N ((int)(sizeof(FORMATS) / sizeof(FORMATS[0])))
const GlFormat *gl_format_id(int id) {
    for (int i = 0; i < FORMATS_N; i++) if (FORMATS[i].id == id) return &FORMATS[i];
    return NULL;
}

static int type_bytes(int type) { /* of one number; negative: of the whole pixel */
    switch (type) {
    case 0x1400: case 0x1401: return 1;
    case 0x1402: case 0x1403: case 0x140B: case 0x8D61: return 2;
    case 0x1404: case 0x1405: case 0x1406: return 4;
    case 0x8033: case 0x8034: case 0x8363: return -2;
    case 0x8368: case 0x8C3B: case 0x8C3E: case 0x84FA: return -4;
    case 0x8DAD: return -8;
    }
    return 0;
}
static int format_channels(int format) {
    switch (format) {
    case 0x1903: case 0x8D94: case 0x1906: case 0x1909: case 0x1902: case 0x1802: return 1;
    case 0x8227: case 0x8228: case 0x190A: return 2;
    case 0x1907: case 0x8D98: case 0x8C40: return 3;
    case 0x1908: case 0x8D99: case 0x8C42: return 4;
    case 0x84F9: return 1;
    }
    return 0;
}
static int pixel_bytes(int format, int type) {
    int t = type_bytes(type);
    return t < 0 ? -t : t * format_channels(format);
}

/* Which kept format a picture gets; NULL: such a mixture is not there. */
const GlFormat *gl_format(Gl *g, int internal, int format, int type) {
    if (type == 0x8D61) type = 0x140B;
    int packed = type == 0x8033 || type == 0x8034 || type == 0x8363;
    if (g->version == 1) {
        if (internal != format) {
            if (!(format == 0x1908 && ((internal == 0x8814 && type == 0x1406) || (internal == 0x881A && type == 0x140B)))) return NULL;
        }
        if (format == 0x1902 || format == 0x84F9) {
            if (!(g->extensions & GX_DEPTH)) return NULL;
            return format == 0x84F9 ? (type == 0x84FA ? gl_format_id(0x88F0) : NULL) : type == 0x1403 ? gl_format_id(0x81A5) : type == 0x1405 ? gl_format_id(0x81A6) : NULL;
        }
        if ((format == 0x8C40 || format == 0x8C42) && g->extensions & GX_SRGB) return type == 0x1401 ? gl_format_id(format == 0x8C40 ? 0x8C41 : 0x8C43) : NULL;
        if (type == 0x1406 || type == 0x140B) {
            if (!(g->extensions & (type == 0x1406 ? GX_FLOAT : GX_HALF))) return NULL;
            return format == 0x1908 ? gl_format_id(-1) : format == 0x1907 ? gl_format_id(-2) : format == 0x1906 ? gl_format_id(-3) : format == 0x1909 ? gl_format_id(-4) : format == 0x190A ? gl_format_id(-5) : NULL;
        }
    }
    if (internal == format || (g->version == 1 && !packed)) { /* not sized */
        if (type == 0x1401) return format == 0x1908 ? gl_format_id(0x8058) : format == 0x1907 ? gl_format_id(0x8051) : format == 0x1906 || format == 0x1909 || format == 0x190A ? gl_format_id(format) : NULL;
        if (type == 0x8033 || type == 0x8034) return format == 0x1908 ? gl_format_id(type == 0x8033 ? 0x8056 : 0x8057) : NULL;
        if (type == 0x8363) return format == 0x1907 ? gl_format_id(0x8D62) : NULL;
        if (format == 0x1902 && g->version == 2) return type == 0x1403 ? gl_format_id(0x81A5) : type == 0x1405 ? gl_format_id(0x81A6) : type == 0x1406 ? gl_format_id(0x8CAC) : NULL;
        if (format == 0x84F9 && g->version == 2) return type == 0x84FA ? gl_format_id(0x88F0) : NULL;
        return NULL;
    }
    const GlFormat *f = gl_format_id(internal);
    if (!f || internal < 0x2000 || f->base != format) return NULL;
    if (type == f->type) return f;
    /* other types that may be given for it */
    if (f->store == GS_FLOAT && f->type == 0x140B) return type == 0x1406 ? f : NULL;
    if (internal == 0x8C3A || internal == 0x8C3D) return type == 0x1406 || type == 0x140B ? f : NULL;
    if (type == 0x1401 && (internal == 0x8D62 || internal == 0x8056 || internal == 0x8057)) return f;
    if (internal == 0x8057 && type == 0x8368) return f;
    if (internal == 0x81A5) return type == 0x1405 ? f : NULL;
    return NULL;
}

/* A pixel as four numbers: floats, or ints for the whole formats. */
static V pixel_read(int format, int type, const unsigned char *p) {
    float c[4] = {0, 0, 0, 0};
    int *w = (int *)c, n = format_channels(format);
    int whole = format == 0x8D94 || format == 0x8228 || format == 0x8D98 || format == 0x8D99;
    unsigned short s;
    unsigned u;
    switch (type) {
    case 0x8033: memcpy(&s, p, 2); return (V){(float)(s >> 12) / 15, (float)(s >> 8 & 15) / 15, (float)(s >> 4 & 15) / 15, (float)(s & 15) / 15};
    case 0x8034: memcpy(&s, p, 2); return (V){(float)(s >> 11) / 31, (float)(s >> 6 & 31) / 31, (float)(s >> 1 & 31) / 31, (float)(s & 1)};
    case 0x8363: memcpy(&s, p, 2); return (V){(float)(s >> 11) / 31, (float)(s >> 5 & 63) / 63, (float)(s & 31) / 31, 1};
    case 0x8368:
        memcpy(&u, p, 4);
        if (whole) return (V)(VU){u & 1023, u >> 10 & 1023, u >> 20 & 1023, u >> 30};
        return (V){(float)(u & 1023) / 1023, (float)(u >> 10 & 1023) / 1023, (float)(u >> 20 & 1023) / 1023, (float)(u >> 30) / 3};
    case 0x8C3B:
        memcpy(&u, p, 4); /* (an exponent of 5 bits, 6 or 5 digits) */
        return (V){of_half((u & 2047) << 4), of_half((u >> 11 & 2047) << 4), of_half((u >> 22) << 5), 1};
    case 0x8C3E: {
        memcpy(&u, p, 4);
        float by = (float)(1ull << (u >> 27)) / 16777216.0f;
        return (V){(float)(u & 511) * by, (float)(u >> 9 & 511) * by, (float)(u >> 18 & 511) * by, 1};
    }
    case 0x84FA: memcpy(&u, p, 4); w[1] = (int)(u & 255), c[0] = (float)((u >> 8) / 16777215.0); return load4(c);
    case 0x8DAD: memcpy(&c[0], p, 4), memcpy(&u, p + 4, 4); w[1] = (int)(u & 255); return load4(c);
    }
    for (int i = 0; i < n; i++) {
        double most = 1;
        long long x = 0;
        switch (type) {
        case 0x1400: x = ((const signed char *)p)[i], most = 127; break;
        case 0x1401: x = p[i], most = 255; break;
        case 0x1402: { short q; memcpy(&q, p + i * 2, 2); x = q, most = 32767; break; }
        case 0x1403: memcpy(&s, p + i * 2, 2), x = s, most = 65535; break;
        case 0x1404: { int q; memcpy(&q, p + i * 4, 4); x = q; break; }
        case 0x1405: memcpy(&u, p + i * 4, 4), x = u, most = 4294967295.0; break;
        case 0x1406: memcpy(&c[i], p + i * 4, 4); continue;
        case 0x140B: memcpy(&s, p + i * 2, 2), c[i] = of_half(s); continue;
        }
        if (whole) w[i] = (int)x;
        else c[i] = (float)((double)x / most), c[i] = c[i] < -1 ? -1 : c[i];
    }
    if (whole) {
        if (n < 4) w[3] = 1;
    } else if (format == 0x1906) c[3] = c[0], c[0] = 0;
    else if (format == 0x1909) c[1] = c[2] = c[0], c[3] = 1;
    else if (format == 0x190A) c[3] = c[1], c[1] = c[2] = c[0];
    else if (n < 4) c[3] = 1;
    return load4(c);
}
static inline unsigned pack8(V v) {
    v = pick(v > v1(0), pick(v < v1(1), v, v1(1)), v1(0));
    VI i = vint(v * v1(255) + v1(0.5f));
    return (unsigned)i[0] | (unsigned)i[1] << 8 | (unsigned)i[2] << 16 | (unsigned)i[3] << 24;
}
static void texel_write(GlImage *m, size_t i, V v) {
    const GlFormat *f = m->f;
    switch (f->store) {
    case GS_RGBA8:
        if (!(f->channels & 2)) v[1] = 0;
        if (!(f->channels & 4)) v[2] = 0;
        if (!(f->channels & 1)) v[0] = 0;
        if (!(f->channels & 8)) v[3] = 1;
        ((unsigned *)m->px)[i] = pack8(v);
        return;
    case GS_DEPTH: ((float *)m->px)[i] = v[0] < 0 ? 0 : v[0] > 1 ? 1 : v[0]; if (m->stencil) m->stencil[i] = (unsigned char)((VI)v)[1]; return;
    case GS_STENCIL: m->stencil[i] = (unsigned char)((VI)v)[1]; return;
    case GS_FLOAT:
        if (!(f->channels & 2)) v[1] = 0;
        if (!(f->channels & 4)) v[2] = 0;
        if (!(f->channels & 1)) v[0] = 0;
        if (!(f->channels & 8)) v[3] = 1;
        break;
    default: {
        VI w = (VI)v;
        if (!(f->channels & 2)) w[1] = 0;
        if (!(f->channels & 4)) w[2] = 0;
        if (!(f->channels & 8)) w[3] = 1;
        v = (V)w;
    }
    }
    store4((float *)m->px + i * 4, v);
}

static int image_make(Gl *g, GlImage *m, const GlFormat *f, int w, int h, int d, int fill) {
    image_free(m);
    m->w = w, m->h = h, m->d = d, m->f = f;
    size_t n = (size_t)w * (size_t)h * (size_t)d + (size_t)w + 4, each = f->store == GS_RGBA8 || f->store == GS_DEPTH ? 4 : 16;
    if (n > ((size_t)1 << 30) / each * 2) { m->f = NULL; gl_fail(g, NO_MEMORY); return 0; }
    if (f->store != GS_STENCIL) m->px = calloc(n, each);
    if (f->s) m->stencil = calloc(n, 1);
    if ((f->store != GS_STENCIL && !m->px) || (f->s && !m->stencil)) { image_free(m); gl_fail(g, NO_MEMORY); return 0; }
    /* what the format does not have reads as 0, 0, 0, 1 */
    if (fill && f->store == GS_RGBA8 && !(f->channels & 8)) for (size_t i = 0; i < n; i++) ((unsigned *)m->px)[i] = 0xFF000000;
    if (fill && !(f->channels & 8) && (f->store == GS_FLOAT || f->store == GS_INT || f->store == GS_UINT)) for (size_t i = 0; i < n; i++) ((unsigned *)m->px)[i * 4 + 3] = f->store == GS_FLOAT ? 0x3F800000 : 1;
    return 1;
}

/* ---- the whole ---- */

Gl *gl_new(int version, int w, int h, int alpha, int depth, int stencil, int premultiplied, int preserve) {
    Gl *g = calloc(1, sizeof(Gl));
    if (!g) return NULL;
    g->version = version, g->alpha = alpha, g->depth = depth, g->stencil = stencil, g->premultiplied = premultiplied, g->preserve = preserve;
    g->screen.o.kind = GO_FRAMEBUFFER, g->screen_color.o.kind = g->screen_depth.o.kind = GO_RENDERBUFFER, g->vao0.o.kind = GO_VAO, g->feedback0.o.kind = GO_FEEDBACK;
    g->screen.o.refs = g->screen_color.o.refs = g->screen_depth.o.refs = g->vao0.o.refs = g->feedback0.o.refs = 1 << 20;
    framebuffer_new(&g->screen), vao_new(&g->vao0);
    g->screen.draw[0] = g->screen.read = 0x405;
    g->screen.color[0].r = &g->screen_color;
    if (depth) g->screen.depth.r = &g->screen_depth;
    if (stencil) g->screen.stencil.r = &g->screen_depth;
    g->draw = g->read = &g->screen, g->vao = &g->vao0, g->feedback = &g->feedback0;
    g->dither = 1, g->blend_eq[0] = g->blend_eq[1] = 0x8006, g->blend_src[0] = g->blend_src[1] = 1;
    g->clear_depth = 1, g->color_mask = 15, g->depth_mask = 1, g->depth_func = 0x201, g->far_ = 1;
    for (int i = 0; i < 2; i++) g->st.func[i] = 0x207, g->st.mask[i] = g->st.write[i] = ~0u, g->st.fail[i] = g->st.zfail[i] = g->st.pass[i] = 0x1E00;
    g->cull_face = 0x405, g->front_face = 0x901, g->line_width = g->coverage_value = 1;
    for (int i = 0; i < 16; i++) g->generic[i].f[3] = 1;
    g->pack_align = g->unpack_align = 4, g->colorspace = 0x9244, g->mipmap_hint = g->derivative_hint = 0x1100;
    if (!gl_resize(g, w, h)) return gl_free(g), NULL;
    g->viewport[2] = g->scissor[2] = w, g->viewport[3] = g->scissor[3] = h;
    return g;
}
int gl_resize(Gl *g, int w, int h) {
    g->w = w = w < 1 ? 1 : w > 8192 ? 8192 : w, g->h = h = h < 1 ? 1 : h > 8192 ? 8192 : h;
    int e = g->error;
    int ok = image_make(g, &g->screen_color.img, gl_format_id(g->alpha ? 0x8058 : 0x8051), w, h, 1, 1);
    if (ok && (g->depth || g->stencil)) {
        ok = image_make(g, &g->screen_depth.img, gl_format_id(g->stencil ? 0x88F0 : 0x81A6), w, h, 1, 0);
        if (ok && g->screen_depth.img.px) for (size_t i = 0; i < (size_t)w * (size_t)h; i++) ((float *)g->screen_depth.img.px)[i] = 1;
    }
    g->error = e;
    g->drawn = 1;
    if (!ok) g->lost = 1;
    return ok;
}
void gl_free(Gl *g) {
    if (!g) return;
    for (GlObj *o = g->objects; o;) { /* (a feedback object lets go of its program, which has to be there still) */
        if (o->kind != GO_FEEDBACK) { o = o->next; continue; }
        o->refs = 1, gl_drop(o);
        o = g->objects;
    }
    while (g->objects) {
        GlObj *o = g->objects;
        if (o->kind == GO_PROGRAM || o->kind == GO_FRAMEBUFFER || o->kind == GO_VAO || o->kind == GO_FEEDBACK) { /* (what they hold may go first or last) */
            o->refs = 1;
            gl_drop(o);
            continue;
        }
        GlObj *p = o;
        while (p && !(p->kind == GO_PROGRAM || p->kind == GO_FRAMEBUFFER || p->kind == GO_VAO || p->kind == GO_FEEDBACK)) p = p->next;
        if (p) p->refs = 1, gl_drop(p);
        else o->refs = 1, gl_drop(o);
    }
    image_free(&g->screen_color.img), image_free(&g->screen_depth.img);
    work_free(g->work);
    free(g);
}

void gl_present(Gl *g, unsigned *out, int shown) {
    const unsigned *px = g->screen_color.img.px;
    int w = g->w, h = g->h;
    for (int y = 0; y < h && px; y++) {
        const unsigned *from = px + (size_t)(h - 1 - y) * (size_t)w;
        unsigned *to = out + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            unsigned c = from[x], a = g->alpha ? c >> 24 : 255, r = c & 255, q = c >> 8 & 255, b = c >> 16 & 255;
            if (g->premultiplied && a < 255) {
                if (!a) r = q = b = 0;
                else r = r >= a ? 255 : (r * 255 + a / 2) / a, q = q >= a ? 255 : (q * 255 + a / 2) / a, b = b >= a ? 255 : (b * 255 + a / 2) / a;
            }
            to[x] = a << 24 | r << 16 | q << 8 | b;
        }
    }
    if (!shown) return;
    g->drawn = 0;
    if (g->preserve || !px) return;
    unsigned none = g->alpha ? 0 : 0xFF000000;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) ((unsigned *)px)[i] = none;
    if (g->screen_depth.img.px) for (size_t i = 0; i < (size_t)w * (size_t)h; i++) ((float *)g->screen_depth.img.px)[i] = 1;
    if (g->screen_depth.img.stencil) memset(g->screen_depth.img.stencil, 0, (size_t)w * (size_t)h);
}

/* ---- buffers ---- */

GlBuffer **gl_buffer_at(Gl *g, int target) {
    if (target == 0x8892) return &g->array;
    if (target == 0x8893) return &g->vao->elements;
    if (g->version == 1) return NULL;
    switch (target) {
    case 0x8F36: return &g->copy_read;
    case 0x8F37: return &g->copy_write;
    case 0x88EB: return &g->pack;
    case 0x88EC: return &g->unpack;
    case 0x8A11: return &g->uniform;
    case 0x8C8E: return &g->feedback->general;
    }
    return NULL;
}
static int buffer_fits(Gl *g, int target, GlBuffer *b) { /* indices and all else do not mix */
    int kind = target == 0x8893 ? 2 : target == 0x8F36 || target == 0x8F37 ? 0 : 1;
    if (b && b->target && kind && b->target != kind) return gl_fail(g, BAD_OPERATION), 0;
    if (b && kind) b->target = kind;
    return 1;
}
int gl_bind_buffer(Gl *g, int target, GlBuffer *b) {
    GlBuffer **at = gl_buffer_at(g, target);
    if (!at) return gl_fail(g, BAD_ENUM), 0;
    if (!buffer_fits(g, target, b)) return 0;
    hold(at, b);
    return 1;
}
void gl_bind_range(Gl *g, int target, unsigned index, GlBuffer *b, long long offset, long long size) {
    if (target != 0x8A11 && target != 0x8C8E) { gl_fail(g, BAD_ENUM); return; }
    if (index >= (target == 0x8A11 ? 24u : 4u) || offset < 0 || size < 0 || (b && target == 0x8A11 && offset % 256) || (b && target == 0x8C8E && (offset | size) % 4)) { gl_fail(g, BAD_VALUE); return; }
    if (target == 0x8C8E && g->feedback->active) { gl_fail(g, BAD_OPERATION); return; }
    if (!buffer_fits(g, target, b)) return;
    GlRange *r = target == 0x8A11 ? &g->uniforms[index] : &g->feedback->to[index];
    hold(&r->b, b);
    r->offset = b ? offset : 0, r->size = b ? size : 0;
    hold(gl_buffer_at(g, target), b);
}
static GlBuffer *buffer_bound(Gl *g, int target) {
    GlBuffer **at = gl_buffer_at(g, target);
    if (!at) return gl_fail(g, BAD_ENUM), NULL;
    if (!*at) return gl_fail(g, BAD_OPERATION), NULL;
    return *at;
}
void gl_buffer_data(Gl *g, int target, const void *data, long long size, int usage) {
    GlBuffer *b = buffer_bound(g, target);
    if (!b) return;
    if (usage != 0x88E0 && usage != 0x88E4 && usage != 0x88E8 && !(g->version == 2 && usage > 0x88E0 && usage <= 0x88EA && usage != 0x88E3 && usage != 0x88E7)) { gl_fail(g, BAD_ENUM); return; }
    if (size < 0) { gl_fail(g, BAD_VALUE); return; }
    if (size > 1ll << 30) { gl_fail(g, NO_MEMORY); return; }
    if ((size_t)size != b->size || !b->data) {
        unsigned char *p = malloc((size_t)size + 16);
        if (!p) { gl_fail(g, NO_MEMORY); return; }
        free(b->data);
        b->data = p, b->size = (size_t)size;
    }
    if (data) memcpy(b->data, data, (size_t)size);
    else memset(b->data, 0, (size_t)size);
    b->usage = usage;
}
void gl_buffer_sub(Gl *g, int target, long long at, const void *data, long long size) {
    GlBuffer *b = buffer_bound(g, target);
    if (!b) return;
    if (at < 0 || size < 0 || at + size > (long long)b->size) { gl_fail(g, BAD_VALUE); return; }
    if (size) memcpy(b->data + at, data, (size_t)size);
}
void gl_copy_buffer(Gl *g, int from, int to, long long from_at, long long to_at, long long size) {
    if (!gl_buffer_at(g, from) || !gl_buffer_at(g, to)) { gl_fail(g, BAD_ENUM); return; }
    if (from_at < 0 || to_at < 0 || size < 0) { gl_fail(g, BAD_VALUE); return; }
    GlBuffer *a = buffer_bound(g, from), *b = a ? buffer_bound(g, to) : NULL;
    if (!b) return;
    if (from_at < 0 || to_at < 0 || size < 0 || from_at + size > (long long)a->size || to_at + size > (long long)b->size || (a == b && from_at < to_at + size && to_at < from_at + size)) { gl_fail(g, BAD_VALUE); return; }
    if ((a->target == 2) != (b->target == 2) && a->target && b->target) { gl_fail(g, BAD_OPERATION); return; }
    if (size) memcpy(b->data + to_at, a->data + from_at, (size_t)size);
}

/* ---- textures ---- */

static int dim_of(Gl *g, int target) {
    if (target == 0xDE1) return 0;
    if (target == 0x8513) return 1;
    if (g->version == 2 && target == 0x806F) return 2;
    if (g->version == 2 && target == 0x8C1A) return 3;
    return -1;
}
void gl_active_texture(Gl *g, int unit) {
    if (unit < 0x84C0 || unit >= 0x84C0 + 32) { gl_fail(g, BAD_ENUM); return; }
    g->unit = unit - 0x84C0;
}
void gl_bind_texture(Gl *g, int target, GlTextureObj *t) {
    int dim = dim_of(g, target);
    if (t && t->target && t->target != target) { gl_fail(g, BAD_OPERATION); return; }
    if (dim < 0) { gl_fail(g, BAD_ENUM); return; }
    if (t) t->target = target;
    hold(&g->bound[dim][g->unit], t);
}
void gl_bind_sampler(Gl *g, unsigned unit, GlSampler *s) {
    if (unit >= 32) gl_fail(g, BAD_VALUE);
    else hold(&g->sampler[unit], s);
}
GlTextureObj *gl_texture_at(Gl *g, int target) {
    int dim = target >= 0x8515 && target <= 0x851A ? 1 : dim_of(g, target);
    if (dim < 0) return gl_fail(g, BAD_ENUM), NULL;
    if (!g->bound[dim][g->unit]) return gl_fail(g, BAD_OPERATION), NULL;
    return g->bound[dim][g->unit];
}

void gl_tex_parameter(Gl *g, GlTextureObj *t, GlSampler *sampler, int name, float v) {
    GlSampling *s = t ? &t->s : &sampler->s;
    int e = v > -1e9f && v < 1e9f ? (int)v : 0;
    switch (name) {
    case 0x2801:
        if (e != 0x2600 && e != 0x2601 && (e < 0x2700 || e > 0x2703)) break;
        s->min = e;
        return;
    case 0x2800:
        if (e != 0x2600 && e != 0x2601) break;
        s->mag = e;
        return;
    case 0x8072: if (g->version == 1) break; /* fall through */
    case 0x2802: case 0x2803:
        if (e != 0x2901 && e != 0x812F && e != 0x8370) break;
        s->wrap[name == 0x8072 ? 2 : name - 0x2802] = e;
        return;
    case 0x84FE: if (v < 1) gl_fail(g, BAD_VALUE); return; /* (how slanted: looked at as ever) */
    }
    if (g->version == 2)
        switch (name) {
        case 0x813A: s->min_lod = v; return;
        case 0x813B: s->max_lod = v; return;
        case 0x884C:
            if (e != 0 && e != 0x884E) break;
            s->compare = e;
            return;
        case 0x884D:
            if (e < 0x200 || e > 0x207) break;
            s->func = e;
            return;
        case 0x813C: case 0x813D:
            if (!t) break;
            if (e < 0) { gl_fail(g, BAD_VALUE); return; }
            if (name == 0x813C) t->base = e;
            else t->most = e;
            return;
        }
    gl_fail(g, BAD_ENUM);
}
int gl_tex_parameter_get(Gl *g, GlTextureObj *t, GlSampler *sampler, int name, float *v) {
    const GlSampling *s = t ? &t->s : &sampler->s;
    switch (name) {
    case 0x2801: *v = (float)s->min; return 1;
    case 0x2800: *v = (float)s->mag; return 1;
    case 0x2802: *v = (float)s->wrap[0]; return 1;
    case 0x2803: *v = (float)s->wrap[1]; return 1;
    }
    if (g->version == 2)
        switch (name) {
        case 0x8072: *v = (float)s->wrap[2]; return 1;
        case 0x813A: *v = s->min_lod; return 1;
        case 0x813B: *v = s->max_lod; return 1;
        case 0x884C: *v = (float)s->compare; return 1;
        case 0x884D: *v = (float)s->func; return 1;
        case 0x813C: if (t) return *v = (float)t->base, 1; break;
        case 0x813D: if (t) return *v = (float)t->most, 1; break;
        case 0x912F: if (t) return *v = t->fixed != 0, 1; break;
        case 0x82DF: if (t) return *v = (float)t->fixed, 1; break;
        }
    return 0;
}

static int texture_ready(Gl *g, GlTextureObj *t, const GlSampling *s, int *base, int *last) {
    int faces = t->target == 0x8513 ? 6 : 1, from = t->base, mips = s->min >= 0x2700;
    if (t->fixed && from > t->fixed - 1) from = t->fixed - 1;
    if (from >= GL_LEVELS) return 0;
    const GlImage *m = &t->img[0][from];
    if (!m->f || !m->px || !m->w || !m->h || !m->d) return 0;
    int linear = s->mag != 0x2600 || (s->min != 0x2600 && s->min != 0x2700);
    if (linear) {
        if (m->f->store == GS_INT || m->f->store == GS_UINT) return 0;
        if (m->f->store == GS_DEPTH && !s->compare && g->version == 2) return 0;
        if (m->f->filters == 2 && !(g->extensions & GX_FLOAT_LINEAR)) return 0;
    }
    if (g->version == 1 && ((m->w & (m->w - 1)) || (m->h & (m->h - 1))) && (mips || s->wrap[0] != 0x812F || s->wrap[1] != 0x812F)) return 0;
    int size = m->w > m->h ? m->w : m->h, end = from;
    if (t->target == 0x806F && m->d > size) size = m->d;
    if (mips) while (size > 1) size >>= 1, end++;
    if (mips && end > t->most) end = t->most > from ? t->most : from;
    if (t->fixed && end > t->fixed - 1) end = t->fixed - 1;
    if (end >= GL_LEVELS) end = GL_LEVELS - 1;
    for (int f = 0; f < faces; f++)
        for (int l = from; l <= end; l++) {
            const GlImage *a = &t->img[f][l];
            int w = m->w >> (l - from), h = m->h >> (l - from), d = t->target == 0x806F ? m->d >> (l - from) : m->d;
            if (a->f != m->f || a->w != (w ? w : 1) || a->h != (h ? h : 1) || a->d != (d ? d : 1)) return 0;
        }
    if (faces == 6 && m->w != m->h) return 0;
    *base = from, *last = end;
    return 1;
}

long long gl_picture_size(Gl *g, int w, int h, int d, int format, int type, int packing) {
    int each = pixel_bytes(format, type), align = packing ? g->pack_align : g->unpack_align;
    if (!each) return gl_fail(g, BAD_ENUM), -1;
    long long row = packing ? g->pack_row : g->unpack_row, high = packing ? 0 : g->unpack_height;
    long long skip = packing ? 0 : g->unpack_z;
    if (w < 0 || h < 0 || d < 0) return gl_fail(g, BAD_VALUE), -1;
    if (!w || !h || !d) return 0;
    long long bytes = ((row ? row : w) * each + align - 1) / align * align;
    long long rows = (long long)(d - 1 + skip) * (high ? high : h) + (packing ? g->pack_y : g->unpack_y) + h - 1;
    return rows * bytes + ((packing ? g->pack_x : g->unpack_x) + (long long)w) * each;
}

static GlImage *level_of(Gl *g, int target, int level, GlTextureObj **out) {
    if (target == 0x8513) return gl_fail(g, BAD_ENUM), NULL;
    GlTextureObj *t = gl_texture_at(g, target);
    if (!t) return NULL;
    if (level < 0 || level >= GL_LEVELS) return gl_fail(g, BAD_VALUE), NULL;
    *out = t;
    return &t->img[target >= 0x8515 && target <= 0x851A ? target - 0x8515 : 0][level];
}

/* Writes a picture's part. */
static void fill_in(Gl *g, GlImage *m, int x, int y, int z, int w, int h, int d, int format, int type, const unsigned char *data, int raw) {
    if (type == 0x8D61) type = 0x140B;
    if (raw) format = 0x1908, type = 0x1401;
    int each = pixel_bytes(format, type), align = raw ? 1 : g->unpack_align;
    size_t row = ((size_t)(!raw && g->unpack_row ? g->unpack_row : w) * (size_t)each + (size_t)align - 1) / (size_t)align * (size_t)align, high = (size_t)(!raw && g->unpack_height ? g->unpack_height : h);
    if (!raw) data += (size_t)g->unpack_z * high * row + (size_t)g->unpack_y * row + (size_t)g->unpack_x * (size_t)each;
    int l = m->f->base == 0x1909 || m->f->base == 0x190A, only_alpha = m->f->base == 0x1906;
    int multiply = g->premultiply && (raw || format == 0x1908 || format == 0x190A) && m->f->store != GS_INT && m->f->store != GS_UINT;
    for (int k = 0; k < d; k++)
        for (int j = 0; j < h; j++) {
            const unsigned char *p = data + ((size_t)k * high + (size_t)(g->flip ? h - 1 - j : j)) * row;
            size_t at = ((size_t)(z + k) * (size_t)m->h + (size_t)(y + j)) * (size_t)m->w + (size_t)x;
            if (m->f->store == GS_RGBA8 && type == 0x1401 && !multiply && !l && !only_alpha) {
                unsigned *to = (unsigned *)m->px + at;
                if (m->f->channels == 15 && format == 0x1908) { memcpy(to, p, (size_t)w * 4); continue; }
                if (m->f->channels == 7 && (format == 0x1907 || format == 0x1908 || format == 0x8C40)) {
                    for (int i = 0; i < w; i++, p += each) to[i] = p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | 0xFF000000;
                    continue;
                }
            }
            for (int i = 0; i < w; i++, p += each) {
                V v = pixel_read(format, type, p);
                if (multiply) v = v * (V){v[3], v[3], v[3], 1};
                if (l && raw) v[1] = v[2] = v[0];
                if (m->f->store == GS_STENCIL && type == 0x1401) ((VI *)&v)[0][1] = p[0];
                texel_write(m, at + (size_t)i, v);
            }
        }
}

void gl_tex_image(Gl *g, int target, int level, int internal, int w, int h, int d, int format, int type, const void *data, int raw) {
    GlTextureObj *t;
    GlImage *m = level_of(g, target, level, &t);
    if (!m) return;
    if (!pixel_bytes(format, type == 0x8D61 ? 0x140B : type)) { gl_fail(g, BAD_ENUM); return; }
    int most = target == 0x806F ? 2048 : 8192;
    if (w < 0 || h < 0 || d < 0 || w > most || h > most || d > 2048 || (target >= 0x8515 && target <= 0x851A && w != h)) { gl_fail(g, BAD_VALUE); return; }
    if (g->version == 1 && level && ((w & (w - 1)) || (h & (h - 1)))) { gl_fail(g, BAD_VALUE); return; }
    const GlFormat *f = gl_format(g, internal, format, type);
    if (!f || t->fixed || (f->store == GS_DEPTH && (target == 0x806F || (g->version == 1 && (data || level || target != 0xDE1))))) { gl_fail(g, BAD_OPERATION); return; }
    if (!image_make(g, m, f, w, h, d, 1)) return;
    if (data && w && h && d) fill_in(g, m, 0, 0, 0, w, h, d, format, type, data, raw);
}
void gl_tex_sub(Gl *g, int target, int level, int x, int y, int z, int w, int h, int d, int format, int type, const void *data, int raw) {
    GlTextureObj *t;
    GlImage *m = level_of(g, target, level, &t);
    if (!m) return;
    if (!m->f) { gl_fail(g, BAD_OPERATION); return; }
    if (w < 0 || h < 0 || d < 0 || x < 0 || y < 0 || z < 0 || x + w > m->w || y + h > m->h || z + d > m->d) { gl_fail(g, BAD_VALUE); return; }
    if (!pixel_bytes(format, type == 0x8D61 ? 0x140B : type)) { gl_fail(g, BAD_ENUM); return; }
    int whole = format == 0x8D94 || format == 0x8228 || format == 0x8D98 || format == 0x8D99;
    if (whole != (m->f->store == GS_INT || m->f->store == GS_UINT) || (format == 0x1902 || format == 0x84F9) != (m->f->store == GS_DEPTH) || (!raw && format != m->f->base && !(m->f->srgb && (format == 0x8C40 || format == 0x8C42)))) { gl_fail(g, BAD_OPERATION); return; }
    if (data && w && h && d) fill_in(g, m, x, y, z, w, h, d, format, type, data, raw);
}
void gl_tex_storage(Gl *g, int target, int levels, int internal, int w, int h, int d) {
    GlTextureObj *t = gl_texture_at(g, target);
    const GlFormat *f = gl_format_id(internal);
    if (!t) return;
    if (!f || internal < 0x2000) { gl_fail(g, BAD_ENUM); return; }
    int size = w > h ? w : h, most = 1;
    if (target == 0x806F && d > size) size = d;
    for (int s = size; s > 1; s >>= 1) most++;
    if (w < 1 || h < 1 || d < 1 || levels < 1 || w > 8192 || h > 8192 || d > 2048 || (target == 0x8513 && w != h)) { gl_fail(g, BAD_VALUE); return; }
    if (t->fixed || levels > most) { gl_fail(g, BAD_OPERATION); return; }
    for (int k = 0; k < (target == 0x8513 ? 6 : 1); k++)
        for (int l = 0; l < GL_LEVELS; l++) {
            if (l >= levels) { image_free(&t->img[k][l]); continue; }
            int a = w >> l, b = h >> l, c = target == 0x806F ? d >> l : d;
            if (!image_make(g, &t->img[k][l], f, a ? a : 1, b ? b : 1, c ? c : 1, 1)) return;
        }
    t->fixed = levels;
}

void gl_mipmaps(Gl *g, int target) {
    GlTextureObj *t = target >= 0x8515 && target <= 0x851A ? (gl_fail(g, BAD_ENUM), NULL) : gl_texture_at(g, target);
    if (!t) return;
    int from = t->base < GL_LEVELS ? t->base : 0, faces = target == 0x8513 ? 6 : 1;
    const GlImage *b = &t->img[0][from];
    if (!b->f || !b->px || b->f->store == GS_INT || b->f->store == GS_UINT || b->f->store == GS_DEPTH || (b->f->id >= 0x2000 && (!b->f->filters || !b->f->renders || (b->f->renders == 2 && !(g->extensions & (GX_COLOR_FLOAT | GX_COLOR_HALF))))) || (g->version == 1 && ((b->w & (b->w - 1)) || (b->h & (b->h - 1))))) { gl_fail(g, BAD_OPERATION); return; }
    for (int f = 0; faces == 6 && f < 6; f++) if (t->img[f][from].f != b->f || t->img[f][from].w != b->w || t->img[f][from].h != b->w) { gl_fail(g, BAD_OPERATION); return; }
    for (int f = 0; f < faces; f++)
        for (int l = from + 1; l < GL_LEVELS && l <= t->most && (!t->fixed || l < t->fixed); l++) {
            const GlImage *a = &t->img[f][l - 1];
            if (a->w <= 1 && a->h <= 1 && (target != 0x806F || a->d <= 1)) break;
            int w = a->w > 1 ? a->w / 2 : 1, h = a->h > 1 ? a->h / 2 : 1, deep = target == 0x806F && a->d > 1, d = deep ? a->d / 2 : a->d;
            GlImage *m = &t->img[f][l];
            if (!t->fixed && !image_make(g, m, a->f, w, h, d, 1)) return;
            size_t aw = (size_t)a->w, sx = a->w > 1, sy = a->h > 1 ? aw : 0, sz = deep ? aw * (size_t)a->h : 0;
            for (int z = 0; z < d; z++)
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        size_t at = ((size_t)(deep ? z * 2 : z) * (size_t)a->h + (size_t)y * (a->h > 1 ? 2 : 1)) * aw + (size_t)x * (a->w > 1 ? 2 : 1);
                        V v = texel(a, at) + texel(a, at + sx) + texel(a, at + sy) + texel(a, at + sx + sy);
                        if (sz) at += sz, v = (v + texel(a, at) + texel(a, at + sx) + texel(a, at + sy) + texel(a, at + sx + sy)) * v1(0.5f);
                        v *= v1(0.25f);
                        if (a->f->srgb) { V s = to_srgb(v); s[3] = v[3], v = s; }
                        texel_write(m, ((size_t)z * (size_t)h + (size_t)y) * (size_t)w + (size_t)x, v);
                    }
        }
}

void gl_renderbuffer_storage(Gl *g, int samples, int internal, int w, int h) {
    GlRenderbuffer *r = g->renderbuffer;
    if (!r) { gl_fail(g, BAD_OPERATION); return; }
    const GlFormat *f = gl_format_id(internal == 0x84F9 ? 0x88F0 : internal);
    if (!f || (internal < 0x2000) || !f->renders || (g->version == 1 && internal != 0x8056 && internal != 0x8057 && internal != 0x8D62 && internal != 0x81A5 && internal != 0x8D48 && internal != 0x84F9 && !(internal == 0x8C43 && g->extensions & GX_SRGB) && !(f->renders == 2 && g->extensions & (GX_COLOR_FLOAT | GX_COLOR_HALF)))) { gl_fail(g, BAD_ENUM); return; }
    if (f->renders == 2 && !(g->extensions & (GX_COLOR_FLOAT | (f->r == 16 ? GX_COLOR_HALF : 0)))) { gl_fail(g, BAD_ENUM); return; }
    if (w < 0 || h < 0 || w > 8192 || h > 8192 || samples < 0) { gl_fail(g, BAD_VALUE); return; }
    if (samples > 4 || (samples && (f->store == GS_INT || f->store == GS_UINT))) { gl_fail(g, BAD_OPERATION); return; }
    if (image_make(g, &r->img, f, w, h, 1, 1)) r->samples = samples;
}

/* ---- framebuffers ---- */

const GlImage *gl_attached(const GlAttachment *a, int *layer) {
    if (layer) *layer = a->t ? a->layer : 0;
    if (a->r) return a->r->img.f ? &a->r->img : NULL;
    if (!a->t || a->level >= GL_LEVELS) return NULL;
    const GlImage *m = &a->t->img[a->face][a->level];
    return m->f ? m : NULL;
}
int gl_framebuffer_status(Gl *g, GlFramebuffer *f) {
    if (f == &g->screen) return 0x8CD5;
    int w = -1, h = -1, any_ = 0;
    if ((f->depth.t || f->depth.r) && (f->stencil.t || f->stencil.r) && (f->depth.t != f->stencil.t || f->depth.r != f->stencil.r)) return 0x8CDD;
    for (int i = 0; i < 10; i++) {
        const GlAttachment *a = i < 8 ? &f->color[i] : i == 8 ? &f->depth : &f->stencil;
        if (!a->t && !a->r) continue;
        any_ = 1;
        const GlImage *m = gl_attached(a, NULL);
        if (!m || !m->w || !m->h || a->layer >= m->d) return 0x8CD6;
        const GlFormat *q = m->f;
        if (i < 8 ? !(q->channels && (q->renders == 1 || (q->renders == 2 && g->extensions & (GX_COLOR_FLOAT | (q->r == 16 || g->version == 1 ? GX_COLOR_HALF : 0))) || (q->id < 0 && q->renders && g->extensions & (GX_FLOAT | GX_HALF)))) : i == 8 ? q->store != GS_DEPTH : !q->s) return 0x8CD6;
        if (w >= 0 && (w != m->w || h != m->h) && g->version == 1) return 0x8CD9;
        if (w < 0 || m->w < w) w = m->w;
        if (h < 0 || m->h < h) h = m->h;
    }
    if (!any_) return 0x8CD7;
    return 0x8CD5;
}
void gl_bind_framebuffer(Gl *g, int target, GlFramebuffer *f) {
    int both = target == 0x8D40;
    if (!both && !(g->version == 2 && (target == 0x8CA8 || target == 0x8CA9))) { gl_fail(g, BAD_ENUM); return; }
    if (!f) f = &g->screen;
    if (both || target == 0x8CA9) hold(&g->draw, f);
    if (both || target == 0x8CA8) hold(&g->read, f);
}
GlAttachment *gl_attachment(Gl *g, GlFramebuffer *f, int which) {
    if (f == &g->screen) return which == 0x405 ? &f->color[0] : which == 0x1801 ? &f->depth : which == 0x1802 ? &f->stencil : NULL;
    if (which >= 0x8CE0 && which < 0x8CE0 + 8 && (which == 0x8CE0 || g->version == 2 || g->extensions & GX_DRAW_BUFFERS)) return &f->color[which - 0x8CE0];
    if (which == 0x8D00 || which == 0x821A) return &f->depth;
    if (which == 0x8D20) return &f->stencil;
    return NULL;
}
void gl_attach(Gl *g, int target, int which, GlTextureObj *t, GlRenderbuffer *r, int kind, int face, int level, int layer) {
    if (target != 0x8D40 && !(g->version == 2 && (target == 0x8CA8 || target == 0x8CA9))) { gl_fail(g, BAD_ENUM); return; }
    GlFramebuffer *f = target == 0x8CA8 ? g->read : g->draw;
    GlAttachment *a = gl_attachment(g, f, which);
    if (!a) { gl_fail(g, BAD_ENUM); return; }
    if (f == &g->screen || (t && kind && t->target != kind) || (r && !r->o.bound)) { gl_fail(g, BAD_OPERATION); return; }
    if (level < 0 || level >= GL_LEVELS || (level && t && g->version == 1 && !(g->extensions & GX_MIP_TARGET)) || layer < 0 || layer >= 2048) { gl_fail(g, BAD_VALUE); return; }
    for (int i = 0; i < (which == 0x821A ? 2 : 1); i++, a = &f->stencil) {
        if (t) t->o.refs++;
        if (r) r->o.refs++;
        attachment_clear(a);
        *a = (GlAttachment){t, r, face, level, layer};
    }
}

static int read_from(Gl *g, Target *t) { /* the colours one reads */
    memset(t, 0, sizeof(*t));
    if (gl_framebuffer_status(g, g->read) != 0x8CD5) return gl_fail(g, BAD_FRAMEBUFFER), 0;
    int r = g->read->read;
    if (!r) return gl_fail(g, BAD_OPERATION), 0;
    target_of(t, &g->read->color[r == 0x405 ? 0 : r - 0x8CE0]);
    if (!t->px) return gl_fail(g, BAD_OPERATION), 0;
    return 1;
}
static V target_read(const Target *t, size_t at, int linear) {
    if (t->store != GS_RGBA8) return load4((const float *)t->px + at * 4);
    V v = bytes4((const unsigned *)t->px + at) * v1(1 / 255.0f);
    if (linear && t->srgb) { V l = of_srgb(v); l[3] = v[3]; return l; }
    return v;
}

void gl_read_pixels(Gl *g, int x, int y, int w, int h, int format, int type, void *out, long long room) {
    Target t;
    if (w < 0 || h < 0) { gl_fail(g, BAD_VALUE); return; }
    if (!read_from(g, &t)) return;
    int kind = format == 0x1908 && type == 0x1401 ? 1 : 0, whole = t.store == GS_INT || t.store == GS_UINT;
    int same = t.img->f->base == format && t.img->f->type == type;
    if (!pixel_bytes(format, type)) { gl_fail(g, BAD_ENUM); return; }
    if (whole ? !(format == 0x8D99 && type == (t.store == GS_INT ? 0x1404 : 0x1405)) && !same : t.store == GS_FLOAT && t.img->f->type != 0x8368 ? !(format == 0x1908 && (type == 0x1406 || type == 0x140B)) && !same : !kind && !same) { gl_fail(g, BAD_OPERATION); return; }
    long long need = gl_picture_size(g, w, h, 1, format, type, 1);
    if (need > room) { gl_fail(g, BAD_OPERATION); return; }
    int each = pixel_bytes(format, type), n = format_channels(format);
    size_t row = ((size_t)(g->pack_row ? g->pack_row : w) * (size_t)each + (size_t)g->pack_align - 1) / (size_t)g->pack_align * (size_t)g->pack_align;
    unsigned char *to = (unsigned char *)out + (size_t)g->pack_y * row + (size_t)g->pack_x * (size_t)each;
    for (int j = 0; j < h; j++, to += row) {
        long long q = (long long)y + j;
        if (q < 0 || q >= t.h) continue;
        for (int i = 0; i < w; i++) {
            long long p = (long long)x + i;
            if (p < 0 || p >= t.w) continue;
            size_t at = (size_t)q * (size_t)t.w + (size_t)p;
            unsigned char *o = to + (size_t)i * (size_t)each;
            if (kind && t.store == GS_RGBA8) { memcpy(o, (unsigned *)t.px + at, 4); continue; }
            V v = target_read(&t, at, 0);
            unsigned u = 0;
            unsigned short s = 0;
            switch (type) {
            case 0x8363: s = (unsigned short)((int)(v[0] * 31 + 0.5f) << 11 | (int)(v[1] * 63 + 0.5f) << 5 | (int)(v[2] * 31 + 0.5f)), memcpy(o, &s, 2); continue;
            case 0x8033: s = (unsigned short)((int)(v[0] * 15 + 0.5f) << 12 | (int)(v[1] * 15 + 0.5f) << 8 | (int)(v[2] * 15 + 0.5f) << 4 | (int)(v[3] * 15 + 0.5f)), memcpy(o, &s, 2); continue;
            case 0x8034: s = (unsigned short)((int)(v[0] * 31 + 0.5f) << 11 | (int)(v[1] * 31 + 0.5f) << 6 | (int)(v[2] * 31 + 0.5f) << 1 | (int)(v[3] + 0.5f)), memcpy(o, &s, 2); continue;
            case 0x8368:
                if (whole) u = ((VU)v)[0] | ((VU)v)[1] << 10 | ((VU)v)[2] << 20 | ((VU)v)[3] << 30;
                else v = pick(v > v1(0), pick(v < v1(1), v, v1(1)), v1(0)), u = (unsigned)(v[0] * 1023 + 0.5f) | (unsigned)(v[1] * 1023 + 0.5f) << 10 | (unsigned)(v[2] * 1023 + 0.5f) << 20 | (unsigned)(v[3] * 3 + 0.5f) << 30;
                memcpy(o, &u, 4);
                continue;
            }
            unsigned b8 = whole ? 0 : pack8(v);
            for (int c = 0; c < n; c++) {
                int z = ((VI)v)[c];
                switch (type) {
                case 0x1400: case 0x1401: o[c] = (unsigned char)(whole ? (unsigned)z : b8 >> (8 * c)); break;
                case 0x1402: case 0x1403: s = (unsigned short)z, memcpy(o + c * 2, &s, 2); break;
                case 0x140B: s = (unsigned short)half_of(v[c]), memcpy(o + c * 2, &s, 2); break;
                default: memcpy(o + c * 4, &z, 4);
                }
            }
        }
    }
}

void gl_copy_tex(Gl *g, int target, int level, int internal, int sub, int tx, int ty, int tz, int x, int y, int w, int h) {
    GlTextureObj *t;
    GlImage *m = level_of(g, target, level, &t);
    Target from;
    if (!m) return;
    if (w < 0 || h < 0 || (!sub && target != 0xDE1 && w != h) || (!sub && g->version == 1 && level && ((w & (w - 1)) || (h & (h - 1)))) || (sub && (tx < 0 || ty < 0 || tz < 0 || tx + w > m->w || ty + h > m->h || tz >= m->d))) { gl_fail(g, BAD_VALUE); return; }
    if (!read_from(g, &from)) return;
    int whole = from.store == GS_INT || from.store == GS_UINT;
    V *copy = malloc(sizeof(V) * ((size_t)w * (size_t)h + 1)); /* (it may be the same picture) */
    if (!copy) { gl_fail(g, NO_MEMORY); return; }
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            long long p = (long long)x + i, q = (long long)y + j;
            copy[(size_t)j * (size_t)w + (size_t)i] = p < 0 || q < 0 || p >= from.w || q >= from.h ? v1(0) : target_read(&from, (size_t)q * (size_t)from.w + (size_t)p, 0);
        }
    if (!sub) {
        const GlFormat *f = internal < 0x2000 ? (from.store == GS_FLOAT && from.img->f->type != 0x8368 && internal == 0x1908 ? from.img->f : gl_format(g, internal, internal, 0x1401)) : gl_format_id(internal);
        int need = internal == 0x1906 ? 8 : internal == 0x1909 ? 1 : internal == 0x190A ? 9 : f ? f->channels : 0;
        if (!f) gl_fail(g, BAD_ENUM);
        else if (t->fixed || (need & ~from.channels) || f->store == GS_DEPTH || whole != (f->store == GS_INT || f->store == GS_UINT)) gl_fail(g, BAD_OPERATION);
        if (!f || g->error || !image_make(g, m, f, w, h, 1, 1)) { free(copy); return; }
        tx = ty = tz = 0;
    } else if (!m->f || m->f->store == GS_DEPTH || whole != (m->f->store == GS_INT || m->f->store == GS_UINT)) { free(copy); gl_fail(g, BAD_OPERATION); return; }
    int l = m->f->base == 0x1909 || m->f->base == 0x190A;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            long long p = (long long)x + i, q = (long long)y + j;
            if (p < 0 || q < 0 || p >= from.w || q >= from.h) continue; /* (stays as it is) */
            V v = copy[(size_t)j * (size_t)w + (size_t)i];
            if (l) v[1] = v[2] = v[0];
            texel_write(m, ((size_t)tz * (size_t)m->h + (size_t)(ty + j)) * (size_t)m->w + (size_t)(tx + i), v);
        }
    free(copy);
}

void gl_blit(Gl *g, const int a[4], const int b[4], int mask, int filter) {
    if (mask & ~0x4500) { gl_fail(g, BAD_VALUE); return; }
    if (filter != 0x2600 && filter != 0x2601) { gl_fail(g, BAD_ENUM); return; }
    if (mask & 0x500 && filter == 0x2601) { gl_fail(g, BAD_OPERATION); return; }
    if (g->read == g->draw && mask) { gl_fail(g, BAD_OPERATION); return; }
    if (gl_framebuffer_status(g, g->read) != 0x8CD5 || gl_framebuffer_status(g, g->draw) != 0x8CD5) { gl_fail(g, BAD_FRAMEBUFFER); return; }
    Target from[3], to[10];
    memset(from, 0, sizeof(from)), memset(to, 0, sizeof(to));
    int r = g->read->read;
    if (mask & 0x4000 && r) target_of(&from[0], &g->read->color[r == 0x405 ? 0 : r - 0x8CE0]);
    if (mask & 0x100) target_of(&from[1], &g->read->depth), target_of(&to[8], &g->draw->depth);
    if (mask & 0x400) target_of(&from[2], &g->read->stencil), target_of(&to[9], &g->draw->stencil);
    for (int i = 0; i < 8 && from[0].px; i++) if (g->draw->draw[i]) target_of(&to[i], &g->draw->color[i]);
    for (int k = 0; k < 8; k++) if (from[0].px && to[k].px == from[0].px) { gl_fail(g, BAD_OPERATION); return; }
    if ((from[1].px && from[1].px == to[8].px) || (from[2].stencil && from[2].stencil == to[9].stencil)) { gl_fail(g, BAD_OPERATION); return; }
    int x0 = b[0] < b[2] ? b[0] : b[2], x1 = b[0] < b[2] ? b[2] : b[0], y0 = b[1] < b[3] ? b[1] : b[3], y1 = b[1] < b[3] ? b[3] : b[1];
    if (x0 == x1 || y0 == y1 || a[0] == a[2] || a[1] == a[3]) return;
    double sx = (double)(a[2] - a[0]) / (b[2] - b[0]), sy = (double)(a[3] - a[1]) / (b[3] - b[1]);
    for (int k = 0; k < 10; k++) {
        const Target *s = &from[k < 8 ? 0 : k - 7];
        Target *t = &to[k];
        if (k < 9 ? !t->px || !s->px : !t->stencil || !s->stencil) continue;
        if (k < 8 && (s->store != t->store) && (s->store == GS_INT || s->store == GS_UINT || t->store == GS_INT || t->store == GS_UINT)) { gl_fail(g, BAD_OPERATION); return; }
        int lx = x0 < 0 ? 0 : x0, ly = y0 < 0 ? 0 : y0, hx = x1 > t->w ? t->w : x1, hy = y1 > t->h ? t->h : y1;
        if (g->scissor_test) {
            const int *c = g->scissor;
            lx = c[0] > lx ? c[0] : lx, ly = c[1] > ly ? c[1] : ly, hx = c[0] + c[2] < hx ? c[0] + c[2] : hx, hy = c[1] + c[3] < hy ? c[1] + c[3] : hy;
        }
        if (lx >= hx) continue;
        V *line = malloc(sizeof(V) * (size_t)(hx - lx));
        if (!line) { gl_fail(g, NO_MEMORY); return; }
        for (int y = ly; y < hy; y++) {
            double fy = a[1] + (y + 0.5 - b[1]) * sy;
            for (int pass = 0; pass < 2; pass++)
                for (int x = lx; x < hx; x++) {
                    double fx = a[0] + (x + 0.5 - b[0]) * sx;
                    size_t at = (size_t)y * (size_t)t->w + (size_t)x;
                    int ix = (int)(fx + 65536) - 65536, iy = (int)(fy + 65536) - 65536;
                    if (ix < 0 || iy < 0 || ix >= s->w || iy >= s->h) continue;
                    size_t in = (size_t)iy * (size_t)s->w + (size_t)ix;
                    if (k == 8) { if (!pass) ((float *)t->px)[at] = ((const float *)s->px)[in]; continue; }
                    if (k == 9) { if (!pass) t->stencil[at] = s->stencil[in]; continue; }
                    if (pass) {
                        V v = line[x - lx];
                        int color = t->store == GS_RGBA8;
                        if (color && t->srgb) { V q = to_srgb(v); q[3] = v[3], v = q; }
                        if (!(t->channels & 8) && !color) v[3] = t->store == GS_FLOAT ? 1 : v[3];
                        if (color) ((unsigned *)t->px)[at] = t->channels & 8 ? pack8(v) : pack8(v) | 0xFF000000;
                        else store4((float *)t->px + at * 4, v);
                        continue;
                    }
                    if (filter == 0x2600 || s->store == GS_INT || s->store == GS_UINT) { line[x - lx] = target_read(s, in, 1); continue; }
                    double ux = fx - 0.5, uy = fy - 0.5;
                    int px = (int)(ux + 65536) - 65536, py = (int)(uy + 65536) - 65536;
                    float p = (float)(ux - px), q = (float)(uy - py);
                    int px1 = px + 1 < s->w ? px + 1 : s->w - 1, py1 = py + 1 < s->h ? py + 1 : s->h - 1;
                    px = px < 0 ? 0 : px, py = py < 0 ? 0 : py;
                    size_t r0 = (size_t)py * (size_t)s->w, r1 = (size_t)py1 * (size_t)s->w;
                    V c = target_read(s, r0 + (size_t)px, 1), d = target_read(s, r1 + (size_t)px, 1);
                    c += (target_read(s, r0 + (size_t)px1, 1) - c) * v1(p), d += (target_read(s, r1 + (size_t)px1, 1) - d) * v1(p);
                    line[x - lx] = c + (d - c) * v1(q);
                }
        }
        free(line);
    }
    if (g->draw == &g->screen) g->drawn = 1;
}

static void clear_target(Gl *g, const Target *t, V color, int channels, int depth, float z, int stencil, unsigned s) {
    int x0 = 0, y0 = 0, x1 = t->w, y1 = t->h;
    if (g->scissor_test) {
        const int *c = g->scissor;
        x0 = c[0] > 0 ? c[0] : 0, y0 = c[1] > 0 ? c[1] : 0;
        if ((long long)c[0] + c[2] < x1) x1 = c[0] + c[2];
        if ((long long)c[1] + c[3] < y1) y1 = c[1] + c[3];
    }
    unsigned write = channels == 0 ? 0 : (channels & 1 ? 0xFF : 0) | (channels & 2 ? 0xFF00 : 0) | (channels & 4 ? 0xFF0000 : 0) | (channels & 8 ? 0xFF000000u : 0);
    if (t->srgb && channels) { V q = to_srgb(color); q[3] = color[3], color = q; }
    unsigned c8 = pack8(color);
    for (int y = y0; y < y1; y++) {
        size_t row = (size_t)y * (size_t)t->w;
        if (channels && t->store == GS_RGBA8) {
            unsigned *p = (unsigned *)t->px + row;
            if (write == ~0u) for (int x = x0; x < x1; x++) p[x] = c8;
            else for (int x = x0; x < x1; x++) p[x] = (p[x] & ~write) | (c8 & write);
        } else if (channels) {
            float *p = (float *)t->px + row * 4;
            for (int x = x0; x < x1; x++) for (int c = 0; c < 4; c++) if (channels >> c & 1) p[x * 4 + c] = color[c];
        }
        if (depth && t->px) for (int x = x0; x < x1; x++) ((float *)t->px)[row + (size_t)x] = z;
        if (stencil && t->stencil) for (int x = x0; x < x1; x++) t->stencil[row + (size_t)x] = (unsigned char)((t->stencil[row + (size_t)x] & ~g->st.write[0]) | (s & g->st.write[0]));
    }
}
void gl_clear(Gl *g, int mask) {
    if (mask & ~0x4500) { gl_fail(g, BAD_VALUE); return; }
    if (gl_framebuffer_status(g, g->draw) != 0x8CD5) { gl_fail(g, BAD_FRAMEBUFFER); return; }
    if (g->discard) return;
    Target t;
    if (mask & 0x4000)
        for (int i = 0; i < g->draw->draws; i++) {
            if (!g->draw->draw[i]) continue;
            target_of(&t, &g->draw->color[i]);
            if (t.px && (t.store == GS_INT || t.store == GS_UINT)) { gl_fail(g, BAD_OPERATION); return; }
            if (t.px) clear_target(g, &t, load4(g->clear_color), t.channels & g->color_mask, 0, 0, 0, 0);
        }
    if (mask & 0x100 && g->depth_mask) target_of(&t, &g->draw->depth), clear_target(g, &t, v1(0), 0, 1, g->clear_depth, 0, 0);
    if (mask & 0x400) target_of(&t, &g->draw->stencil), clear_target(g, &t, v1(0), 0, 0, 0, 1, (unsigned)g->clear_stencil);
    if (g->draw == &g->screen) g->drawn = 1;
}
void gl_clear_buffer(Gl *g, int buffer, int index, const float *f, const int *i, int whole) {
    Target t;
    if (gl_framebuffer_status(g, g->draw) != 0x8CD5) { gl_fail(g, BAD_FRAMEBUFFER); return; }
    if (index < 0 || (buffer == 0x1800 ? index >= 8 : index)) { gl_fail(g, BAD_VALUE); return; }
    if (buffer == 0x1800) {
        if (!g->draw->draw[index]) return;
        target_of(&t, &g->draw->color[index]);
        if (!t.px) return;
        if (whole != (t.store == GS_INT ? 1 : t.store == GS_UINT ? 2 : 0)) { gl_fail(g, BAD_OPERATION); return; }
        clear_target(g, &t, load4(whole ? (const void *)i : f), t.channels & g->color_mask, 0, 0, 0, 0);
    } else {
        if (f && g->depth_mask) target_of(&t, &g->draw->depth), clear_target(g, &t, v1(0), 0, 1, f[0] < 0 ? 0 : f[0] > 1 ? 1 : f[0], 0, 0);
        if (i) target_of(&t, &g->draw->stencil), clear_target(g, &t, v1(0), 0, 0, 0, 1, (unsigned)i[0]);
    }
    if (g->draw == &g->screen) g->drawn = 1;
}

/* ---- programs ---- */

void gl_compile(Gl *g, GlShader *s) {
    code_drop(s->code), free(s->log);
    s->code = NULL, s->log = NULL, s->compiled = 0;
    GlslShader *c = glsl_compile(s->source ? s->source : "", s->type == 0x8B31, (g->version == 2 ? GLSL_WEBGL2 : 0) | (g->extensions & GX_DERIVATIVES ? GLSL_DERIVATIVES : 0) | (g->extensions & GX_LOD ? GLSL_LOD : 0) | (g->extensions & GX_FRAG_DEPTH ? GLSL_FRAG_DEPTH : 0) | (g->extensions & GX_DRAW_BUFFERS ? GLSL_DRAW_BUFFERS : 0));
    if (!c) { gl_fail(g, NO_MEMORY); return; }
    if (!c->ok) {
        s->log = c->log, c->log = NULL;
        glsl_free(c);
        return;
    }
    if (!(s->code = calloc(1, sizeof(GlCode)))) { glsl_free(c); gl_fail(g, NO_MEMORY); return; }
    s->code->s = c, s->code->refs = 1;
    s->compiled = 1;
}

static int type_number(GlslType t) {
    static const int SAMPLERS[] = {0x8B5E, 0x8B5F, 0x8B60, 0x8DC1, 0x8B62, 0x8DC5, 0x8DC4, 0x8DCA, 0x8DCB, 0x8DCC, 0x8DCF, 0x8DD2, 0x8DD3, 0x8DD4, 0x8DD7};
    static const int MATRICES[3][3] = {{0x8B5A, 0x8B65, 0x8B66}, {0x8B67, 0x8B5B, 0x8B68}, {0x8B69, 0x8B6A, 0x8B5C}};
    if (t.base >= G_SAMPLER2D) return SAMPLERS[t.base - G_SAMPLER2D];
    if (t.cols > 1) return MATRICES[t.cols - 2][t.rows - 2];
    switch (t.base) {
    case G_INT: return t.rows == 1 ? 0x1404 : 0x8B53 + t.rows - 2;
    case G_UINT: return t.rows == 1 ? 0x1405 : 0x8DC6 + t.rows - 2;
    case G_BOOL: return t.rows == 1 ? 0x8B56 : 0x8B57 + t.rows - 2;
    }
    return t.rows == 1 ? 0x1406 : 0x8B50 + t.rows - 2;
}

static int link_fail(GlProgram *p, const char *what, const char *why) {
    if (!p->log && (p->log = malloc(strlen(what) + strlen(why) + 8))) snprintf(p->log, strlen(what) + strlen(why) + 8, "%s%s%s\n", what, what[0] ? ": " : "", why);
    return 0;
}
static int same_type(GlslType a, GlslType b) { return a.base == b.base && a.cols == b.cols && a.rows == b.rows && a.array == b.array; }

static int link(GlProgram *p) {
    const GlslShader *v[2];
    for (int i = 0; i < 2; i++) {
        if (!p->shader[i] || !p->shader[i]->compiled) return link_fail(p, "", i ? "Fragment shader is not compiled." : "Vertex shader is not compiled.");
        p->code[i] = p->shader[i]->code, p->code[i]->refs++;
        v[i] = p->code[i]->s;
    }
    if (v[0]->version != v[1]->version) return link_fail(p, "", "Versions of linked shaders have to match.");
    /* attributes */
    if (!(p->attribs = calloc((size_t)v[0]->in_n + 1, sizeof(GlAttrib)))) return link_fail(p, "", "out of memory");
    unsigned taken = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < v[0]->in_n; i++) {
            const GlslVar *a = &v[0]->in[i];
            int at = a->location;
            if (!a->used) continue;
            for (int k = 0; k < p->wanted_n && at < 0; k++) if (!strcmp(p->wanted[k].name, a->name)) at = p->wanted[k].index;
            if ((at < 0) != pass) continue;
            unsigned need = (1u << a->t.cols) - 1;
            if (at < 0) for (at = 0; at < 16 && (taken & need << at); at++) (void)0;
            if (at + a->t.cols > 16) return link_fail(p, a->name, "Too many attributes, or a location that is too high");
            if (taken & need << at) return link_fail(p, a->name, "Attribute locations overlap");
            taken |= need << at;
            GlAttrib *o = &p->attribs[p->attribs_n++];
            snprintf(o->name, sizeof(o->name), "%s", a->name);
            o->t = a->t, o->type = type_number(a->t), o->size = 1, o->location = at, o->reg = a->reg;
        }
    /* varyings */
    int most = 0;
    for (int i = 0; i < v[1]->in_n; i++) most += glsl_words(v[1], v[1]->in[i].t);
    if (most > 124) return link_fail(p, "", "Too many varyings");
    if (!(p->vary = calloc((size_t)most + 1, sizeof(p->vary[0])))) return link_fail(p, "", "out of memory");
    for (int i = 0; i < v[1]->in_n; i++) {
        const GlslVar *a = &v[1]->in[i], *b = NULL;
        for (int k = 0; k < v[0]->out_n; k++) if (!strcmp(v[0]->out[k].name, a->name)) b = &v[0]->out[k];
        if (!b) {
            if (!a->used) continue;
            return link_fail(p, a->name, "This varying of the fragment shader is not declared in the vertex shader");
        }
        if (!same_type(a->t, b->t) || a->flat != b->flat) return link_fail(p, a->name, "Types of this varying differ between the shaders");
        if (!a->used) continue;
        for (int k = 0; k < glsl_words(v[1], a->t); k++) p->vary[p->vary_n].from = b->reg + k, p->vary[p->vary_n].to = a->reg + k, p->vary[p->vary_n++].flat = a->flat || a->t.base != G_FLOAT;
    }
    /* uniforms */
    if (!(p->uniforms = calloc((size_t)(v[0]->uniforms_n + v[1]->uniforms_n) + 1, sizeof(GlUniform)))) return link_fail(p, "", "out of memory");
    for (int s = 0; s < 2; s++) {
        int blocks[24];
        for (int i = 0; i < v[s]->blocks_n; i++) {
            const GlslBlock *b = &v[s]->blocks[i];
            char name[72];
            int k = 0;
            if (b->array) snprintf(name, sizeof(name), "%s[%d]", b->name, b->array - 1);
            else snprintf(name, sizeof(name), "%s", b->name);
            while (k < p->blocks_n && strcmp(p->blocks[k].name, name)) k++;
            if (k == p->blocks_n) {
                if (k == 24) return link_fail(p, name, "Too many uniform blocks");
                p->blocks[k] = (GlUniformBlock){{0}, b->words, 0, {-1, -1}};
                snprintf(p->blocks[k].name, sizeof(p->blocks[k].name), "%s", name);
                p->blocks_n++;
            } else if (p->blocks[k].words != b->words) return link_fail(p, name, "Uniform blocks of this name differ between the shaders");
            p->blocks[k].in[s] = i;
            blocks[i] = k;
        }
        for (int i = 0; i < v[s]->uniforms_n; i++) {
            const GlslUniform *a = &v[s]->uniforms[i];
            int k = 0, block = a->block ? blocks[a->block - 1] : -1;
            while (k < p->uniforms_n && (strcmp(p->uniforms[k].name, a->name) || p->uniforms[k].block != block)) k++;
            GlUniform *u = &p->uniforms[k];
            if (k == p->uniforms_n) {
                p->uniforms_n++;
                snprintf(u->name, sizeof(u->name), "%s", a->name);
                u->t = a->t, u->type = type_number(a->t), u->size = a->t.array ? a->t.array : 1, u->at[0] = u->at[1] = -1, u->block = block;
                u->offset = block < 0 ? -1 : a->at * 4, u->stride = block < 0 ? -1 : a->step * 4, u->matrix_stride = block < 0 ? -1 : a->column * 4, u->row_major = block >= 0 && a->t.row_major;
                u->location = -1;
                if (block < 0) u->location = p->locations, p->locations += u->size;
            } else if (!same_type(u->t, a->t)) return link_fail(p, a->name, "Types of this uniform differ between the shaders");
            u->at[s] = block < 0 ? a->at : -1, u->step[s] = a->step, u->column[s] = a->column;
        }
        if (!(p->memory[s] = calloc((size_t)v[s]->uniform_words + 4, 4))) return link_fail(p, "", "out of memory");
    }
    /* colours */
    memset(p->outputs, 0, sizeof(p->outputs));
    unsigned used = 0;
    for (int i = 0; i < v[1]->out_n; i++) {
        const GlslVar *o = &v[1]->out[i];
        int at = o->location, n = o->t.array ? o->t.array : 1;
        if (at < 0) {
            if (v[1]->out_n > 1) return link_fail(p, o->name, "With several outputs each needs a location");
            at = 0;
        }
        for (int k = 0; k < n; k++) {
            if (at + k >= 8 || used >> (at + k) & 1) return link_fail(p, o->name, "This output's location is too high, or taken");
            used |= 1u << (at + k);
            p->outputs[at + k] = o->reg + k * 4, p->output_type[at + k] = o->t.base == G_INT ? 1 : o->t.base == G_UINT ? 2 : 0;
        }
    }
    /* transform feedback */
    if (p->feedback_n) {
        if (!(p->caught = calloc((size_t)p->feedback_n, sizeof(p->caught[0])))) return link_fail(p, "", "out of memory");
        for (int i = 0; i < p->feedback_n; i++) {
            const char *name = p->feedback[i];
            GlslType t = {G_FLOAT, 1, 4, 0, 0, 0};
            int reg = 0;
            for (int k = 0; k < v[0]->out_n; k++) if (!strcmp(v[0]->out[k].name, name)) reg = v[0]->out[k].reg, t = v[0]->out[k].t;
            if (!strcmp(name, "gl_Position")) reg = v[0]->position;
            if (!strcmp(name, "gl_PointSize")) reg = v[0]->point_size, t.rows = 1;
            if (!reg) return link_fail(p, name, "Transform feedback varying is not declared");
            snprintf(p->caught[i].name, 64, "%s", name);
            p->caught[i].type = type_number(t), p->caught[i].size = t.array ? t.array : 1, p->caught[i].reg = reg, p->caught[i].words = glsl_words(v[0], t);
            p->caught_words += p->caught[i].words, p->caught_n++;
        }
        if (p->feedback_mode == 0x8C8D && p->feedback_n > 4) return link_fail(p, "", "Too many transform feedback varyings");
        if (p->caught_words > 128) return link_fail(p, "", "Too many transform feedback varyings");
        p->caught_mode = p->feedback_mode == 0x8C8D;
    }
    return 1;
}
void gl_link(Gl *g, GlProgram *p) {
    if (g->feedback->active && g->feedback->program == p) { gl_fail(g, BAD_OPERATION); return; }
    program_clear(p);
    free(p->log);
    p->log = NULL;
    p->linked = link(p);
    if (!p->linked) {
        char *log = p->log;
        p->log = NULL;
        program_clear(p);
        p->log = log;
    }
}
void gl_use(Gl *g, GlProgram *p) {
    if ((p && !p->linked) || (g->feedback->active && !g->feedback->paused)) { gl_fail(g, BAD_OPERATION); return; }
    hold(&g->program, p);
}

GlUniform *gl_uniform(GlProgram *p, int location, int *element) {
    for (int i = 0; i < p->uniforms_n; i++) {
        GlUniform *u = &p->uniforms[i];
        if (u->location < 0 || location < u->location || location >= u->location + u->size) continue;
        if (element) *element = location - u->location;
        return u;
    }
    return NULL;
}
int gl_uniform_location(GlProgram *p, const char *name) {
    size_t n = strlen(name);
    int element = 0;
    if (n > 2 && name[n - 1] == ']') { /* the last brackets */
        size_t k = n - 2, by = 1;
        for (; k > 0 && name[k] >= '0' && name[k] <= '9'; k--, by *= 10) element += (int)((size_t)(name[k] - '0') * (by < 1000000 ? by : 0));
        if (name[k] != '[' || k == n - 2) return -1;
        n = k;
    } else element = -1;
    for (int i = 0; i < p->uniforms_n; i++) {
        const GlUniform *u = &p->uniforms[i];
        size_t have = strlen(u->name) - (u->t.array ? 3 : 0);
        if (u->location < 0 || have != n || memcmp(u->name, name, n) || (element >= 0 && !u->t.array) || element >= u->size) continue;
        return u->location + (element > 0 ? element : 0);
    }
    return -1;
}
void gl_set_uniform(Gl *g, int location, int comps, int kind, const void *values, int n) {
    GlProgram *p = g->program;
    int first;
    if (location == -1) return;
    GlUniform *u = p ? gl_uniform(p, location, &first) : NULL;
    if (!u) { gl_fail(g, BAD_OPERATION); return; }
    int b = u->t.base, ok = u->t.cols == 1 && u->t.rows == comps && (n <= 1 || u->t.array);
    ok &= b == G_FLOAT ? kind == 0 : b == G_BOOL ? 1 : b == G_UINT ? kind == 2 : kind == 1;
    if (!ok) { gl_fail(g, BAD_OPERATION); return; }
    const unsigned *v = values;
    if (b >= G_SAMPLER2D) for (int i = 0; i < n; i++) if (v[i] >= 32) { gl_fail(g, BAD_VALUE); return; }
    if (n > u->size - first) n = u->size - first;
    for (int s = 0; s < 2; s++) {
        if (u->at[s] < 0) continue;
        unsigned *to = p->memory[s] + u->at[s] + first * u->step[s];
        for (int i = 0; i < n; i++) for (int c = 0; c < comps; c++) {
            unsigned x = v[i * comps + c];
            if (b == G_BOOL) x = kind ? x != 0 : (x & 0x7FFFFFFF) != 0;
            to[i * u->step[s] + c] = x;
        }
    }
}
void gl_set_matrix(Gl *g, int location, int cols, int rows, int transpose, const float *v, int n) {
    GlProgram *p = g->program;
    int first;
    if (location == -1) return;
    if (transpose && g->version == 1) { gl_fail(g, BAD_VALUE); return; }
    GlUniform *u = p ? gl_uniform(p, location, &first) : NULL;
    if (!u || u->t.cols != cols || u->t.rows != rows || (n > 1 && !u->t.array)) { gl_fail(g, BAD_OPERATION); return; }
    if (n > u->size - first) n = u->size - first;
    for (int s = 0; s < 2; s++) {
        if (u->at[s] < 0) continue;
        float *to = (float *)p->memory[s] + u->at[s] + first * u->step[s];
        for (int i = 0; i < n; i++) for (int c = 0; c < cols; c++) for (int r = 0; r < rows; r++) to[i * u->step[s] + c * rows + r] = v[i * cols * rows + (transpose ? r * cols + c : c * rows + r)];
    }
}

/* ---- arrays, feedback ---- */

void gl_bind_vao(Gl *g, GlVao *v) {
    if (v) v->used = 1;
    hold(&g->vao, v ? v : &g->vao0);
}
void gl_attrib_pointer(Gl *g, unsigned i, int size, int type, int normal, int whole, int stride, long long offset) {
    static const unsigned char BYTES[] = {1, 1, 2, 2, 4, 4, 4, 0, 0, 0, 0, 2};
    int packed = type == 0x8368 || type == 0x8D9F;
    if (i >= 16 || size < 1 || size > 4 || stride < 0 || stride > 255 || offset < 0) { gl_fail(g, BAD_VALUE); return; }
    if (packed ? g->version == 1 || whole : type < 0x1400 || type > 0x140B || !BYTES[type - 0x1400] || (g->version == 1 && (type == 0x1404 || type == 0x1405 || type == 0x140B)) || (whole && type >= 0x1406)) { gl_fail(g, BAD_ENUM); return; }
    int each = packed ? 4 : BYTES[type - 0x1400];
    if (offset % each || stride % each || (packed && size != 4) || (!g->array && offset)) { gl_fail(g, BAD_OPERATION); return; }
    GlArray *a = &g->vao->a[i];
    hold(&a->buffer, g->array);
    a->size = size, a->type = type, a->normal = normal, a->whole = whole, a->stride = stride, a->offset = offset;
}
void gl_bind_feedback(Gl *g, GlFeedback *f) {
    if (g->feedback->active && !g->feedback->paused) { gl_fail(g, BAD_OPERATION); return; }
    hold(&g->feedback, f ? f : &g->feedback0);
}
void gl_begin_feedback(Gl *g, int mode) {
    GlFeedback *f = g->feedback;
    GlProgram *p = g->program;
    if (mode != 0 && mode != 1 && mode != 4) { gl_fail(g, BAD_ENUM); return; }
    if (f->active || !p || !p->caught_n) { gl_fail(g, BAD_OPERATION); return; }
    for (int i = 0; i < (p->caught_mode ? p->caught_n : 1); i++) if (!f->to[i].b) { gl_fail(g, BAD_OPERATION); return; }
    f->active = 1, f->paused = 0, f->mode = mode;
    memset(f->written, 0, sizeof(f->written));
    hold(&f->program, p);
}
void gl_end_feedback(Gl *g) {
    if (!g->feedback->active) { gl_fail(g, BAD_OPERATION); return; }
    g->feedback->active = g->feedback->paused = 0;
    hold(&g->feedback->program, NULL);
}
