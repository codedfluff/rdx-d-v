/* glsl.h - shaders in the web's language (GLSL ES 1.00 and 3.00), compiled
   to instructions that each work on GLSL_LANES pixels (or corners) at once.

   A value is a number per lane, 32 bits: a float, an int, or a truth (0 or
   all ones). Vectors are taken apart, functions are put in where they are
   called, and "if" and loops switch lanes off: no lane ever goes its own
   way. Pixels come in squares of 2x2 (lanes 4n to 4n+3: left above, right
   above, left below, right below), for dFdx and the choice of mipmaps. */
#pragma once
#include "rdx.h"

#define GLSL_LANES 64

enum { G_VOID, G_FLOAT, G_INT, G_UINT, G_BOOL, G_STRUCT,
       G_SAMPLER2D, G_SAMPLER3D, G_SAMPLERCUBE, G_SAMPLER2DARRAY, G_SAMPLER2DSHADOW, G_SAMPLERCUBESHADOW, G_SAMPLER2DARRAYSHADOW,
       G_ISAMPLER2D, G_ISAMPLER3D, G_ISAMPLERCUBE, G_ISAMPLER2DARRAY, G_USAMPLER2D, G_USAMPLER3D, G_USAMPLERCUBE, G_USAMPLER2DARRAY };
typedef struct {
    unsigned char base, cols, rows;     /* cols 1: a number or vector; 2 to 4: a matrix */
    unsigned char row_major;            /* (in a uniform block) */
    short strukt;                       /* G_STRUCT: which */
    unsigned short array;               /* 0: none */
} GlslType;

typedef struct {
    char name[64];
    GlslType t;
    int location;                       /* layout(location = n), or -1 */
    int reg;                            /* attributes, varyings, outputs: its first register (4 bytes * lanes each) */
    int flat;
    int used;
} GlslVar;

/* One number, vector or matrix (or array of them) of the uniforms. */
typedef struct {
    char name[128];                     /* "lights[2].color", "bones[0]" */
    GlslType t;
    int block;                          /* 0: none; else its number + 1 */
    int at;                             /* where: in words of 4 bytes */
    int step, column;                   /* words from one of an array to the next; from a matrix's column (or row) to the next */
} GlslUniform;
typedef struct { char name[64]; int binding, words, array; } GlslBlock; /* array: "name[array - 1]", 0: not one of several */

typedef struct GlslIns { unsigned short op; int x, d, a, b, c; } GlslIns;

typedef struct {
    int vertex, version;                /* 100 or 300 */
    int ok;
    char *log;                          /* what was wrong */
    GlslVar *in, *out;                  /* attributes or varyings; varyings or colours */
    int in_n, out_n;
    GlslUniform *uniforms;
    int uniforms_n, uniform_words;      /* (those outside of blocks) */
    GlslBlock *blocks;
    int blocks_n;
    /* what is run */
    GlslIns *pre, *code;                /* once for each drawing; for each load of lanes */
    int pre_n, code_n, regs;            /* how many registers */
    struct { int reg; unsigned v; } *consts;
    int consts_n;
    int all, kill;                      /* registers: lanes there are; lanes thrown away (0: never) */
    int position, point_size, frag_coord, front, point_coord, depth, vertex_id, instance_id; /* registers, 0: not used */
} GlslShader;

/* what the shaders of a context may use: version 3.00, and extensions of 1.00 */
enum { GLSL_WEBGL2 = 1, GLSL_DERIVATIVES = 2, GLSL_LOD = 4, GLSL_FRAG_DEPTH = 8, GLSL_DRAW_BUFFERS = 16 };
GlslShader *glsl_compile(const char *text, int vertex, int may); /* never NULL but when memory is out; see ok and log */
void glsl_free(GlslShader *s);
int glsl_words(const GlslShader *s, GlslType t); /* registers a value takes */

/* What a texture is asked for: up to 64 places at once. */
typedef struct {
    int unit, type;                     /* which texture unit; G_SAMPLER... */
    int kind;                           /* 0: mipmap by the change between pixels (+ bias), 1: lod given, 2: changes given, 3: one texel, 4: size, 5: like 0, but the largest (in a vertex shader) */
    int offset[3];
    const float *at[4];                 /* x, y, z or layer, what to compare with */
    const float *lod;                   /* the bias, or the lod (kinds 3 and 4: int) */
    const float *dx[3], *dy[3];
    int groups;                         /* how many fours of lanes */
    float *out[4];
} GlslTexture;

typedef struct GlslRun {
    const unsigned *uniforms;
    const unsigned *blocks[24];         /* (by the block's number in the shader) */
    unsigned blocks_words[24];
    void (*texture)(struct GlslRun *r, const GlslTexture *t);
    void *data;
    long long fuel;                     /* jumps back it may still do; below 0: it was stopped */
} GlslRun;

/* The registers are the caller's: s->regs * GLSL_LANES * 4 bytes, on 16. */
void glsl_begin(const GlslShader *s, unsigned *regs, GlslRun *r);          /* before a drawing */
void glsl_run(const GlslShader *s, unsigned *regs, GlslRun *r, int lanes); /* one load */
