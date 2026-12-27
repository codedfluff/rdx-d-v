/* softgl.h - OpenGL ES 2 and 3 as the web has them (WebGL 1 and 2), drawn by
   the processor: all cores work on bands of the picture. The state lies open
   here; what changes it goes through the functions, which note mistakes for
   gl_error. Numbers for modes, formats and names are those of OpenGL. */
#pragma once
#include "glsl.h"

enum { GO_BUFFER = 1, GO_TEXTURE, GO_RENDERBUFFER, GO_FRAMEBUFFER, GO_SHADER, GO_PROGRAM, GO_VAO, GO_SAMPLER, GO_QUERY, GO_SYNC, GO_FEEDBACK };
/* What all objects begin with. An object goes when nobody holds it: its
   maker does until gl_delete, and so does everything it is bound to. */
typedef struct GlObj {
    int kind, refs, deleted, bound;     /* bound: it was, once */
    void *js;                           /* the maker's own */
    struct Gl *gl;
    struct GlObj *next, **back;
} GlObj;

typedef struct { GlObj o; unsigned char *data; size_t size; int usage, target; } GlBuffer; /* target: the first it was bound to */

/* How texels are kept: 4 bytes, 4 floats, 4 ints, or a depth (a float). */
enum { GS_NONE, GS_RGBA8, GS_FLOAT, GS_INT, GS_UINT, GS_DEPTH, GS_STENCIL };
typedef struct {
    int id;                             /* RGBA8, R16F...: the sized format */
    int base, type;                     /* RGBA, RG_INTEGER...; the type for reading */
    unsigned char store, channels, srgb, renders, filters;
    unsigned char r, g, b, a, d, s;     /* bits */
    unsigned char snorm;
} GlFormat;
typedef struct {
    int w, h, d;
    const GlFormat *f;                  /* NULL: nothing here */
    void *px;                           /* row 0 is the lowest (t = 0) */
    unsigned char *stencil;
} GlImage;

typedef struct { int min, mag, wrap[3], compare, func; float min_lod, max_lod; } GlSampling;
#define GL_LEVELS 15
typedef struct {
    GlObj o;
    int target;                         /* TEXTURE_2D..., 0: not bound yet */
    GlImage img[6][GL_LEVELS];          /* by the cube's sides */
    GlSampling s;
    int base, most, fixed;              /* first and last level; levels of texStorage */
    int version, checked, complete, last; /* (whether it can be drawn with, worked out again after a change) */
} GlTextureObj;
typedef struct { GlObj o; GlSampling s; } GlSampler;
typedef struct { GlObj o; GlImage img; int samples; } GlRenderbuffer;
typedef struct { GlTextureObj *t; GlRenderbuffer *r; int face, level, layer; } GlAttachment;
typedef struct { GlObj o; GlAttachment color[8], depth, stencil; int draw[8], read, draws; } GlFramebuffer;

typedef struct { GlslShader *s; int refs; } GlCode;
typedef struct { GlObj o; int type; char *source; char *log; GlCode *code; int compiled; } GlShader;

/* A uniform (with all its array): where it is in the two shaders (-1: not). */
typedef struct {
    char name[128];
    GlslType t;
    int type, size;                     /* FLOAT_VEC3...; elements */
    int at[2], step[2], column[2];
    int block, offset, stride, matrix_stride, row_major; /* block -1: none; in bytes */
    int location;                       /* of its first element */
} GlUniform;
typedef struct { char name[72]; int words, binding, in[2]; } GlUniformBlock; /* in: its number in each shader, or -1 */
typedef struct { char name[64]; int type, size, location; GlslType t; int reg; } GlAttrib;
typedef struct {
    GlObj o;
    GlShader *shader[2];                /* vertex, fragment */
    struct { char name[64]; int index; } wanted[32]; /* bindAttribLocation */
    int wanted_n;
    char **feedback;                    /* transformFeedbackVaryings: for the next link */
    int feedback_n, feedback_mode;
    char *log;
    int linked;
    /* the linked program */
    GlCode *code[2];
    unsigned *memory[2];                /* the uniforms, for each shader */
    GlUniform *uniforms;
    int uniforms_n, locations;
    GlUniformBlock blocks[48];
    int blocks_n;
    GlAttrib *attribs;
    int attribs_n;
    struct { int from, to, flat; } *vary; /* varyings, number by number: register in the vertex shader and in the other */
    int vary_n;
    struct { char name[64]; int type, size, reg, words; } *caught; /* what transform feedback writes */
    int caught_n, caught_mode, caught_words;
    int outputs[8], output_type[8];     /* for each colour buffer: the register, or 0; 0 float, 1 int, 2 uint */
} GlProgram;

typedef struct { GlBuffer *buffer; int on, size, type, normal, whole, stride, divisor; long long offset; } GlArray;
typedef struct { GlObj o; GlArray a[16]; GlBuffer *elements; int used; } GlVao;
typedef struct { GlObj o; int target; unsigned long long count; int active; } GlQuery;
typedef struct { GlObj o; } GlSync;
typedef struct { GlBuffer *b; long long offset, size; } GlRange; /* size 0: all of it */
typedef struct { GlObj o; GlRange to[4]; GlBuffer *general; int active, paused, mode; GlProgram *program; long long written[4]; } GlFeedback;

typedef struct { int func[2], ref[2]; unsigned mask[2], write[2]; int fail[2], zfail[2], pass[2]; } GlStencil; /* front, back */

typedef struct Gl {
    int version;                        /* 1 or 2 */
    int alpha, depth, stencil, premultiplied, preserve;
    int w, h;
    int drawn;                          /* something was drawn since gl_present */
    int error, lost;
    int extensions;                     /* GX_... that were asked for */
    GlObj *objects;
    GlFramebuffer screen;               /* what the page shows */
    GlRenderbuffer screen_color, screen_depth;
    /* bindings */
    GlBuffer *array, *copy_read, *copy_write, *pack, *unpack, *uniform;
    GlRange uniforms[24];
    GlTextureObj *bound[4][32]; /* 2D, cube, 3D, 2D array */
    GlSampler *sampler[32];
    int unit;
    GlRenderbuffer *renderbuffer;
    GlFramebuffer *draw, *read;         /* never NULL: &screen */
    GlProgram *program;
    GlVao vao0, *vao;
    GlFeedback feedback0, *feedback;
    GlQuery *query[2];                  /* samples; primitives written */
    /* state */
    int blend, cull, dither, depth_test, stencil_test, scissor_test, offset_fill, a2c, coverage, discard;
    int blend_eq[2], blend_src[2], blend_dst[2];
    float blend_color[4], clear_color[4], clear_depth;
    int clear_stencil;
    int color_mask, depth_mask;         /* color_mask: bits r g b a */
    int depth_func;
    float near_, far_;
    GlStencil st;
    int cull_face, front_face;
    float offset_factor, offset_units, line_width, coverage_value;
    int coverage_invert;
    int viewport[4], scissor[4];
    struct { float f[4]; int whole; } generic[16]; /* attributes without an array (whole: they are ints) */
    int pack_align, unpack_align, flip, premultiply, colorspace;
    int unpack_row, unpack_height, unpack_x, unpack_y, unpack_z, pack_row, pack_x, pack_y;
    int mipmap_hint, derivative_hint;
    struct GlWork *work;
    void *user;                         /* the maker's */
} Gl;

enum { GX_INSTANCED = 1, GX_VAO = 2, GX_UINT = 4, GX_FLOAT = 8, GX_HALF = 16, GX_DEPTH = 32, GX_MINMAX = 64, GX_DRAW_BUFFERS = 128, GX_SRGB = 256, GX_COLOR_FLOAT = 512, GX_FLOAT_LINEAR = 1024, GX_COLOR_HALF = 2048,
       GX_DERIVATIVES = 4096, GX_LOD = 8192, GX_FRAG_DEPTH = 16384, GX_MIP_TARGET = 32768 };

extern int (*gl_stop)(void);            /* asked now and then while shaders run: is it to end? */
extern void (*gl_gone)(GlObj *o);       /* told of an object that goes, if its `js` is set */

Gl *gl_new(int version, int w, int h, int alpha, int depth, int stencil, int premultiplied, int preserve);
void gl_free(Gl *g);
int gl_resize(Gl *g, int w, int h);
int gl_error(Gl *g);                    /* the first one since the last time */
void gl_fail(Gl *g, int error);
/* The picture as 0xAARRGGBB (not multiplied), top row first. With `shown`
   it was handed over: the next drawing begins empty (unless preserved). */
void gl_present(Gl *g, unsigned *out, int shown);

void *gl_make(Gl *g, int kind);
void gl_delete(Gl *g, GlObj *o);        /* (also takes it off where it is bound now) */
void gl_drop(void *o);                  /* one holder less */

int gl_bind_buffer(Gl *g, int target, GlBuffer *b);
GlBuffer **gl_buffer_at(Gl *g, int target); /* NULL: no such target */
void gl_bind_range(Gl *g, int target, unsigned index, GlBuffer *b, long long offset, long long size);
void gl_buffer_data(Gl *g, int target, const void *data, long long size, int usage);
void gl_buffer_sub(Gl *g, int target, long long at, const void *data, long long size);
void gl_copy_buffer(Gl *g, int from, int to, long long from_at, long long to_at, long long size);

void gl_active_texture(Gl *g, int unit);
void gl_bind_texture(Gl *g, int target, GlTextureObj *t);
void gl_bind_sampler(Gl *g, unsigned unit, GlSampler *s);
GlTextureObj *gl_texture_at(Gl *g, int target); /* the bound one; notes an error if there is none */
void gl_tex_parameter(Gl *g, GlTextureObj *t, GlSampler *s, int name, float v);
int gl_tex_parameter_get(Gl *g, GlTextureObj *t, GlSampler *s, int name, float *v); /* 0: no such */
/* How large a picture of this format and type is in memory, by the settings
   for unpacking (or packing); -1: they do not fit together (noted). */
long long gl_picture_size(Gl *g, int w, int h, int d, int format, int type, int packing);
/* data NULL: empty. raw: the data is tightly packed RGBA bytes, top row first (from a picture). */
void gl_tex_image(Gl *g, int target, int level, int internal, int w, int h, int d, int format, int type, const void *data, int raw);
void gl_tex_sub(Gl *g, int target, int level, int x, int y, int z, int w, int h, int d, int format, int type, const void *data, int raw);
void gl_tex_storage(Gl *g, int target, int levels, int internal, int w, int h, int d);
void gl_copy_tex(Gl *g, int target, int level, int internal, int sub, int tx, int ty, int tz, int x, int y, int w, int h);
void gl_mipmaps(Gl *g, int target);
void gl_renderbuffer_storage(Gl *g, int samples, int internal, int w, int h);
const GlFormat *gl_format(Gl *g, int internal, int format, int type);
const GlFormat *gl_format_id(int id);

int gl_framebuffer_status(Gl *g, GlFramebuffer *f);
GlAttachment *gl_attachment(Gl *g, GlFramebuffer *f, int which);
void gl_attach(Gl *g, int target, int which, GlTextureObj *t, GlRenderbuffer *r, int kind, int face, int level, int layer); /* kind: what the texture has to be, or 0 */
void gl_bind_framebuffer(Gl *g, int target, GlFramebuffer *f); /* NULL: the page's */
const GlImage *gl_attached(const GlAttachment *a, int *layer);
void gl_read_pixels(Gl *g, int x, int y, int w, int h, int format, int type, void *out, long long room);
void gl_blit(Gl *g, const int from[4], const int to[4], int mask, int filter);
void gl_clear(Gl *g, int mask);
void gl_clear_buffer(Gl *g, int buffer, int index, const float *f, const int *i, int whole); /* whole: 0 floats, 1 ints, 2 unsigned */

void gl_compile(Gl *g, GlShader *s);
void gl_link(Gl *g, GlProgram *p);
void gl_use(Gl *g, GlProgram *p);
/* A location: which uniform and element. Values: as many as fit the type. */
GlUniform *gl_uniform(GlProgram *p, int location, int *element);
int gl_uniform_location(GlProgram *p, const char *name);
void gl_set_uniform(Gl *g, int location, int comps, int kind /* 0 float, 1 int, 2 uint */, const void *v, int n);
void gl_set_matrix(Gl *g, int location, int cols, int rows, int transpose, const float *v, int n);

void gl_bind_vao(Gl *g, GlVao *v);
void gl_attrib_pointer(Gl *g, unsigned i, int size, int type, int normal, int whole, int stride, long long offset);
void gl_draw(Gl *g, int mode, long long first, long long count, int type /* 0: no indices */, long long offset, long long instances);
void gl_bind_feedback(Gl *g, GlFeedback *f);
void gl_begin_feedback(Gl *g, int mode);
void gl_end_feedback(Gl *g);
