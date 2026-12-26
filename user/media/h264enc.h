/* media/h264enc.h - an H.264 (AVC) video encoder for pictures of a screen:
   Constrained Baseline profile, 4:2:0. What stays as it was costs next to
   nothing; what changes is written anew. */
#pragma once

typedef struct H264Enc H264Enc;

/* quality: the quantizer, 12 (large and near perfect) to 45 (small and
   blurred); 22 is good. Width and height must be even, up to 8192. */
H264Enc *h264enc_new(int width, int height, int quality);
void h264enc_free(H264Enc *e);
/* The decoder configuration (the body of an MP4 file's avcC box): its length. */
int h264enc_config(const H264Enc *e, unsigned char out[64]);
/* Where the next picture is to be written: 3 planes, whole blocks of 16. The
   last one is still there; same[] (one for each block of 16x16, by rows) is
   to be 1 where nothing was changed, or 0. */
typedef struct {
    unsigned char *y, *u, *v, *same;
    int y_stride, uv_stride, blocks_w, blocks_h;
} H264Input;
H264Input *h264enc_input(H264Enc *e);
/* One picture (key: that can be decoded without the ones before). Its data,
   as in an MP4 file, stays until the next; NULL: no memory. */
const unsigned char *h264enc_picture(H264Enc *e, int key, size_t *len);
/* What a decoder will show for the last one (for tests). */
const H264Input *h264enc_seen(H264Enc *e);
