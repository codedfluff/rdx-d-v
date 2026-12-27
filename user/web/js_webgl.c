/* web/js_webgl.c - WebGL 1 and 2 for scripts: contexts, their objects and
   some three hundred functions. Part of the browser (included after
   js_wasm.c). What they do is in softgl.c.

   Every object of a page (a buffer, a texture) has the GlObj in `extra` and
   its context in `target`. All functions are one native; `magic` says which. */
#include "gl_names.h"

enum { GK_LOCATION = 20, GK_INFO, GK_PRECISION, GK_CONTEXT }; /* fn_kind of CL_WEBGL objects; else a GO_ */
static int webgl_call(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static void webgl_make(void);
static JsObj *GlProtos[24], *GlProto1, *GlProto2;

/* name, arguments, 1: in both versions, 2: only in the second */
#define GL_CALLS(X) \
    X(activeTexture, 1, 1) X(attachShader, 2, 1) X(bindAttribLocation, 3, 1) X(bindRenderbuffer, 2, 1) X(blendColor, 4, 1) X(blendEquation, 1, 1) X(blendEquationSeparate, 2, 1) X(blendFunc, 2, 1) X(blendFuncSeparate, 4, 1) \
    X(bufferData, 3, 1) X(bufferSubData, 3, 1) X(checkFramebufferStatus, 1, 1) X(compileShader, 1, 1) X(compressedTexImage2D, 7, 1) X(compressedTexSubImage2D, 8, 1) X(copyTexImage2D, 8, 1) X(copyTexSubImage2D, 8, 1) \
    X(createBuffer, 0, 1) X(createFramebuffer, 0, 1) X(createProgram, 0, 1) X(createRenderbuffer, 0, 1) X(createShader, 1, 1) X(createTexture, 0, 1) X(cullFace, 1, 1) \
    X(deleteBuffer, 1, 1) X(deleteFramebuffer, 1, 1) X(deleteProgram, 1, 1) X(deleteRenderbuffer, 1, 1) X(deleteShader, 1, 1) X(deleteTexture, 1, 1) X(depthFunc, 1, 1) X(depthMask, 1, 1) X(depthRange, 2, 1) X(detachShader, 2, 1) \
    X(disable, 1, 1) X(enable, 1, 1) X(finish, 0, 1) X(flush, 0, 1) X(framebufferRenderbuffer, 4, 1) X(framebufferTexture2D, 5, 1) X(frontFace, 1, 1) X(generateMipmap, 1, 1) X(getActiveAttrib, 2, 1) X(getActiveUniform, 2, 1) \
    X(getAttachedShaders, 1, 1) X(getAttribLocation, 2, 1) X(getBufferParameter, 2, 1) X(getContextAttributes, 0, 1) X(getError, 0, 1) X(getExtension, 1, 1) X(getFramebufferAttachmentParameter, 3, 1) X(getParameter, 1, 1) \
    X(getProgramInfoLog, 1, 1) X(getProgramParameter, 2, 1) X(getRenderbufferParameter, 2, 1) X(getShaderInfoLog, 1, 1) X(getShaderParameter, 2, 1) X(getShaderPrecisionFormat, 2, 1) X(getShaderSource, 1, 1) X(getSupportedExtensions, 0, 1) \
    X(getTexParameter, 2, 1) X(getUniform, 2, 1) X(getUniformLocation, 2, 1) X(getVertexAttrib, 2, 1) X(getVertexAttribOffset, 2, 1) X(hint, 2, 1) X(isBuffer, 1, 1) X(isContextLost, 0, 1) X(isEnabled, 1, 1) X(isFramebuffer, 1, 1) X(isProgram, 1, 1) \
    X(isRenderbuffer, 1, 1) X(isShader, 1, 1) X(isTexture, 1, 1) X(lineWidth, 1, 1) X(linkProgram, 1, 1) X(pixelStorei, 2, 1) X(polygonOffset, 2, 1) X(readPixels, 7, 1) X(renderbufferStorage, 4, 1) X(sampleCoverage, 2, 1) X(shaderSource, 2, 1) \
    X(stencilFunc, 3, 1) X(stencilFuncSeparate, 4, 1) X(stencilMask, 1, 1) X(stencilMaskSeparate, 2, 1) X(stencilOp, 3, 1) X(stencilOpSeparate, 4, 1) X(texImage2D, 6, 1) X(texParameterf, 3, 1) X(texParameteri, 3, 1) X(texSubImage2D, 7, 1) \
    X(useProgram, 1, 1) X(validateProgram, 1, 1) X(bindBuffer, 2, 1) X(bindFramebuffer, 2, 1) X(bindTexture, 2, 1) X(clear, 1, 1) X(clearColor, 4, 1) X(clearDepth, 1, 1) X(clearStencil, 1, 1) X(colorMask, 4, 1) X(disableVertexAttribArray, 1, 1) \
    X(drawArrays, 3, 1) X(drawElements, 4, 1) X(enableVertexAttribArray, 1, 1) X(scissor, 4, 1) X(vertexAttribPointer, 6, 1) X(viewport, 4, 1) \
    X(uniform1f, 2, 1) X(uniform2f, 3, 1) X(uniform3f, 4, 1) X(uniform4f, 5, 1) X(uniform1i, 2, 1) X(uniform2i, 3, 1) X(uniform3i, 4, 1) X(uniform4i, 5, 1) X(uniform1ui, 2, 2) X(uniform2ui, 3, 2) X(uniform3ui, 4, 2) X(uniform4ui, 5, 2) \
    X(uniform1fv, 2, 1) X(uniform2fv, 2, 1) X(uniform3fv, 2, 1) X(uniform4fv, 2, 1) X(uniform1iv, 2, 1) X(uniform2iv, 2, 1) X(uniform3iv, 2, 1) X(uniform4iv, 2, 1) X(uniform1uiv, 2, 2) X(uniform2uiv, 2, 2) X(uniform3uiv, 2, 2) X(uniform4uiv, 2, 2) \
    X(uniformMatrix2fv, 3, 1) X(uniformMatrix3fv, 3, 1) X(uniformMatrix4fv, 3, 1) X(uniformMatrix2x3fv, 3, 2) X(uniformMatrix2x4fv, 3, 2) X(uniformMatrix3x2fv, 3, 2) X(uniformMatrix3x4fv, 3, 2) X(uniformMatrix4x2fv, 3, 2) X(uniformMatrix4x3fv, 3, 2) \
    X(vertexAttrib1f, 2, 1) X(vertexAttrib2f, 3, 1) X(vertexAttrib3f, 4, 1) X(vertexAttrib4f, 5, 1) X(vertexAttrib1fv, 2, 1) X(vertexAttrib2fv, 2, 1) X(vertexAttrib3fv, 2, 1) X(vertexAttrib4fv, 2, 1) \
    X(vertexAttribI4i, 5, 2) X(vertexAttribI4ui, 5, 2) X(vertexAttribI4iv, 2, 2) X(vertexAttribI4uiv, 2, 2) \
    X(beginQuery, 2, 2) X(beginTransformFeedback, 1, 2) X(bindBufferBase, 3, 2) X(bindBufferRange, 5, 2) X(bindSampler, 2, 2) X(bindTransformFeedback, 2, 2) X(bindVertexArray, 1, 2) X(blitFramebuffer, 10, 2) X(clientWaitSync, 3, 2) \
    X(compressedTexImage3D, 8, 2) X(compressedTexSubImage3D, 10, 2) X(copyBufferSubData, 5, 2) X(copyTexSubImage3D, 9, 2) X(createQuery, 0, 2) X(createSampler, 0, 2) X(createTransformFeedback, 0, 2) X(createVertexArray, 0, 2) \
    X(deleteQuery, 1, 2) X(deleteSampler, 1, 2) X(deleteSync, 1, 2) X(deleteTransformFeedback, 1, 2) X(deleteVertexArray, 1, 2) X(drawArraysInstanced, 4, 2) X(drawElementsInstanced, 5, 2) X(drawRangeElements, 6, 2) X(endQuery, 1, 2) X(endTransformFeedback, 0, 2) \
    X(fenceSync, 2, 2) X(framebufferTextureLayer, 5, 2) X(getActiveUniformBlockName, 2, 2) X(getActiveUniformBlockParameter, 3, 2) X(getActiveUniforms, 3, 2) X(getBufferSubData, 3, 2) X(getFragDataLocation, 2, 2) X(getIndexedParameter, 2, 2) \
    X(getInternalformatParameter, 3, 2) X(getQuery, 2, 2) X(getQueryParameter, 2, 2) X(getSamplerParameter, 2, 2) X(getSyncParameter, 2, 2) X(getTransformFeedbackVarying, 2, 2) X(getUniformBlockIndex, 2, 2) X(getUniformIndices, 2, 2) \
    X(invalidateFramebuffer, 2, 2) X(invalidateSubFramebuffer, 6, 2) X(isQuery, 1, 2) X(isSampler, 1, 2) X(isSync, 1, 2) X(isTransformFeedback, 1, 2) X(isVertexArray, 1, 2) X(pauseTransformFeedback, 0, 2) X(readBuffer, 1, 2) \
    X(renderbufferStorageMultisample, 5, 2) X(resumeTransformFeedback, 0, 2) X(samplerParameterf, 3, 2) X(samplerParameteri, 3, 2) X(texImage3D, 10, 2) X(texStorage2D, 5, 2) X(texStorage3D, 6, 2) X(texSubImage3D, 11, 2) \
    X(transformFeedbackVaryings, 3, 2) X(uniformBlockBinding, 3, 2) X(vertexAttribDivisor, 2, 2) X(vertexAttribIPointer, 5, 2) X(waitSync, 3, 2) X(clearBufferfi, 4, 2) X(clearBufferfv, 3, 2) X(clearBufferiv, 3, 2) X(clearBufferuiv, 3, 2) X(drawBuffers, 1, 2) \
    X(loseContext, 0, 3) X(restoreContext, 0, 3)
enum {
#define X(n, a, v) GLC_##n,
    GL_CALLS(X)
#undef X
    GLC_COUNT
};

/* Extensions: the versions they are for, what they allow, and what is on
   their object: numbers, and functions under another name. */
static const struct { const char *name; int versions, gives; const char *numbers; const char *calls; } GL_EXTENSIONS[] = {
    {"ANGLE_instanced_arrays", 1, GX_INSTANCED, "VERTEX_ATTRIB_ARRAY_DIVISOR_ANGLE=35070", "drawArraysInstancedANGLE=drawArraysInstanced drawElementsInstancedANGLE=drawElementsInstanced vertexAttribDivisorANGLE=vertexAttribDivisor"},
    {"EXT_blend_minmax", 1, GX_MINMAX, "MIN_EXT=32775 MAX_EXT=32776", ""},
    {"EXT_color_buffer_float", 2, GX_COLOR_FLOAT, "", ""},
    {"EXT_color_buffer_half_float", 3, GX_COLOR_HALF, "RGBA16F_EXT=34842 RGB16F_EXT=34843 FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE_EXT=33297 UNSIGNED_NORMALIZED_EXT=35863", ""},
    {"EXT_float_blend", 3, 0, "", ""}, {"EXT_frag_depth", 1, GX_FRAG_DEPTH, "", ""}, {"EXT_shader_texture_lod", 1, GX_LOD, "", ""},
    {"EXT_sRGB", 1, GX_SRGB, "SRGB_EXT=35904 SRGB_ALPHA_EXT=35906 SRGB8_ALPHA8_EXT=35907 FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING_EXT=33296", ""},
    {"EXT_texture_filter_anisotropic", 3, 0, "TEXTURE_MAX_ANISOTROPY_EXT=34046 MAX_TEXTURE_MAX_ANISOTROPY_EXT=34047", ""},
    {"OES_element_index_uint", 1, GX_UINT, "", ""}, {"OES_fbo_render_mipmap", 1, GX_MIP_TARGET, "", ""}, {"OES_standard_derivatives", 1, GX_DERIVATIVES, "FRAGMENT_SHADER_DERIVATIVE_HINT_OES=35723", ""},
    {"OES_texture_float", 1, GX_FLOAT, "", ""}, {"OES_texture_float_linear", 3, GX_FLOAT_LINEAR, "", ""}, {"OES_texture_half_float", 1, GX_HALF, "HALF_FLOAT_OES=36193", ""}, {"OES_texture_half_float_linear", 1, GX_FLOAT_LINEAR, "", ""},
    {"OES_vertex_array_object", 1, GX_VAO, "VERTEX_ARRAY_BINDING_OES=34229", "createVertexArrayOES=createVertexArray deleteVertexArrayOES=deleteVertexArray isVertexArrayOES=isVertexArray bindVertexArrayOES=bindVertexArray"},
    {"WEBGL_color_buffer_float", 1, GX_COLOR_FLOAT, "RGBA32F_EXT=34836 FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE_EXT=33297 UNSIGNED_NORMALIZED_EXT=35863", ""},
    {"WEBGL_debug_renderer_info", 3, 0, "UNMASKED_VENDOR_WEBGL=37445 UNMASKED_RENDERER_WEBGL=37446", ""}, {"WEBGL_depth_texture", 1, GX_DEPTH, "UNSIGNED_INT_24_8_WEBGL=34042", ""},
    {"WEBGL_draw_buffers", 1, GX_DRAW_BUFFERS, "COLOR_ATTACHMENT0_WEBGL=36064 COLOR_ATTACHMENT1_WEBGL=36065 COLOR_ATTACHMENT2_WEBGL=36066 COLOR_ATTACHMENT3_WEBGL=36067 COLOR_ATTACHMENT4_WEBGL=36068 COLOR_ATTACHMENT5_WEBGL=36069 COLOR_ATTACHMENT6_WEBGL=36070 COLOR_ATTACHMENT7_WEBGL=36071 "
        "DRAW_BUFFER0_WEBGL=34853 DRAW_BUFFER1_WEBGL=34854 DRAW_BUFFER2_WEBGL=34855 DRAW_BUFFER3_WEBGL=34856 DRAW_BUFFER4_WEBGL=34857 DRAW_BUFFER5_WEBGL=34858 DRAW_BUFFER6_WEBGL=34859 DRAW_BUFFER7_WEBGL=34860 MAX_COLOR_ATTACHMENTS_WEBGL=36063 MAX_DRAW_BUFFERS_WEBGL=34852",
        "drawBuffersWEBGL=drawBuffers"},
    {"WEBGL_lose_context", 3, 0, "", "loseContext=loseContext restoreContext=restoreContext"}};
#define GL_EXTENSIONS_N ((int)(sizeof(GL_EXTENSIONS) / sizeof(GL_EXTENSIONS[0])))

/* ---------------------------------------------------------------- objects */

static JsObj *gl_obj(int kind, JsObj *ctx, void *extra) {
    JsObj *o = obj_new_raw(CL_WEBGL, GlProtos[kind]);
    o->fn_kind = (unsigned char)kind;
    o->extra = extra;
    o->target = ctx;
    return o;
}
static void webgl_gone(GlObj *g) { ((JsObj *)g->js)->extra = NULL, g->js = NULL; }

static void webgl_free(JsObj *o) {
    if (!o->extra) return;
    if (o->fn_kind == GK_CONTEXT) {
        Gl *g = o->extra;
        Surface *s = g->user;
        if (s) s->gl = NULL, surface_drop(s);
        gl_free(g);
    } else if (o->fn_kind < GK_LOCATION) {
        GlObj *g = o->extra;
        g->js = NULL;
        gl_delete(g->gl, g);
    }
}
static void webgl_children(JsObj *o) { /* what is bound somewhere can be asked for again */
    if (o->fn_kind != GK_CONTEXT || !o->extra) return;
    for (GlObj *g = ((Gl *)o->extra)->objects; g; g = g->next) if (g->js && g->refs > !g->deleted) gc_push(&((JsObj *)g->js)->gc);
}
static void webgl_mark(void) {
    for (int i = 0; i < 24; i++) if (GlProtos[i]) gc_push(&GlProtos[i]->gc);
    if (GlProto1) gc_push(&GlProto1->gc), gc_push(&GlProto2->gc);
}

/* An object given as an argument: 0 if it is none of this kind (then an
   exception is there) or not to be used (then an error is noted: -1). */
static int gl_given(JsObj *ctx, Value v, int kind, void **out) {
    static const char *const NAMES[] = {"", "Buffer", "Texture", "Renderbuffer", "Framebuffer", "Shader", "Program", "VertexArrayObject", "Sampler", "Query", "Sync", "TransformFeedback"};
    char msg[80];
    *out = NULL;
    if (v.t == V_NULL || v.t == V_UNDEF) return 1;
    if (v.t != V_OBJ || v.u.o->cls != CL_WEBGL || v.u.o->fn_kind != kind) {
        snprintf(msg, sizeof(msg), "parameter is not of type 'WebGL%s'.", NAMES[kind]);
        return throw_type(msg, NULL, NULL), 0;
    }
    GlObj *o = v.u.o->extra;
    if (!o || v.u.o->target != ctx) return gl_fail(ctx->extra, 0x502), -1;
    *out = o;
    return 1;
}

/* The bytes of an ArrayBuffer or a view of one; each: how large its elements are. */
static int gl_bytes(Value v, unsigned char **p, size_t *len, int *each) {
    *p = NULL, *len = 0, *each = 1;
    if (v.t != V_OBJ) return 0;
    JsObj *o = v.u.o;
    if (o->cls == CL_BUFFER) *p = o->extra, *len = (size_t)o->extra_len;
    else if (is_typed(o)) *each = TYPED_BYTES[o->fn_kind], *p = typed_bytes(o), *len = (size_t)typed_len(o) * (size_t)*each;
    else if (o->cls == CL_DATAVIEW) *p = (unsigned char *)o->target->extra + o->magic, *len = (size_t)o->extra_len;
    else return 0;
    return 1;
}
/* Numbers from a list or typed array, as floats (kind 0) or ints. `tmp` is to be freed. */
static int gl_numbers(Value v, int kind, unsigned **out, int *n, unsigned **tmp) {
    *tmp = NULL, *n = 0;
    if (v.t != V_OBJ) return throw_type("The provided value cannot be converted to a sequence.", NULL, NULL);
    JsObj *o = v.u.o;
    if (is_typed(o) && (kind == 0 ? o->fn_kind == 8 : o->fn_kind == 6 || o->fn_kind == 7)) {
        *out = (unsigned *)typed_bytes(o), *n = typed_len(o);
        if (((u64)*out & 3) == 0) return C_NORMAL;
    }
    JsObj *list = NULL;
    int typed = is_typed(o), many = typed ? typed_len(o) : 0;
    if (!typed) {
        if (o->cls == CL_ARRAY) list = o;
        else TRY(iterate_to_array(v, &list));
        many = list->alen;
    }
    if (!(*tmp = malloc(sizeof(unsigned) * (size_t)(many + 1)))) return throw_error(RangeErrorProto, "out of memory");
    for (int i = 0; i < many; i++) {
        double d;
        if (typed) {
            Value x = typed_at(o, i);
            d = x.t == V_NUM ? x.u.n : 0;
        } else if (i >= list->alen) d = js_nan();
        else if (to_number(list->arr[i], &d) != C_NORMAL) { free(*tmp); *tmp = NULL; return C_THROW; }
        float f = (float)d;
        if (kind) (*tmp)[i] = to_uint32(d);
        else memcpy(&(*tmp)[i], &f, 4);
    }
    *out = *tmp, *n = many;
    return C_NORMAL;
}

/* A picture a page gives (an element, a bitmap, ImageData) as RGBA bytes, the
   top row first; w and h: 0, or how much of it is wanted. */
static int gl_picture(Value v, int *w, int *h, unsigned char **out, unsigned char **tmp) {
    Source s;
    *out = *tmp = NULL;
    Prop *p = v.t == V_OBJ && v.u.o->cls == CL_OBJECT ? own_prop(v.u.o, intern_c("data")) : NULL;
    if (p) {
        JsObj *data;
        int dw, dh;
        TRY(image_data_of(v, &data, &dw, &dh));
        if (!*w) *w = dw, *h = dh;
        if (*w == dw && *h <= dh) { *out = typed_bytes(data); return C_NORMAL; }
        if (*w > dw || *h > dh) return C_NORMAL;
        if (!(*tmp = malloc((size_t)*w * (size_t)*h * 4 + 4))) return throw_error(RangeErrorProto, "out of memory");
        for (int y = 0; y < *h; y++) memcpy(*tmp + (size_t)y * (size_t)*w * 4, typed_bytes(data) + (size_t)y * (size_t)dw * 4, (size_t)*w * 4);
        *out = *tmp;
        return C_NORMAL;
    }
    TRY(source_of(v, &s));
    if (s.tainted) return free(s.made), throw_dom("SecurityError", "The picture is from another site and may not be loaded.");
    if (!*w) *w = s.w, *h = s.h;
    if (!s.px || *w > s.w || *h > s.h || *w <= 0 || *h <= 0) return free(s.made), C_NORMAL;
    if (!(*tmp = malloc((size_t)*w * (size_t)*h * 4))) return free(s.made), throw_error(RangeErrorProto, "out of memory");
    for (int y = 0; y < *h; y++) {
        const unsigned *from = s.px + (size_t)y * (size_t)s.w;
        unsigned *to = (unsigned *)*tmp + (size_t)y * (size_t)*w;
        for (int x = 0; x < *w; x++) to[x] = (from[x] & 0xFF00FF00) | (from[x] >> 16 & 255) | (from[x] & 255) << 16;
    }
    free(s.made);
    *out = *tmp;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- answers */

static Value gl_js(void *o) { return o && ((GlObj *)o)->js ? v_obj(((GlObj *)o)->js) : v_null(); }
static Value gl_text(const char *s) { return v_str(str_new(s ? s : "", s ? (int)strlen(s) : 0)); }
static Value gl_list(int kind, const void *data, int n) { /* a typed array */
    JsObj *a = typed_new(kind, n);
    if (typed_len(a) == n && n) memcpy(typed_bytes(a), data, (size_t)n * (size_t)TYPED_BYTES[kind]);
    return v_obj(a);
}
static Value gl_info(const char *name, int type, int size) {
    JsObj *o = gl_obj(GK_INFO, NULL, NULL);
    prop_set_raw(o, S_name, gl_text(name), 0), prop_set_raw(o, intern_c("size"), v_num(size), 0), prop_set_raw(o, intern_c("type"), v_num(type), 0);
    return v_obj(o);
}

static Value gl_parameter(Gl *g, int name) {
    int two = g->version == 2;
    float f[4];
    switch (name) {
    case 0x1F00: return gl_text("RDX");
    case 0x1F01: return gl_text("RDX software renderer");
    case 0x9245: return gl_text("RDX");
    case 0x9246: return gl_text("RDX software renderer");
    case 0x1F02: return gl_text(two ? "WebGL 2.0 (RDX)" : "WebGL 1.0 (RDX)");
    case 0x8B8C: return gl_text(two ? "WebGL GLSL ES 3.00 (RDX)" : "WebGL GLSL ES 1.0 (RDX)");
    case 0xD33: case 0x851C: case 0x84E8: return v_num(8192);
    case 0xD3A: return gl_list(6, (int[]){8192, 8192}, 2);
    case 0x8869: return v_num(16);
    case 0x8DFB: case 0x8DFD: return v_num(1024);
    case 0x8DFC: return v_num(30);
    case 0x8B4D: return v_num(32);
    case 0x8B4C: case 0x8872: return v_num(16);
    case 0x846D: return gl_list(8, (float[]){1, 1024}, 2);
    case 0x846E: return gl_list(8, (float[]){1, 1}, 2);
    case 0xD50: return v_num(8);
    case 0xD52: case 0xD53: case 0xD54: case 0xD55: case 0xD56: case 0xD57: {
        const GlImage *m = gl_attached(name == 0xD56 ? &g->draw->depth : name == 0xD57 ? &g->draw->stencil : &g->draw->color[0], NULL);
        if (!m) return v_num(0);
        return v_num(name == 0xD52 ? m->f->r : name == 0xD53 ? m->f->g : name == 0xD54 ? m->f->b : name == 0xD55 ? m->f->a : name == 0xD56 ? m->f->d : m->f->s);
    }
    case 0x80A8: case 0x80A9: return v_num(0);
    case 0x86A3: return gl_list(7, NULL, 0);
    case 0x84FF: return v_num(1);
    case 0x8B9A: case 0x8B9B: {
        const GlImage *m = gl_attached(&g->read->color[g->read->read >= 0x8CE0 ? g->read->read - 0x8CE0 : 0], NULL);
        int whole = m && (m->f->store == GS_INT || m->f->store == GS_UINT);
        if (!m) return v_null();
        return v_num(name == 0x8B9A ? (whole ? (m->f->store == GS_INT ? 0x1404 : 0x1405) : m->f->store == GS_FLOAT ? 0x1406 : 0x1401) : whole ? 0x8D99 : 0x1908);
    }
    case 0x84E0: return v_num(0x84C0 + g->unit);
    case 0x8894: return gl_js(g->array);
    case 0x8895: return gl_js(g->vao->elements);
    case 0x8CA6: return gl_js(g->draw);
    case 0x8CA7: return gl_js(g->renderbuffer);
    case 0x8B8D: return gl_js(g->program);
    case 0x8069: return gl_js(g->bound[0][g->unit]);
    case 0x8514: return gl_js(g->bound[1][g->unit]);
    case 0xBE2: return v_bool(g->blend);
    case 0xB44: return v_bool(g->cull);
    case 0xBD0: return v_bool(g->dither);
    case 0xB71: return v_bool(g->depth_test);
    case 0xB90: return v_bool(g->stencil_test);
    case 0xC11: return v_bool(g->scissor_test);
    case 0x8037: return v_bool(g->offset_fill);
    case 0x809E: return v_bool(g->a2c);
    case 0x80A0: return v_bool(g->coverage);
    case 0x8009: case 0x883D: return v_num(g->blend_eq[name == 0x883D]);
    case 0x80C8: case 0x80CA: return v_num(g->blend_dst[name == 0x80CA]);
    case 0x80C9: case 0x80CB: return v_num(g->blend_src[name == 0x80CB]);
    case 0x8005: return gl_list(8, g->blend_color, 4);
    case 0xC22: return gl_list(8, g->clear_color, 4);
    case 0xB73: return v_num(g->clear_depth);
    case 0xB91: return v_num(g->clear_stencil);
    case 0xC23: {
        JsObj *a = new_array(0);
        for (int i = 0; i < 4; i++) arr_push(a, v_bool(g->color_mask >> i & 1));
        return v_obj(a);
    }
    case 0xB72: return v_bool(g->depth_mask);
    case 0xB74: return v_num(g->depth_func);
    case 0xB70: f[0] = g->near_, f[1] = g->far_; return gl_list(8, f, 2);
    case 0xB45: return v_num(g->cull_face);
    case 0xB46: return v_num(g->front_face);
    case 0xB21: return v_num(g->line_width);
    case 0x8038: return v_num(g->offset_factor);
    case 0x2A00: return v_num(g->offset_units);
    case 0x80AA: return v_num(g->coverage_value);
    case 0x80AB: return v_bool(g->coverage_invert);
    case 0xBA2: return gl_list(6, g->viewport, 4);
    case 0xC10: return gl_list(6, g->scissor, 4);
    case 0xB92: case 0x8800: return v_num(g->st.func[name == 0x8800]);
    case 0xB97: case 0x8CA3: return v_num(g->st.ref[name == 0x8CA3]);
    case 0xB93: case 0x8CA4: return v_num(g->st.mask[name == 0x8CA4]);
    case 0xB98: case 0x8CA5: return v_num(g->st.write[name == 0x8CA5]);
    case 0xB94: case 0x8801: return v_num(g->st.fail[name == 0x8801]);
    case 0xB95: case 0x8802: return v_num(g->st.zfail[name == 0x8802]);
    case 0xB96: case 0x8803: return v_num(g->st.pass[name == 0x8803]);
    case 0xCF5: return v_num(g->unpack_align);
    case 0xD05: return v_num(g->pack_align);
    case 0x9240: return v_bool(g->flip);
    case 0x9241: return v_bool(g->premultiply);
    case 0x9243: return v_num(g->colorspace);
    case 0x8192: return v_num(g->mipmap_hint);
    case 0x8B8B: return v_num(g->derivative_hint);
    case 0x85B5: if (two || g->extensions & GX_VAO) return gl_js(g->vao); break;
    }
    if (name >= 0x8825 && name < 0x8825 + 8 && (two || g->extensions & GX_DRAW_BUFFERS)) return v_num(g->draw->draw[name - 0x8825]);
    if ((name == 0x8824 || name == 0x8CDF) && (two || g->extensions & GX_DRAW_BUFFERS)) return v_num(8);
    if (two)
        switch (name) {
        case 0xC02: return v_num(g->read->read);
        case 0xCF2: return v_num(g->unpack_row);
        case 0xCF3: return v_num(g->unpack_y);
        case 0xCF4: return v_num(g->unpack_x);
        case 0x806D: return v_num(g->unpack_z);
        case 0x806E: return v_num(g->unpack_height);
        case 0xD02: return v_num(g->pack_row);
        case 0xD03: return v_num(g->pack_y);
        case 0xD04: return v_num(g->pack_x);
        case 0x806A: return gl_js(g->bound[2][g->unit]);
        case 0x8C1D: return gl_js(g->bound[3][g->unit]);
        case 0x8919: return gl_js(g->sampler[g->unit]);
        case 0x8073: case 0x88FF: return v_num(2048);
        case 0x80E8: case 0x80E9: return v_num(1 << 20);
        case 0x84FD: return v_num(15);
        case 0x8B49: case 0x8B4A: return v_num(4096);
        case 0x8904: return v_num(-8);
        case 0x8905: return v_num(7);
        case 0x8B4B: case 0x9122: case 0x9125: return v_num(120);
        case 0x8C80: case 0x8C8B: return v_num(4);
        case 0x8C8A: return v_num(128);
        case 0x8C89: return v_bool(g->discard);
        case 0x8C8F: return gl_js(g->feedback->general);
        case 0x88ED: return gl_js(g->pack);
        case 0x88EF: return gl_js(g->unpack);
        case 0x8CAA: return gl_js(g->read);
        case 0x8F36: return gl_js(g->copy_read);
        case 0x8F37: return gl_js(g->copy_write);
        case 0x8A28: return gl_js(g->uniform);
        case 0x8D57: return v_num(4);
        case 0x8A2B: case 0x8A2D: return v_num(12);
        case 0x8A2E: case 0x8A2F: return v_num(24);
        case 0x8A30: return v_num(65536);
        case 0x8A31: case 0x8A33: return v_num(4096 + 12 * 16384);
        case 0x8A34: return v_num(256);
        case 0x9111: case 0x9247: return v_num(0);
        case 0x8D6B: return v_num(4294967294.0);
        case 0x8E25: return gl_js(g->feedback);
        case 0x8E23: return v_bool(g->feedback->paused);
        case 0x8E24: return v_bool(g->feedback->active);
        }
    gl_fail(g, 0x500);
    return v_null();
}

static Value gl_uniform_value(GlProgram *p, GlUniform *u, int element) {
    int s = u->at[0] >= 0 ? 0 : 1, n = u->t.cols * u->t.rows;
    const unsigned *v = p->memory[s] + u->at[s] + element * u->step[s];
    float f;
    if (u->t.base == G_BOOL) {
        if (n == 1) return v_bool(v[0] != 0);
        JsObj *a = new_array(0);
        for (int i = 0; i < n; i++) arr_push(a, v_bool(v[i] != 0));
        return v_obj(a);
    }
    if (n > 1) return gl_list(u->t.base == G_FLOAT ? 8 : u->t.base == G_UINT ? 7 : 6, v, n);
    memcpy(&f, v, 4);
    return v_num(u->t.base == G_FLOAT ? f : u->t.base == G_UINT ? (double)v[0] : (double)(int)v[0]);
}

static Value gl_attachment_value(Gl *g, int target, int which, int name) {
    if (target != 0x8D40 && !(g->version == 2 && (target == 0x8CA8 || target == 0x8CA9))) return gl_fail(g, 0x500), v_null();
    GlFramebuffer *f = target == 0x8CA8 ? g->read : g->draw;
    if (f == &g->screen && g->version == 1) return gl_fail(g, 0x502), v_null();
    const GlAttachment *a = gl_attachment(g, f, which);
    if (!a) return gl_fail(g, 0x500), v_null();
    const GlImage *m = gl_attached(a, NULL);
    if (name == 0x8CD0) return v_num(f == &g->screen ? (a->r ? 0x8218 : 0) : a->t ? 0x1702 : a->r ? 0x8D41 : 0);
    if (!a->t && !a->r) return (name == 0x8CD1 ? (void)0 : gl_fail(g, 0x500)), v_null();
    switch (name) {
    case 0x8CD1: return a->t ? gl_js(a->t) : gl_js(a->r);
    case 0x8CD2: if (a->t) return v_num(a->level); break;
    case 0x8CD3: if (a->t) return v_num(a->t->target == 0x8513 ? 0x8515 + a->face : 0); break;
    case 0x8CD4: if (a->t && g->version == 2) return v_num(a->layer); break;
    }
    if (m && (g->version == 2 || name == 0x8210 || name == 0x8211))
        switch (name) {
        case 0x8210: return v_num(m->f->srgb ? 0x8C40 : 0x2601);
        case 0x8211: return v_num(m->f->store == GS_FLOAT ? (m->f->snorm ? 0x8F9C : m->f->type == 0x8368 ? 0x8C17 : 0x1406) : m->f->store == GS_INT ? 0x1404 : m->f->store == GS_UINT ? 0x1405 : 0x8C17);
        case 0x8212: return v_num(m->f->r);
        case 0x8213: return v_num(m->f->g);
        case 0x8214: return v_num(m->f->b);
        case 0x8215: return v_num(m->f->a);
        case 0x8216: return v_num(m->f->d);
        case 0x8217: return v_num(m->f->s);
        }
    return gl_fail(g, 0x500), v_null();
}

static Value gl_block_value(GlProgram *p, unsigned i, int name, Gl *g) {
    if (i >= (unsigned)p->blocks_n) return gl_fail(g, 0x501), v_null();
    const GlUniformBlock *b = &p->blocks[i];
    unsigned list[1000];
    int n = 0;
    for (int k = 0; k < p->uniforms_n && n < 1000; k++) if (p->uniforms[k].block == (int)i) list[n++] = (unsigned)k;
    switch (name) {
    case 0x8A3F: return v_num(b->binding);
    case 0x8A40: return v_num(b->words * 4);
    case 0x8A42: return v_num(n);
    case 0x8A43: return gl_list(7, list, n);
    case 0x8A44: return v_bool(b->in[0] >= 0);
    case 0x8A46: return v_bool(b->in[1] >= 0);
    }
    return gl_fail(g, 0x500), v_null();
}

static int gl_extension(JsObj *ctx, const char *name, Value *ret) {
    Gl *g = ctx->extra;
    for (int i = 0; i < GL_EXTENSIONS_N; i++) {
        if (strcasecmp(GL_EXTENSIONS[i].name, name) || !(GL_EXTENSIONS[i].versions & g->version)) continue;
        char key[64];
        snprintf(key, sizeof(key), " %s", GL_EXTENSIONS[i].name); /* (kept on the context under a name no script uses) */
        Prop *p = own_prop(ctx, intern_c(key));
        if (p) return *ret = p->v, C_NORMAL;
        g->extensions |= GL_EXTENSIONS[i].gives;
        if (!strcmp(GL_EXTENSIONS[i].name, "OES_texture_float")) g->extensions |= GX_COLOR_FLOAT;
        if (!strcmp(GL_EXTENSIONS[i].name, "OES_texture_half_float")) g->extensions |= GX_COLOR_HALF;
        JsObj *o = new_object();
        for (int k = 0; k < 2; k++) {
            const char *s = k ? GL_EXTENSIONS[i].calls : GL_EXTENSIONS[i].numbers;
            while (*s) {
                char left[64], right[64];
                int a = 0, b = 0;
                while (*s && *s != '=') if (a < 63) left[a++] = *s++; else s++;
                s++;
                while (*s && *s != ' ') if (b < 63) right[b++] = *s++; else s++;
                while (*s == ' ') s++;
                left[a] = right[b] = 0;
                if (!k) {
                    long long v = 0;
                    for (const char *q = right; *q; q++) v = v * 10 + (*q - '0');
                    prop_set_raw(o, intern_c(left), v_num((double)v), P_READONLY);
                } else {
                    Prop *f = own_prop(GlProto2, intern_c(right));
                    int which = f ? f->v.u.o->magic & 0xFFFF : right[0] == 'l' ? GLC_loseContext : GLC_restoreContext;
                    define_method(o, left, webgl_call, 0, which)->target = ctx;
                }
            }
        }
        define_tag(o, GL_EXTENSIONS[i].name);
        define_hidden(ctx, key, v_obj(o));
        return *ret = v_obj(o), C_NORMAL;
    }
    *ret = v_null();
    return C_NORMAL;
}

/* ---------------------------------------------------------------- pictures into textures */

/* texImage2D, texSubImage2D, texImage3D, texSubImage3D: `at` counts the
   arguments before the size (or, without one, the format). */
static int gl_upload(JsObj *ctx, int which, Value *args, int argc, const double *d) {
    Gl *g = ctx->extra;
    int sub = which == GLC_texSubImage2D || which == GLC_texSubImage3D, three = which == GLC_texImage3D || which == GLC_texSubImage3D;
    int target = to_int32(d[0]), level = to_int32(d[1]), internal = 0, x = 0, y = 0, z = 0, w = 0, h = 0, depth = 1, k = 2;
    if (sub) {
        x = to_int32(d[k++]), y = to_int32(d[k++]);
        if (three) z = to_int32(d[k++]);
    } else internal = to_int32(d[k++]);
    int sized = three || argc >= 9;
    if (sized) {
        w = to_int32(d[k++]), h = to_int32(d[k++]);
        if (three) depth = to_int32(d[k++]);
        if (!sub && to_int32(d[k++])) return gl_fail(g, 0x501), C_NORMAL; /* (the border) */
    }
    int format = to_int32(d[k++]), type = to_int32(d[k++]);
    if (k >= argc) return throw_type("not enough arguments", NULL, NULL);
    Value s = args[k];
    unsigned char *p = NULL, *tmp = NULL;
    size_t len = 0;
    int each = 1, raw = 0;
    if (sized && (s.t == V_NULL || s.t == V_UNDEF)) {
        if (sub) return gl_fail(g, 0x501), C_NORMAL;
        if (g->unpack) return gl_fail(g, 0x502), C_NORMAL;
    } else if (sized && s.t == V_NUM) { /* from the buffer for pixels */
        long long need = gl_picture_size(g, w, h, depth, format, type, 0);
        if (!g->unpack) return gl_fail(g, 0x502), C_NORMAL;
        if (need < 0) return C_NORMAL;
        if (s.u.n < 0 || (long long)s.u.n + need > (long long)g->unpack->size) return gl_fail(g, 0x502), C_NORMAL;
        p = g->unpack->data + (long long)s.u.n;
    } else if (sized && gl_bytes(s, &p, &len, &each)) {
        long long need = gl_picture_size(g, w, h, depth, format, type, 0), skip = k + 1 < argc && args[k + 1].t == V_NUM ? (long long)d[k + 1] * each : 0;
        if (g->unpack) return gl_fail(g, 0x502), C_NORMAL;
        if (need < 0) return C_NORMAL;
        int kind = is_typed(s.u.o) ? s.u.o->fn_kind : 0; /* the array has to fit the type */
        int fits = !kind || (type == 0x1400 ? kind == 1 : type == 0x1401 ? kind == 2 || kind == 3 : type == 0x1402 ? kind == 4 : type == 0x1404 ? kind == 6 : type == 0x1406 ? kind == 8 : type == 0x1403 || type == 0x8033 || type == 0x8034 || type == 0x8363 || type == 0x140B || type == 0x8D61 ? kind == 5 : kind == 7);
        if (!fits || skip < 0 || skip + need > (long long)len) return gl_fail(g, 0x502), C_NORMAL;
        p += skip;
    } else {
        raw = 1;
        TRY(gl_picture(s, &w, &h, &p, &tmp));
        if (!p && sized) return gl_fail(g, 0x501), C_NORMAL;
        if (!p) return C_NORMAL; /* (not loaded yet) */
        if (depth != 1) return free(tmp), gl_fail(g, 0x501), C_NORMAL;
    }
    if (sub) gl_tex_sub(g, target, level, x, y, z, w, h, depth, format, type, p, raw);
    else gl_tex_image(g, target, level, internal, w, h, depth, format, type, p, raw), heap_since_gc += (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0) * 4;
    free(tmp);
    return C_NORMAL;
}

static void gl_enable(Gl *g, int name, int on) {
    int *at = name == 0xBE2 ? &g->blend : name == 0xB44 ? &g->cull : name == 0xBD0 ? &g->dither : name == 0xB71 ? &g->depth_test : name == 0xB90 ? &g->stencil_test : name == 0xC11 ? &g->scissor_test : name == 0x8037 ? &g->offset_fill : name == 0x809E ? &g->a2c : name == 0x80A0 ? &g->coverage : name == 0x8C89 && g->version == 2 ? &g->discard : NULL;
    if (at) *at = on;
    else gl_fail(g, 0x500);
}
static int blend_factor_ok(int f, int src) { return f == 0 || f == 1 || (f >= 0x300 && f <= 0x307) || (f == 0x308 && src) || (f >= 0x8001 && f <= 0x8004); }
/* the constant colour with the constant alpha: WebGL does not have it */
static int constant_pair(int a, int b) { return ((a == 0x8001 || a == 0x8002) && (b == 0x8003 || b == 0x8004)) || ((a == 0x8003 || a == 0x8004) && (b == 0x8001 || b == 0x8002)); }
static int blend_mode_ok(const Gl *g, int m) { return m == 0x8006 || m == 0x800A || m == 0x800B || ((m == 0x8007 || m == 0x8008) && (g->version == 2 || g->extensions & GX_MINMAX)); }
static int stencil_op_ok(int o) { return o == 0 || (o >= 0x1E00 && o <= 0x1E03) || o == 0x150A || o == 0x8507 || o == 0x8508; }

/* ---------------------------------------------------------------- the calls */

static JsObj *gl_context_of(JsObj *self, Value this_v) {
    JsObj *o = self->target ? self->target : this_v.t == V_OBJ ? this_v.u.o : NULL;
    return o && o->cls == CL_WEBGL && o->fn_kind == GK_CONTEXT ? o : NULL;
}

NATIVE(webgl_call) {
    UNUSED;
    JsObj *ctx = gl_context_of(self, this_v);
    int which = self->magic & 0xFFFF;
    double d[12];
    int e[12];
    *ret = v_undef();
    if (!ctx) return throw_type("Illegal invocation", NULL, NULL);
    Gl *g = ctx->extra;
    for (int i = 0; i < 12; i++) {
        Value v = ARG(i);
        d[i] = v.t == V_NUM ? v.u.n : v.t == V_OBJ || v.t == V_UNDEF ? js_nan() : 0;
        if (v.t != V_NUM && v.t != V_OBJ && v.t != V_UNDEF) TRY(to_number(v, &d[i]));
        e[i] = to_int32(d[i]);
    }
    if (g->lost && which != GLC_getError && which != GLC_isContextLost && which != GLC_restoreContext && which != GLC_getExtension && which != GLC_getContextAttributes) { /* nothing works any more */
        if (which >= GLC_getActiveAttrib && which <= GLC_getVertexAttribOffset) *ret = v_null();
        static const struct { int which, kind; } MAKERS[] = {{GLC_createBuffer, GO_BUFFER}, {GLC_createTexture, GO_TEXTURE}, {GLC_createProgram, GO_PROGRAM}, {GLC_createShader, GO_SHADER}, {GLC_createFramebuffer, GO_FRAMEBUFFER}, {GLC_createRenderbuffer, GO_RENDERBUFFER}, {GLC_createVertexArray, GO_VAO},
            {GLC_createSampler, GO_SAMPLER}, {GLC_createQuery, GO_QUERY}, {GLC_createTransformFeedback, GO_FEEDBACK}, {GLC_fenceSync, GO_SYNC}};
        for (int i = 0; i < 11; i++) if (MAKERS[i].which == which) *ret = v_obj(gl_obj(MAKERS[i].kind, ctx, NULL)); /* (one that does nothing) */
        if (which == GLC_getAttribLocation) *ret = v_num(-1);
        if (which == GLC_checkFramebufferStatus) *ret = v_num(0x8CDD);
        if (which >= GLC_isBuffer && which <= GLC_isTexture) *ret = v_bool(0);
        return C_NORMAL;
    }
/* n: which argument; NULL is let through */
#define TAKE(type, name, n, kind) type *name; { void *p_; int r_ = gl_given(ctx, ARG(n), kind, &p_); if (r_ < 1) return r_ ? C_NORMAL : C_THROW; name = p_; }
#define NEED(name) do { if (!name) return throw_type("parameter 1 is not of the type that is needed.", NULL, NULL); } while (0)
#define FAIL(code) do { gl_fail(g, code); return C_NORMAL; } while (0)
    unsigned *list = NULL, *tmp = NULL;
    int n = 0;
    switch (which) {
    case GLC_activeTexture: gl_active_texture(g, e[0]); break;
    case GLC_attachShader: case GLC_detachShader: {
        TAKE(GlProgram, p, 0, GO_PROGRAM) TAKE(GlShader, s, 1, GO_SHADER)
        NEED(p); NEED(s);
        GlShader **at = &p->shader[s->type == 0x8B30];
        if (which == GLC_attachShader) {
            if (*at) FAIL(0x502);
            *at = s, s->o.refs++;
        } else {
            if (*at != s) FAIL(0x502);
            *at = NULL, gl_drop(s);
        }
        break;
    }
    case GLC_bindAttribLocation: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        JsStr *name;
        NEED(p);
        TRY(to_string(ARG(2), &name));
        if (!strncmp(name->s, "gl_", 3)) FAIL(0x502);
        if (e[1] < 0 || e[1] >= 16 || name->len > 63) FAIL(0x501);
        int k = 0;
        while (k < p->wanted_n && strcmp(p->wanted[k].name, name->s)) k++;
        if (k == 32) break;
        snprintf(p->wanted[k].name, sizeof(p->wanted[k].name), "%s", name->s), p->wanted[k].index = e[1];
        if (k == p->wanted_n) p->wanted_n++;
        break;
    }
    case GLC_bindBuffer: { TAKE(GlBuffer, b, 1, GO_BUFFER) gl_bind_buffer(g, e[0], b); break; }
    case GLC_bindRenderbuffer: {
        TAKE(GlRenderbuffer, r, 1, GO_RENDERBUFFER)
        if (e[0] != 0x8D41) FAIL(0x500);
        if (r) r->o.refs++, r->o.bound = 1;
        gl_drop(g->renderbuffer), g->renderbuffer = r;
        break;
    }
    case GLC_bindFramebuffer: { TAKE(GlFramebuffer, f, 1, GO_FRAMEBUFFER) gl_bind_framebuffer(g, e[0], f); break; }
    case GLC_bindTexture: { TAKE(GlTextureObj, t, 1, GO_TEXTURE) gl_bind_texture(g, e[0], t); break; }
    case GLC_blendColor: for (int i = 0; i < 4; i++) g->blend_color[i] = g->version == 1 ? (d[i] > 0 ? d[i] < 1 ? (float)d[i] : 1 : 0) : (float)d[i]; break;
    case GLC_blendEquation: case GLC_blendEquationSeparate: {
        int b = which == GLC_blendEquation ? e[0] : e[1];
        if (!blend_mode_ok(g, e[0]) || !blend_mode_ok(g, b)) FAIL(0x500);
        g->blend_eq[0] = e[0], g->blend_eq[1] = b;
        break;
    }
    case GLC_blendFunc: case GLC_blendFuncSeparate: {
        int s = which == GLC_blendFunc ? e[0] : e[2], t = which == GLC_blendFunc ? e[1] : e[3];
        if (!blend_factor_ok(e[0], 1) || !blend_factor_ok(e[1], g->version == 2) || !blend_factor_ok(s, 1) || !blend_factor_ok(t, g->version == 2)) FAIL(0x500);
        if (constant_pair(e[0], e[1])) FAIL(0x502);
        g->blend_src[0] = e[0], g->blend_dst[0] = e[1], g->blend_src[1] = s, g->blend_dst[1] = t;
        break;
    }
    case GLC_bufferData: {
        unsigned char *p;
        size_t len;
        int each;
        if (ARG(1).t == V_NUM) { gl_buffer_data(g, e[0], NULL, (long long)d[1], e[2]); heap_since_gc += d[1] > 0 && d[1] < 1e9 ? (size_t)d[1] : 0; break; }
        if (ARG(1).t == V_NULL) FAIL(0x501);
        if (!gl_bytes(ARG(1), &p, &len, &each)) return throw_type("parameter 2 is not of type 'ArrayBufferView'.", NULL, NULL);
        if (argc > 3) { /* a part, in elements */
            size_t from = d[3] > 0 ? (size_t)d[3] * (size_t)each : 0, many = argc > 4 && d[4] > 0 ? (size_t)d[4] * (size_t)each : 0;
            if (from > len || many > len - from) FAIL(0x501);
            p += from, len = many ? many : len - from;
        }
        gl_buffer_data(g, e[0], p, (long long)len, e[2]);
        heap_since_gc += len;
        break;
    }
    case GLC_bufferSubData: {
        unsigned char *p;
        size_t len;
        int each;
        if (!gl_bytes(ARG(2), &p, &len, &each)) return throw_type("parameter 3 is not of type 'ArrayBufferView'.", NULL, NULL);
        if (argc > 3) {
            size_t from = d[3] > 0 ? (size_t)d[3] * (size_t)each : 0, many = argc > 4 && d[4] > 0 ? (size_t)d[4] * (size_t)each : 0;
            if (from > len || many > len - from) FAIL(0x501);
            p += from, len = many ? many : len - from;
        }
        gl_buffer_sub(g, e[0], (long long)d[1], p, (long long)len);
        break;
    }
    case GLC_checkFramebufferStatus:
        if (e[0] != 0x8D40 && !(g->version == 2 && (e[0] == 0x8CA8 || e[0] == 0x8CA9))) { *ret = v_num(0); FAIL(0x500); }
        *ret = v_num(gl_framebuffer_status(g, e[0] == 0x8CA8 ? g->read : g->draw));
        break;
    case GLC_compileShader: { TAKE(GlShader, s, 0, GO_SHADER) NEED(s); gl_compile(g, s); break; }
    case GLC_compressedTexImage2D: case GLC_compressedTexSubImage2D: case GLC_compressedTexImage3D: case GLC_compressedTexSubImage3D: FAIL(0x500);
    case GLC_copyTexImage2D: if (e[7]) FAIL(0x501); gl_copy_tex(g, e[0], e[1], e[2], 0, 0, 0, 0, e[3], e[4], e[5], e[6]); break;
    case GLC_copyTexSubImage2D: gl_copy_tex(g, e[0], e[1], 0, 1, e[2], e[3], 0, e[4], e[5], e[6], e[7]); break;
    case GLC_copyTexSubImage3D: gl_copy_tex(g, e[0], e[1], 0, 1, e[2], e[3], e[4], e[5], e[6], e[7], e[8]); break;
    case GLC_createShader: if (e[0] != 0x8B30 && e[0] != 0x8B31) { *ret = v_null(); FAIL(0x500); } /* fall through */
    case GLC_createBuffer: case GLC_createFramebuffer: case GLC_createProgram: case GLC_createRenderbuffer: case GLC_createTexture: case GLC_createQuery: case GLC_createSampler: case GLC_createTransformFeedback: case GLC_createVertexArray: {
        int kind = which == GLC_createBuffer ? GO_BUFFER : which == GLC_createFramebuffer ? GO_FRAMEBUFFER : which == GLC_createProgram ? GO_PROGRAM : which == GLC_createRenderbuffer ? GO_RENDERBUFFER : which == GLC_createShader ? GO_SHADER : which == GLC_createTexture ? GO_TEXTURE : which == GLC_createQuery ? GO_QUERY : which == GLC_createSampler ? GO_SAMPLER : which == GLC_createVertexArray ? GO_VAO : GO_FEEDBACK;
        GlObj *o = gl_make(g, kind);
        *ret = v_null();
        if (!o) break;
        if (kind == GO_SHADER) ((GlShader *)o)->type = e[0];
        JsObj *j = gl_obj(kind, ctx, o);
        o->js = j;
        *ret = v_obj(j);
        break;
    }
    case GLC_cullFace: if (e[0] != 0x404 && e[0] != 0x405 && e[0] != 0x408) FAIL(0x500); g->cull_face = e[0]; break;
    case GLC_deleteBuffer: case GLC_deleteFramebuffer: case GLC_deleteProgram: case GLC_deleteRenderbuffer: case GLC_deleteShader: case GLC_deleteTexture: case GLC_deleteQuery: case GLC_deleteSampler: case GLC_deleteSync: case GLC_deleteTransformFeedback: case GLC_deleteVertexArray: {
        int kind = which == GLC_deleteBuffer ? GO_BUFFER : which == GLC_deleteFramebuffer ? GO_FRAMEBUFFER : which == GLC_deleteProgram ? GO_PROGRAM : which == GLC_deleteRenderbuffer ? GO_RENDERBUFFER : which == GLC_deleteShader ? GO_SHADER : which == GLC_deleteTexture ? GO_TEXTURE : which == GLC_deleteQuery ? GO_QUERY : which == GLC_deleteSampler ? GO_SAMPLER : which == GLC_deleteVertexArray ? GO_VAO : which == GLC_deleteSync ? GO_SYNC : GO_FEEDBACK;
        if (ARG(0).t == V_OBJ && ARG(0).u.o->cls == CL_WEBGL && ARG(0).u.o->fn_kind == kind && ARG(0).u.o->target == ctx && !ARG(0).u.o->extra) break; /* (gone already) */
        TAKE(GlObj, o, 0, kind)
        if (!o || o->deleted) break;
        if (kind == GO_FEEDBACK && ((GlFeedback *)o)->active) FAIL(0x502);
        gl_delete(g, o);
        break;
    }
    case GLC_depthFunc: if (e[0] < 0x200 || e[0] > 0x207) FAIL(0x500); g->depth_func = e[0]; break;
    case GLC_depthMask: g->depth_mask = to_boolean(ARG(0)); break;
    case GLC_depthRange:
        if (d[0] > d[1]) FAIL(0x502);
        g->near_ = d[0] > 0 ? d[0] < 1 ? (float)d[0] : 1 : 0, g->far_ = d[1] > 0 ? d[1] < 1 ? (float)d[1] : 1 : 0;
        break;
    case GLC_disable: gl_enable(g, e[0], 0); break;
    case GLC_enable: gl_enable(g, e[0], 1); break;
    case GLC_finish: case GLC_flush: break;
    case GLC_framebufferRenderbuffer: {
        TAKE(GlRenderbuffer, r, 3, GO_RENDERBUFFER)
        if (e[2] != 0x8D41) FAIL(0x500);
        gl_attach(g, e[0], e[1], NULL, r, 0, 0, 0, 0);
        break;
    }
    case GLC_framebufferTexture2D: {
        TAKE(GlTextureObj, t, 3, GO_TEXTURE)
        int face = e[2] >= 0x8515 && e[2] <= 0x851A ? e[2] - 0x8515 : 0;
        if (e[2] != 0xDE1 && !(e[2] >= 0x8515 && e[2] <= 0x851A)) FAIL(0x500);
        gl_attach(g, e[0], e[1], t, NULL, e[2] == 0xDE1 ? 0xDE1 : 0x8513, face, e[4], 0);
        break;
    }
    case GLC_framebufferTextureLayer: {
        TAKE(GlTextureObj, t, 2, GO_TEXTURE)
        if (t && t->target != 0x806F && t->target != 0x8C1A) FAIL(0x502);
        gl_attach(g, e[0], e[1], t, NULL, 0, 0, e[3], e[4]);
        break;
    }
    case GLC_frontFace: if (e[0] != 0x900 && e[0] != 0x901) FAIL(0x500); g->front_face = e[0]; break;
    case GLC_generateMipmap: gl_mipmaps(g, e[0]); break;
    case GLC_getActiveAttrib: case GLC_getActiveUniform: case GLC_getTransformFeedbackVarying: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        *ret = v_null();
        int most = which == GLC_getActiveAttrib ? p->attribs_n : which == GLC_getActiveUniform ? p->uniforms_n : p->caught_n;
        if (e[1] < 0 || e[1] >= most) FAIL(0x501);
        if (which == GLC_getActiveAttrib) *ret = gl_info(p->attribs[e[1]].name, p->attribs[e[1]].type, p->attribs[e[1]].size);
        else if (which == GLC_getActiveUniform) *ret = gl_info(p->uniforms[e[1]].name, p->uniforms[e[1]].type, p->uniforms[e[1]].size);
        else *ret = gl_info(p->caught[e[1]].name, p->caught[e[1]].type, p->caught[e[1]].size);
        break;
    }
    case GLC_getAttachedShaders: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        JsObj *a = new_array(0);
        for (int i = 0; i < 2; i++) if (p->shader[i]) arr_push(a, gl_js(p->shader[i]));
        *ret = v_obj(a);
        break;
    }
    case GLC_getAttribLocation: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        JsStr *name;
        NEED(p);
        TRY(to_string(ARG(1), &name));
        *ret = v_num(-1);
        if (!p->linked) FAIL(0x502);
        for (int i = 0; i < p->attribs_n; i++) if (!strcmp(p->attribs[i].name, name->s)) *ret = v_num(p->attribs[i].location);
        break;
    }
    case GLC_getBufferParameter: {
        GlBuffer **b = gl_buffer_at(g, e[0]);
        *ret = v_null();
        if (!b || (e[1] != 0x8764 && e[1] != 0x8765)) FAIL(0x500);
        if (!*b) FAIL(0x502);
        *ret = v_num(e[1] == 0x8764 ? (double)(*b)->size : (*b)->usage ? (*b)->usage : 0x88E4);
        break;
    }
    case GLC_getContextAttributes: {
        JsObj *o = new_object();
        const struct { const char *name; int v; } A[] = {{"alpha", g->alpha}, {"antialias", 0}, {"depth", g->depth}, {"desynchronized", 0}, {"failIfMajorPerformanceCaveat", 0}, {"premultipliedAlpha", g->premultiplied}, {"preserveDrawingBuffer", g->preserve}, {"stencil", g->stencil}, {"xrCompatible", 0}};
        for (int i = 0; i < 9; i++) prop_set_raw(o, intern_c(A[i].name), v_bool(A[i].v), 0);
        prop_set_raw(o, intern_c("powerPreference"), v_str(intern_c("default")), 0);
        *ret = v_obj(o);
        break;
    }
    case GLC_getError:
        if (g->lost == 1) { g->lost = 2; *ret = v_num(0x9242); break; }
        *ret = v_num(gl_error(g));
        break;
    case GLC_getExtension: {
        JsStr *name;
        TRY(to_string(ARG(0), &name));
        return gl_extension(ctx, name->s, ret);
    }
    case GLC_getSupportedExtensions: {
        JsObj *a = new_array(0);
        for (int i = 0; i < GL_EXTENSIONS_N; i++) if (GL_EXTENSIONS[i].versions & g->version) arr_push(a, v_str(intern_c(GL_EXTENSIONS[i].name)));
        *ret = v_obj(a);
        break;
    }
    case GLC_getFramebufferAttachmentParameter: *ret = gl_attachment_value(g, e[0], e[1], e[2]); break;
    case GLC_getParameter: *ret = gl_parameter(g, e[0]); break;
    case GLC_getProgramInfoLog: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); *ret = gl_text(p->log); break; }
    case GLC_getProgramParameter: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        if (g->version == 1 && e[1] < 0x8B80) e[1] = 0;
        if (g->version == 1 && e[1] > 0x8B89) e[1] = 0;
        switch (e[1]) {
        case 0x8B80: *ret = v_bool(p->o.deleted); break;
        case 0x8B82: *ret = v_bool(p->linked); break;
        case 0x8B83: *ret = v_bool(p->linked); break;
        case 0x8B85: *ret = v_num((p->shader[0] != NULL) + (p->shader[1] != NULL)); break;
        case 0x8B86: *ret = v_num(p->uniforms_n); break;
        case 0x8B89: *ret = v_num(p->attribs_n); break;
        case 0x8A36: *ret = v_num(p->blocks_n); break;
        case 0x8C83: *ret = v_num(p->caught_n); break;
        case 0x8C7F: *ret = v_num(p->feedback_mode ? p->feedback_mode : 0x8C8C); break;
        default: *ret = v_null(); FAIL(0x500);
        }
        break;
    }
    case GLC_getRenderbufferParameter: {
        GlRenderbuffer *r = g->renderbuffer;
        *ret = v_null();
        if (e[0] != 0x8D41) FAIL(0x500);
        if (!r) FAIL(0x502);
        const GlFormat *f = r->img.f;
        int v;
        switch (e[1]) {
        case 0x8D42: v = r->img.w; break;
        case 0x8D43: v = r->img.h; break;
        case 0x8D44: v = !f ? 0x8056 : g->version == 1 && f->id == 0x88F0 ? 0x84F9 : f->id; break;
        case 0x8D50: v = f ? f->r : 0; break;
        case 0x8D51: v = f ? f->g : 0; break;
        case 0x8D52: v = f ? f->b : 0; break;
        case 0x8D53: v = f ? f->a : 0; break;
        case 0x8D54: v = f ? f->d : 0; break;
        case 0x8D55: v = f ? f->s : 0; break;
        case 0x8CAB: if (g->version == 2) { v = r->samples; break; } /* fall through */
        default: FAIL(0x500);
        }
        *ret = v_num(v);
        break;
    }
    case GLC_getShaderInfoLog: { TAKE(GlShader, s, 0, GO_SHADER) NEED(s); *ret = gl_text(s->log); break; }
    case GLC_getShaderParameter: {
        TAKE(GlShader, s, 0, GO_SHADER)
        NEED(s);
        if (e[1] == 0x8B4F) *ret = v_num(s->type);
        else if (e[1] == 0x8B80) *ret = v_bool(s->o.deleted);
        else if (e[1] == 0x8B81) *ret = v_bool(s->compiled);
        else { *ret = v_null(); FAIL(0x500); }
        break;
    }
    case GLC_getShaderPrecisionFormat: {
        *ret = v_null();
        if ((e[0] != 0x8B30 && e[0] != 0x8B31) || e[1] < 0x8DF0 || e[1] > 0x8DF5) FAIL(0x500);
        JsObj *o = gl_obj(GK_PRECISION, NULL, NULL);
        int whole = e[1] >= 0x8DF3;
        prop_set_raw(o, intern_c("rangeMin"), v_num(whole ? 31 : 127), 0), prop_set_raw(o, intern_c("rangeMax"), v_num(whole ? 30 : 127), 0), prop_set_raw(o, intern_c("precision"), v_num(whole ? 0 : 23), 0);
        *ret = v_obj(o);
        break;
    }
    case GLC_getShaderSource: { TAKE(GlShader, s, 0, GO_SHADER) NEED(s); *ret = gl_text(s->source); break; }
    case GLC_getTexParameter: case GLC_getSamplerParameter: {
        GlTextureObj *t = NULL;
        GlSampler *s = NULL;
        float v = 0;
        *ret = v_null();
        if (which == GLC_getSamplerParameter) {
            TAKE(GlSampler, q, 0, GO_SAMPLER)
            NEED(q);
            s = q;
        } else if (e[0] >= 0x8515 && e[0] <= 0x851A) FAIL(0x500);
        else if (!(t = gl_texture_at(g, e[0]))) break;
        if (e[1] == 0x84FE) { *ret = v_num(1); break; }
        if (!gl_tex_parameter_get(g, t, s, e[1], &v)) FAIL(0x500);
        *ret = e[1] == 0x912F ? v_bool(v != 0) : v_num(v);
        break;
    }
    case GLC_getUniform: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        *ret = v_null();
        if (ARG(1).t != V_OBJ || ARG(1).u.o->cls != CL_WEBGL || ARG(1).u.o->fn_kind != GK_LOCATION) return throw_type("parameter 2 is not of type 'WebGLUniformLocation'.", NULL, NULL);
        int element;
        GlUniform *u = ARG(1).u.o->target == ARG(0).u.o ? gl_uniform(p, ARG(1).u.o->magic, &element) : NULL;
        if (!u) FAIL(0x502);
        *ret = gl_uniform_value(p, u, element);
        break;
    }
    case GLC_getUniformLocation: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        JsStr *name;
        NEED(p);
        TRY(to_string(ARG(1), &name));
        *ret = v_null();
        if (!p->linked) FAIL(0x502);
        int at = gl_uniform_location(p, name->s);
        if (at < 0) break;
        JsObj *o = gl_obj(GK_LOCATION, ARG(0).u.o, NULL);
        o->magic = at;
        *ret = v_obj(o);
        break;
    }
    case GLC_getVertexAttrib: {
        *ret = v_null();
        if (e[0] < 0 || e[0] >= 16) FAIL(0x501);
        const GlArray *a = &g->vao->a[e[0]];
        switch (e[1]) {
        case 0x8622: *ret = v_bool(a->on); break;
        case 0x8623: *ret = v_num(a->size); break;
        case 0x8624: *ret = v_num(a->stride); break;
        case 0x8625: *ret = v_num(a->type); break;
        case 0x886A: *ret = v_bool(a->normal); break;
        case 0x889F: *ret = gl_js(a->buffer); break;
        case 0x8626: *ret = gl_list(g->generic[e[0]].whole == 1 ? 6 : g->generic[e[0]].whole == 2 ? 7 : 8, g->generic[e[0]].f, 4); break;
        case 0x88FD: if (g->version == 1) FAIL(0x500); *ret = v_bool(a->whole); break;
        case 0x88FE: if (g->version == 1 && !(g->extensions & GX_INSTANCED)) FAIL(0x500); *ret = v_num(a->divisor); break;
        default: FAIL(0x500);
        }
        break;
    }
    case GLC_getVertexAttribOffset:
        *ret = v_num(0);
        if (e[0] < 0 || e[0] >= 16) FAIL(0x501);
        if (e[1] != 0x8645) FAIL(0x500);
        *ret = v_num((double)g->vao->a[e[0]].offset);
        break;
    case GLC_hint:
        if (e[1] < 0x1100 || e[1] > 0x1102 || (e[0] != 0x8192 && e[0] != 0x8B8B)) FAIL(0x500);
        *(e[0] == 0x8192 ? &g->mipmap_hint : &g->derivative_hint) = e[1];
        break;
    case GLC_isBuffer: case GLC_isFramebuffer: case GLC_isProgram: case GLC_isRenderbuffer: case GLC_isShader: case GLC_isTexture: case GLC_isQuery: case GLC_isSampler: case GLC_isSync: case GLC_isTransformFeedback: case GLC_isVertexArray: {
        int kind = which == GLC_isBuffer ? GO_BUFFER : which == GLC_isFramebuffer ? GO_FRAMEBUFFER : which == GLC_isProgram ? GO_PROGRAM : which == GLC_isRenderbuffer ? GO_RENDERBUFFER : which == GLC_isShader ? GO_SHADER : which == GLC_isTexture ? GO_TEXTURE : which == GLC_isQuery ? GO_QUERY : which == GLC_isSampler ? GO_SAMPLER : which == GLC_isVertexArray ? GO_VAO : which == GLC_isSync ? GO_SYNC : GO_FEEDBACK;
        const JsObj *o = ARG(0).t == V_OBJ && ARG(0).u.o->cls == CL_WEBGL && ARG(0).u.o->fn_kind == kind && ARG(0).u.o->target == ctx ? ARG(0).u.o : NULL;
        const GlObj *k = o ? o->extra : NULL;
        int yes = k != NULL && (!k->deleted || kind == GO_PROGRAM || kind == GO_SHADER);
        /* (some exist only once they were bound) */
        if (kind != GO_PROGRAM && kind != GO_SHADER && kind != GO_SYNC && kind != GO_SAMPLER) yes = yes && k->bound;
        *ret = v_bool(yes);
        break;
    }
    case GLC_isContextLost: *ret = v_bool(g->lost != 0); break;
    case GLC_isEnabled: {
        *ret = v_bool(0);
        if (e[0] == 0xBE2 || e[0] == 0xB44 || e[0] == 0xBD0 || e[0] == 0xB71 || e[0] == 0xB90 || e[0] == 0xC11 || e[0] == 0x8037 || e[0] == 0x809E || e[0] == 0x80A0 || e[0] == 0x8C89) *ret = gl_parameter(g, e[0]);
        else FAIL(0x500);
        break;
    }
    case GLC_lineWidth: if (!(d[0] > 0)) FAIL(0x501); g->line_width = (float)d[0]; break;
    case GLC_linkProgram: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); gl_link(g, p); break; }
    case GLC_pixelStorei: {
        int *at = NULL, two = g->version == 2;
        switch (e[0]) {
        case 0xCF5: case 0xD05:
            if (e[1] != 1 && e[1] != 2 && e[1] != 4 && e[1] != 8) FAIL(0x501);
            at = e[0] == 0xCF5 ? &g->unpack_align : &g->pack_align;
            break;
        case 0x9240: g->flip = to_boolean(ARG(1)); return C_NORMAL;
        case 0x9241: g->premultiply = to_boolean(ARG(1)); return C_NORMAL;
        case 0x9243: if (e[1] != 0 && e[1] != 0x9244) FAIL(0x501); g->colorspace = e[1]; return C_NORMAL;
        case 0xCF2: at = &g->unpack_row; break;
        case 0xCF3: at = &g->unpack_y; break;
        case 0xCF4: at = &g->unpack_x; break;
        case 0x806D: at = &g->unpack_z; break;
        case 0x806E: at = &g->unpack_height; break;
        case 0xD02: at = &g->pack_row; break;
        case 0xD03: at = &g->pack_y; break;
        case 0xD04: at = &g->pack_x; break;
        }
        if (!at || (!two && e[0] != 0xCF5 && e[0] != 0xD05)) FAIL(0x500);
        if (e[1] < 0) FAIL(0x501);
        *at = e[1];
        break;
    }
    case GLC_polygonOffset: g->offset_factor = (float)d[0], g->offset_units = (float)d[1]; break;
    case GLC_readPixels: {
        unsigned char *p;
        size_t len;
        int each;
        if (ARG(6).t == V_NUM) {
            if (!g->pack || d[6] < 0 || d[6] > (double)g->pack->size) FAIL(0x502);
            gl_read_pixels(g, e[0], e[1], e[2], e[3], e[4], e[5], g->pack->data + (size_t)d[6], (long long)g->pack->size - (long long)d[6]);
            break;
        }
        if (g->pack) FAIL(0x502);
        if (ARG(6).t == V_NULL || ARG(6).t == V_UNDEF) FAIL(0x501);
        if (!gl_bytes(ARG(6), &p, &len, &each)) return throw_type("parameter 7 is not of type 'ArrayBufferView'.", NULL, NULL);
        if (is_typed(ARG(6).u.o)) { /* the array has to fit the type */
            int kind = ARG(6).u.o->fn_kind;
            if (e[5] == 0x1401 ? kind != 2 && kind != 3 : e[5] == 0x1406 ? kind != 8 : e[5] == 0x1404 ? kind != 6 : e[5] == 0x1405 ? kind != 7 : e[5] == 0x140B ? kind != 5 : 0) FAIL(0x502);
        }
        size_t from = argc > 7 && d[7] > 0 ? (size_t)d[7] * (size_t)each : 0;
        if (from > len) FAIL(0x501);
        gl_read_pixels(g, e[0], e[1], e[2], e[3], e[4], e[5], p + from, (long long)(len - from));
        break;
    }
    case GLC_renderbufferStorage: if (e[0] != 0x8D41) FAIL(0x500); gl_renderbuffer_storage(g, 0, e[1], e[2], e[3]); break;
    case GLC_renderbufferStorageMultisample: if (e[0] != 0x8D41) FAIL(0x500); gl_renderbuffer_storage(g, e[1], e[2], e[3], e[4]); break;
    case GLC_sampleCoverage: g->coverage_value = d[0] > 0 ? d[0] < 1 ? (float)d[0] : 1 : 0, g->coverage_invert = to_boolean(ARG(1)); break;
    case GLC_shaderSource: {
        TAKE(GlShader, s, 0, GO_SHADER)
        JsStr *text;
        NEED(s);
        TRY(to_string(ARG(1), &text));
        free(s->source);
        if ((s->source = malloc((size_t)text->len + 1))) memcpy(s->source, text->s, (size_t)text->len), s->source[text->len] = 0;
        break;
    }
    case GLC_stencilFunc: case GLC_stencilFuncSeparate: {
        int k = which == GLC_stencilFuncSeparate, face = k ? e[0] : 0x408;
        if ((face != 0x404 && face != 0x405 && face != 0x408) || e[k] < 0x200 || e[k] > 0x207) FAIL(0x500);
        for (int i = 0; i < 2; i++) if (face != (i ? 0x404 : 0x405)) g->st.func[i] = e[k], g->st.ref[i] = e[k + 1] < 0 ? 0 : e[k + 1] > 255 ? 255 : e[k + 1], g->st.mask[i] = to_uint32(d[k + 2]);
        break;
    }
    case GLC_stencilMask: case GLC_stencilMaskSeparate: {
        int k = which == GLC_stencilMaskSeparate, face = k ? e[0] : 0x408;
        if (face != 0x404 && face != 0x405 && face != 0x408) FAIL(0x500);
        for (int i = 0; i < 2; i++) if (face != (i ? 0x404 : 0x405)) g->st.write[i] = to_uint32(d[k]);
        break;
    }
    case GLC_stencilOp: case GLC_stencilOpSeparate: {
        int k = which == GLC_stencilOpSeparate, face = k ? e[0] : 0x408;
        if ((face != 0x404 && face != 0x405 && face != 0x408) || !stencil_op_ok(e[k]) || !stencil_op_ok(e[k + 1]) || !stencil_op_ok(e[k + 2])) FAIL(0x500);
        for (int i = 0; i < 2; i++) if (face != (i ? 0x404 : 0x405)) g->st.fail[i] = e[k], g->st.zfail[i] = e[k + 1], g->st.pass[i] = e[k + 2];
        break;
    }
    case GLC_texImage3D: case GLC_texSubImage3D: if (e[0] != 0x806F && e[0] != 0x8C1A) FAIL(0x500); /* fall through */
    case GLC_texImage2D: case GLC_texSubImage2D: return gl_upload(ctx, which, args, argc, d);
    case GLC_texParameterf: case GLC_texParameteri: {
        if (e[0] >= 0x8515 && e[0] <= 0x851A) FAIL(0x500);
        GlTextureObj *t = gl_texture_at(g, e[0]);
        if (t) gl_tex_parameter(g, t, NULL, e[1], (float)d[2]);
        break;
    }
    case GLC_samplerParameterf: case GLC_samplerParameteri: { TAKE(GlSampler, s, 0, GO_SAMPLER) NEED(s); gl_tex_parameter(g, NULL, s, e[1], (float)d[2]); break; }
    case GLC_texStorage2D: if (e[0] != 0xDE1 && e[0] != 0x8513) FAIL(0x500); gl_tex_storage(g, e[0], e[1], e[2], e[3], e[4], 1); break;
    case GLC_texStorage3D: if (e[0] != 0x806F && e[0] != 0x8C1A) FAIL(0x500); gl_tex_storage(g, e[0], e[1], e[2], e[3], e[4], e[5]); break;
    case GLC_useProgram: { TAKE(GlProgram, p, 0, GO_PROGRAM) gl_use(g, p); break; }
    case GLC_validateProgram: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); break; }
    case GLC_clear: gl_clear(g, e[0]); surface_changed(g->user); break;
    case GLC_clearColor: for (int i = 0; i < 4; i++) g->clear_color[i] = d[i] == d[i] ? (float)d[i] : 0; break;
    case GLC_clearDepth: g->clear_depth = d[0] > 0 ? d[0] < 1 ? (float)d[0] : 1 : 0; break;
    case GLC_clearStencil: g->clear_stencil = e[0]; break;
    case GLC_colorMask: g->color_mask = 0; for (int i = 0; i < 4; i++) g->color_mask |= to_boolean(ARG(i)) << i; break;
    case GLC_disableVertexAttribArray: case GLC_enableVertexAttribArray:
        if (e[0] < 0 || e[0] >= 16) FAIL(0x501);
        g->vao->a[e[0]].on = which == GLC_enableVertexAttribArray;
        break;
    case GLC_vertexAttribDivisor:
        if (e[0] < 0 || e[0] >= 16 || e[1] < 0) FAIL(0x501);
        g->vao->a[e[0]].divisor = e[1];
        break;
    case GLC_vertexAttribPointer: gl_attrib_pointer(g, (unsigned)e[0], e[1], e[2], to_boolean(ARG(3)), 0, e[4], (long long)d[5]); break;
    case GLC_vertexAttribIPointer: gl_attrib_pointer(g, (unsigned)e[0], e[1], e[2], 0, 1, e[3], (long long)d[4]); break;
    case GLC_drawArrays: gl_draw(g, e[0], e[1], e[2], 0, 0, 1); break;
    case GLC_drawArraysInstanced: gl_draw(g, e[0], e[1], e[2], 0, 0, e[3]); break;
    case GLC_drawElements: case GLC_drawElementsInstanced:
        if (!e[2]) FAIL(0x500);
        gl_draw(g, e[0], 0, e[1], e[2], (long long)d[3], which == GLC_drawElements ? 1 : e[4]);
        break;
    case GLC_drawRangeElements: if (!e[4]) FAIL(0x500); if (to_uint32(d[2]) < to_uint32(d[1])) FAIL(0x501); gl_draw(g, e[0], 0, e[3], e[4], (long long)d[5], 1); break;
    case GLC_scissor: case GLC_viewport:
        if (e[2] < 0 || e[3] < 0) FAIL(0x501);
        memcpy(which == GLC_scissor ? g->scissor : g->viewport, e, 16);
        if (which == GLC_viewport) for (int i = 2; i < 4; i++) if (g->viewport[i] > 8192) g->viewport[i] = 8192;
        break;
    case GLC_vertexAttrib1f: case GLC_vertexAttrib2f: case GLC_vertexAttrib3f: case GLC_vertexAttrib4f: {
        int k = which - GLC_vertexAttrib1f + 1;
        if (e[0] < 0 || e[0] >= 16) FAIL(0x501);
        for (int i = 0; i < 4; i++) g->generic[e[0]].f[i] = i < k ? (float)d[i + 1] : i == 3;
        g->generic[e[0]].whole = 0;
        break;
    }
    case GLC_vertexAttribI4i: case GLC_vertexAttribI4ui:
        if (e[0] < 0 || e[0] >= 16) FAIL(0x501);
        memcpy(g->generic[e[0]].f, e + 1, 16), g->generic[e[0]].whole = which == GLC_vertexAttribI4i ? 1 : 2;
        break;
    case GLC_vertexAttrib1fv: case GLC_vertexAttrib2fv: case GLC_vertexAttrib3fv: case GLC_vertexAttrib4fv: case GLC_vertexAttribI4iv: case GLC_vertexAttribI4uiv: {
        int k = which >= GLC_vertexAttribI4i ? 4 : which - GLC_vertexAttrib1fv + 1, whole = which == GLC_vertexAttribI4iv ? 1 : which == GLC_vertexAttribI4uiv ? 2 : 0;
        TRY(gl_numbers(ARG(1), whole, &list, &n, &tmp));
        if (e[0] < 0 || e[0] >= 16 || n < k) { free(tmp); FAIL(0x501); }
        float f[4] = {0, 0, 0, 1};
        memcpy(f, list, (size_t)k * 4), memcpy(g->generic[e[0]].f, f, 16);
        g->generic[e[0]].whole = whole;
        free(tmp);
        break;
    }
    case GLC_transformFeedbackVaryings: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        JsObj *names;
        TRY(iterate_to_array(ARG(1), &names));
        if (e[2] != 0x8C8C && e[2] != 0x8C8D) FAIL(0x500);
        if (e[2] == 0x8C8D && names->alen > 4) FAIL(0x501);
        for (int i = 0; i < p->feedback_n; i++) free(p->feedback[i]);
        free(p->feedback);
        p->feedback_n = 0, p->feedback = calloc((size_t)names->alen + 1, sizeof(char *)), p->feedback_mode = e[2];
        for (int i = 0; p->feedback && i < names->alen; i++) {
            JsStr *s;
            TRY(to_string(names->arr[i], &s));
            if ((p->feedback[p->feedback_n] = malloc((size_t)s->len + 1))) memcpy(p->feedback[p->feedback_n++], s->s, (size_t)s->len + 1);
        }
        break;
    }
    case GLC_beginQuery: case GLC_endQuery: case GLC_getQuery: {
        int slot = e[0] == 0x8C88 ? 1 : 0;
        if (which == GLC_getQuery) *ret = v_null();
        if (e[0] != 0x8C2F && e[0] != 0x8D6A && e[0] != 0x8C88) FAIL(0x500);
        if (which == GLC_getQuery) {
            if (e[1] != 0x8865) FAIL(0x500);
            if (g->query[slot] && g->query[slot]->target == e[0]) *ret = gl_js(g->query[slot]);
        } else if (which == GLC_beginQuery) {
            TAKE(GlQuery, q, 1, GO_QUERY)
            NEED(q);
            if (g->query[slot] || q->active || (q->target && q->target != e[0])) FAIL(0x502);
            q->target = e[0], q->count = 0, q->active = 1, q->o.bound = 1, q->o.refs++, g->query[slot] = q;
        } else {
            GlQuery *q = g->query[slot];
            if (!q || q->target != e[0]) FAIL(0x502);
            q->active = 0, g->query[slot] = NULL, gl_drop(q);
        }
        break;
    }
    case GLC_getQueryParameter: {
        TAKE(GlQuery, q, 0, GO_QUERY)
        NEED(q);
        *ret = v_null();
        if (q->active || !q->target) FAIL(0x502);
        if (e[1] == 0x8867) *ret = v_bool(1);
        else if (e[1] == 0x8866) *ret = v_num(q->target == 0x8C88 ? (double)q->count : q->count != 0);
        else FAIL(0x500);
        break;
    }
    case GLC_beginTransformFeedback: gl_begin_feedback(g, e[0]); break;
    case GLC_endTransformFeedback: gl_end_feedback(g); break;
    case GLC_pauseTransformFeedback: if (!g->feedback->active || g->feedback->paused) FAIL(0x502); g->feedback->paused = 1; break;
    case GLC_resumeTransformFeedback: if (!g->feedback->active || !g->feedback->paused || g->feedback->program != g->program) FAIL(0x502); g->feedback->paused = 0; break;
    case GLC_bindTransformFeedback: { TAKE(GlFeedback, f, 1, GO_FEEDBACK) if (e[0] != 0x8E22) FAIL(0x500); gl_bind_feedback(g, f); break; }
    case GLC_bindBufferBase: { TAKE(GlBuffer, b, 2, GO_BUFFER) gl_bind_range(g, e[0], to_uint32(d[1]), b, 0, 0); break; }
    case GLC_bindBufferRange: { TAKE(GlBuffer, b, 2, GO_BUFFER) if (b && !(d[4] > 0)) FAIL(0x501); gl_bind_range(g, e[0], to_uint32(d[1]), b, (long long)d[3], b ? (long long)d[4] : 0); break; }
    case GLC_bindSampler: { TAKE(GlSampler, s, 1, GO_SAMPLER) gl_bind_sampler(g, to_uint32(d[0]), s); break; }
    case GLC_bindVertexArray: { TAKE(GlVao, v, 0, GO_VAO) gl_bind_vao(g, v); break; }
    case GLC_blitFramebuffer: gl_blit(g, e, e + 4, e[8], e[9]); surface_changed(g->user); break;
    case GLC_fenceSync: {
        *ret = v_null();
        if (e[0] != 0x9117) FAIL(0x500);
        if (e[1]) FAIL(0x501);
        GlObj *o = gl_make(g, GO_SYNC);
        if (o) o->js = gl_obj(GO_SYNC, ctx, o), *ret = v_obj(o->js);
        break;
    }
    case GLC_clientWaitSync: { TAKE(GlSync, s, 0, GO_SYNC) NEED(s); *ret = v_num(0x911A); break; } /* (all is done by then) */
    case GLC_waitSync: { TAKE(GlSync, s, 0, GO_SYNC) NEED(s); break; }
    case GLC_getSyncParameter: {
        TAKE(GlSync, s, 0, GO_SYNC)
        NEED(s);
        if (e[1] < 0x9112 || e[1] > 0x9115) { *ret = v_null(); FAIL(0x500); }
        *ret = v_num(e[1] == 0x9112 ? 0x9116 : e[1] == 0x9113 ? 0x9117 : e[1] == 0x9114 ? 0x9119 : 0);
        break;
    }
    case GLC_copyBufferSubData: gl_copy_buffer(g, e[0], e[1], (long long)d[2], (long long)d[3], (long long)d[4]); break;
    case GLC_getBufferSubData: {
        GlBuffer **b = gl_buffer_at(g, e[0]);
        unsigned char *p;
        size_t len;
        int each;
        if (!b) FAIL(0x500);
        if (!*b) FAIL(0x502);
        if (!gl_bytes(ARG(2), &p, &len, &each)) return throw_type("parameter 3 is not of type 'ArrayBufferView'.", NULL, NULL);
        size_t from = argc > 3 && d[3] > 0 ? (size_t)d[3] * (size_t)each : 0, many = argc > 4 && d[4] > 0 ? (size_t)d[4] * (size_t)each : 0;
        if (from > len || many > len - from || !(d[1] >= 0)) FAIL(0x501);
        if (!many) many = len - from;
        if (d[1] + (double)many > (double)(*b)->size) FAIL(0x501);
        if (many) memcpy(p + from, (*b)->data + (size_t)d[1], many);
        break;
    }
    case GLC_getFragDataLocation: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        JsStr *name;
        NEED(p);
        TRY(to_string(ARG(1), &name));
        *ret = v_num(-1);
        if (!p->linked) FAIL(0x502);
        const GlslShader *f = p->code[1]->s;
        for (int i = 0; i < f->out_n; i++) if (!strcmp(f->out[i].name, name->s)) *ret = v_num(f->out[i].location < 0 ? 0 : f->out[i].location);
        break;
    }
    case GLC_getIndexedParameter: {
        const GlRange *r = e[0] >= 0x8A28 && e[0] <= 0x8A2A && e[1] >= 0 && e[1] < 24 ? &g->uniforms[e[1]] : (e[0] == 0x8C8F || e[0] == 0x8C84 || e[0] == 0x8C85) && e[1] >= 0 && e[1] < 4 ? &g->feedback->to[e[1]] : NULL;
        *ret = v_null();
        if (!r) FAIL((e[0] >= 0x8A28 && e[0] <= 0x8A2A) || e[0] == 0x8C8F || e[0] == 0x8C84 || e[0] == 0x8C85 ? 0x501 : 0x500);
        *ret = e[0] == 0x8A28 || e[0] == 0x8C8F ? gl_js(r->b) : v_num((double)(e[0] == 0x8A29 || e[0] == 0x8C84 ? r->offset : r->size));
        break;
    }
    case GLC_getInternalformatParameter: {
        *ret = v_null();
        if (e[0] != 0x8D41 || e[2] != 0x80A9) FAIL(0x500);
        const GlFormat *f = gl_format_id(e[1]);
        if (!f || !f->renders || (f->renders == 2 && !(g->extensions & (GX_COLOR_FLOAT | GX_COLOR_HALF)))) FAIL(0x500);
        int whole = f->store == GS_INT || f->store == GS_UINT;
        *ret = gl_list(6, (int[]){4}, whole ? 0 : 1);
        break;
    }
    case GLC_getUniformBlockIndex: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        JsStr *name;
        NEED(p);
        TRY(to_string(ARG(1), &name));
        *ret = v_num(4294967295.0);
        for (int i = 0; i < p->blocks_n; i++) if (!strcmp(p->blocks[i].name, name->s)) *ret = v_num(i);
        break;
    }
    case GLC_getActiveUniformBlockName: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); *ret = v_null(); if (e[1] < 0 || e[1] >= p->blocks_n) FAIL(0x501); *ret = gl_text(p->blocks[e[1]].name); break; }
    case GLC_getActiveUniformBlockParameter: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); *ret = gl_block_value(p, (unsigned)e[1], e[2], g); break; }
    case GLC_uniformBlockBinding: { TAKE(GlProgram, p, 0, GO_PROGRAM) NEED(p); if (e[1] < 0 || e[1] >= p->blocks_n || e[2] < 0 || e[2] >= 24) FAIL(0x501); p->blocks[e[1]].binding = e[2]; break; }
    case GLC_getUniformIndices: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        JsObj *names, *a = new_array(0);
        *ret = v_obj(a);
        TRY(iterate_to_array(ARG(1), &names));
        for (int i = 0; i < names->alen; i++) {
            JsStr *s;
            double at = 4294967295.0;
            TRY(to_string(names->arr[i], &s));
            for (int k = 0; k < p->uniforms_n; k++) {
                size_t have = strlen(p->uniforms[k].name);
                if (!strcmp(p->uniforms[k].name, s->s) || (have == (size_t)s->len + 3 && p->uniforms[k].t.array && !memcmp(p->uniforms[k].name, s->s, (size_t)s->len))) at = k;
            }
            arr_push(a, v_num(at));
        }
        break;
    }
    case GLC_getActiveUniforms: {
        TAKE(GlProgram, p, 0, GO_PROGRAM)
        NEED(p);
        JsObj *a = new_array(0);
        *ret = v_null();
        TRY(gl_numbers(ARG(1), 1, &list, &n, &tmp));
        for (int i = 0; i < n; i++) if (list[i] >= (unsigned)p->uniforms_n) { free(tmp); FAIL(0x501); }
        if (e[2] < 0x8A37 || e[2] > 0x8A3E || e[2] == 0x8A39) { free(tmp); FAIL(0x500); }
        for (int i = 0; i < n; i++) {
            const GlUniform *u = &p->uniforms[list[i]];
            arr_push(a, e[2] == 0x8A3E ? v_bool(u->row_major) : v_num(e[2] == 0x8A37 ? u->type : e[2] == 0x8A38 ? u->size : e[2] == 0x8A3A ? u->block : e[2] == 0x8A3B ? u->offset : e[2] == 0x8A3C ? u->stride : u->matrix_stride));
        }
        free(tmp);
        *ret = v_obj(a);
        break;
    }
    case GLC_invalidateFramebuffer: case GLC_invalidateSubFramebuffer: break;
    case GLC_readBuffer:
        if (e[0] != 0 && (g->read == &g->screen ? e[0] != 0x405 : e[0] < 0x8CE0 || e[0] >= 0x8CE8)) FAIL(0x502);
        g->read->read = e[0];
        break;
    case GLC_drawBuffers: {
        TRY(gl_numbers(ARG(0), 1, &list, &n, &tmp));
        GlFramebuffer *f = g->draw;
        int bad = n > 8 ? 0x501 : 0;
        if (f == &g->screen) bad = n != 1 || (list[0] != 0 && list[0] != 0x405) ? 0x502 : 0;
        else for (int i = 0; i < n && !bad; i++) if (list[i] != 0 && list[i] != 0x8CE0u + (unsigned)i) bad = 0x502;
        if (!bad) {
            for (int i = 0; i < 8; i++) f->draw[i] = i < n ? (int)list[i] : 0;
            f->draws = n;
        }
        free(tmp);
        if (bad) FAIL(bad);
        break;
    }
    case GLC_clearBufferfi: if (e[0] != 0x84F9) FAIL(0x500); { float z = (float)d[2]; int s = e[3]; gl_clear_buffer(g, 0x84F9, e[1], &z, &s, 0); } surface_changed(g->user); break;
    case GLC_clearBufferfv: case GLC_clearBufferiv: case GLC_clearBufferuiv: {
        int whole = which == GLC_clearBufferfv ? 0 : which == GLC_clearBufferiv ? 1 : 2;
        if (e[0] != 0x1800 && !(e[0] == 0x1801 && !whole) && !(e[0] == 0x1802 && whole == 1)) FAIL(0x500);
        TRY(gl_numbers(ARG(2), whole, &list, &n, &tmp));
        int from = argc > 3 && e[3] > 0 ? e[3] : 0;
        if (n - from < (e[0] == 0x1800 ? 4 : 1)) { free(tmp); FAIL(0x501); }
        gl_clear_buffer(g, e[0], e[1], whole ? NULL : (float *)list + from, whole ? (int *)list + from : NULL, whole);
        free(tmp);
        surface_changed(g->user);
        break;
    }
    case GLC_loseContext: if (g->lost) FAIL(0x502); g->lost = 1; break;
    case GLC_restoreContext: if (!g->lost) FAIL(0x502); g->lost = 0; break;
    default: {
        /* uniforms */
        int loc = -1;
        Value l = ARG(0);
        int none = l.t == V_NULL || l.t == V_UNDEF; /* nothing happens, but the numbers have to be right */
        if (none && which <= GLC_uniform4ui) break;
        if (!none && (l.t != V_OBJ || l.u.o->cls != CL_WEBGL || l.u.o->fn_kind != GK_LOCATION)) return throw_type("parameter 1 is not of type 'WebGLUniformLocation'.", NULL, NULL);
        if (!none && (!g->program || l.u.o->target->extra != g->program)) FAIL(0x502);
        if (!none) loc = l.u.o->magic;
        if (which <= GLC_uniform4ui) {
            int k = which - GLC_uniform1f, kind = k / 4, comps = k % 4 + 1;
            unsigned v[4];
            for (int i = 0; i < comps; i++) {
                float f = (float)d[i + 1];
                if (kind) v[i] = (unsigned)e[i + 1];
                else memcpy(&v[i], &f, 4);
            }
            gl_set_uniform(g, loc, comps, kind, v, 1);
            break;
        }
        int matrix = which >= GLC_uniformMatrix2fv, k = which - (matrix ? GLC_uniformMatrix2fv : GLC_uniform1fv), kind = matrix ? 0 : k / 4;
        static const unsigned char COLS[] = {2, 3, 4, 2, 2, 3, 3, 4, 4}, ROWS[] = {2, 3, 4, 3, 4, 2, 4, 2, 3};
        int comps = matrix ? COLS[k] * ROWS[k] : k % 4 + 1, more = matrix ? 3 : 2;
        TRY(gl_numbers(ARG(matrix ? 2 : 1), kind, &list, &n, &tmp));
        int from = argc > more && e[more] > 0 ? e[more] : 0, many = argc > more + 1 && e[more + 1] > 0 ? e[more + 1] : n - from;
        if (none ? matrix && many <= 0 : from > n || many > n - from || many < comps || many % comps) { free(tmp); FAIL(0x501); }
        if (none) { free(tmp); break; }
        if (matrix) gl_set_matrix(g, loc, COLS[k], ROWS[k], to_boolean(ARG(1)), (float *)list + from, many / comps);
        else gl_set_uniform(g, loc, comps, kind, list + from, many / comps);
        free(tmp);
    }
    }
    if (g->drawn) surface_changed(g->user);
    if (g->lost == 1 && js_abort) return C_THROW;
    return C_NORMAL;
#undef TAKE
#undef NEED
#undef FAIL
}

NATIVE(webgl_field) { /* drawingBufferWidth, drawingBufferHeight, drawingBufferColorSpace */
    UNUSED;
    JsObj *ctx = gl_context_of(self, this_v);
    int k = self->magic & 0xFFFF;
    *ret = v_undef();
    if (!ctx) return throw_type("Illegal invocation", NULL, NULL);
    *ret = k == 2 ? v_str(intern_c("srgb")) : v_num(k ? ((Gl *)ctx->extra)->h : ((Gl *)ctx->extra)->w);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- contexts */

static int webgl_must_stop(void) {
    js_steps += 20000;
    return check_limits_now() != C_NORMAL;
}

static JsObj *webgl_new(Surface *s, int version, Value opts) {
    webgl_make();
    Gl *g = gl_new(version, s->w, s->h, option(opts, "alpha", 1), option(opts, "depth", 1), option(opts, "stencil", 0), option(opts, "premultipliedAlpha", 1), option(opts, "preserveDrawingBuffer", 0));
    if (!g) return NULL;
    JsObj *o = gl_obj(GK_CONTEXT, NULL, g);
    o->proto = version == 2 ? GlProto2 : GlProto1;
    g->user = s;
    s->refs++, s->gl = g;
    gl_stop = webgl_must_stop;
    gl_gone = webgl_gone;
    heap_since_gc += (size_t)s->w * (size_t)s->h * 8;
    return o;
}

/* The newest picture of a surface that WebGL draws on. shown: it is put on
   the page now (the next drawing begins anew). */
static void surface_fresh(Surface *s, int shown) {
    if (s && s->gl && s->px && s->gl->w == s->w && s->gl->h == s->h && (s->gl->drawn || !shown)) {
        if (shown || s->gl->drawn) gl_present(s->gl, s->px, shown);
    }
}

static const char *const GL_CLASSES[24] = {[GO_BUFFER] = "WebGLBuffer", [GO_TEXTURE] = "WebGLTexture", [GO_RENDERBUFFER] = "WebGLRenderbuffer", [GO_FRAMEBUFFER] = "WebGLFramebuffer", [GO_SHADER] = "WebGLShader", [GO_PROGRAM] = "WebGLProgram", [GO_VAO] = "WebGLVertexArrayObject",
    [GO_SAMPLER] = "WebGLSampler", [GO_QUERY] = "WebGLQuery", [GO_SYNC] = "WebGLSync", [GO_FEEDBACK] = "WebGLTransformFeedback", [GK_LOCATION] = "WebGLUniformLocation", [GK_INFO] = "WebGLActiveInfo", [GK_PRECISION] = "WebGLShaderPrecisionFormat"};

static JsObj *GlMade; /* the classes are there */
/* All classes; they are made when a page first asks for one. */
static void webgl_make(void) {
    if (GlMade) return;
    GlMade = global_obj;
    for (int i = 0; i < 24; i++) {
        GlProtos[i] = NULL;
        if (!GL_CLASSES[i]) continue;
        GlProtos[i] = obj_new_raw(CL_OBJECT, ObjectProto);
        prop_delete(global_obj, intern_c(GL_CLASSES[i]));
        make_ctor(GL_CLASSES[i], illegal_ctor, 0, 0, GlProtos[i]);
        define_tag(GlProtos[i], GL_CLASSES[i]);
    }
    static const struct { const char *name; int args, versions; } CALLS[] = {
#define X(n, a, v) {#n, a, v},
        GL_CALLS(X)
#undef X
    };
    for (int v = 1; v < 3; v++) {
        prop_delete(global_obj, intern_c(v == 1 ? "WebGLRenderingContext" : "WebGL2RenderingContext"));
        JsObj *p = obj_new_raw(CL_OBJECT, ObjectProto), *c = make_ctor(v == 1 ? "WebGLRenderingContext" : "WebGL2RenderingContext", illegal_ctor, 0, 0, p);
        *(v == 1 ? &GlProto1 : &GlProto2) = p;
        define_tag(p, v == 1 ? "WebGLRenderingContext" : "WebGL2RenderingContext");
        for (int i = 0; i < GLC_COUNT; i++) if (CALLS[i].versions <= v) define_method(p, CALLS[i].name, webgl_call, CALLS[i].args, i);
        define_getter(p, "drawingBufferWidth", webgl_field, NULL, 0), define_getter(p, "drawingBufferHeight", webgl_field, NULL, 1), define_getter(p, "drawingBufferColorSpace", webgl_field, NULL, 2);
        for (int k = 0; k < v; k++) {
            int n = k ? (int)(sizeof(GL_NAMES2) / sizeof(GL_NAMES2[0])) : (int)(sizeof(GL_NAMES1) / sizeof(GL_NAMES1[0]));
            for (int i = 0; i < n; i++) {
                Value x = v_num((double)(k ? GL_NAMES2[i].v : GL_NAMES1[i].v));
                JsStr *name = intern_c(k ? GL_NAMES2[i].name : GL_NAMES1[i].name);
                prop_set_raw(p, name, x, P_READONLY | P_LOCKED), prop_set_raw(c, name, x, P_READONLY | P_LOCKED);
            }
        }
    }
}

NATIVE(webgl_class) { /* window.WebGLRenderingContext and the others, the first time */
    UNUSED;
    int k = self->magic & 0xFFFF;
    const char *name = k == 24 ? "WebGLRenderingContext" : k == 25 ? "WebGL2RenderingContext" : GL_CLASSES[k];
    webgl_make();
    Prop *p = own_prop(global_obj, intern_c(name));
    *ret = p && p->v.t == V_OBJ && p->v.u.o != self ? p->v : v_undef();
    return C_NORMAL;
}
NATIVE(webgl_class_set) { /* a page puts something else there */
    UNUSED;
    int k = self->magic & 0xFFFF;
    webgl_make();
    define_hidden(global_obj, k == 24 ? "WebGLRenderingContext" : k == 25 ? "WebGL2RenderingContext" : GL_CLASSES[k], ARG(0));
    *ret = v_undef();
    return C_NORMAL;
}
static void webgl_page_start(void) {
    GlMade = NULL;
    for (int i = 0; i < 26; i++) {
        const char *name = i == 24 ? "WebGLRenderingContext" : i == 25 ? "WebGL2RenderingContext" : GL_CLASSES[i];
        if (name) define_getter(global_obj, name, webgl_class, webgl_class_set, i);
    }
}
