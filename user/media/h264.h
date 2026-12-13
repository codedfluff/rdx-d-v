/* media/h264.h - an H.264 (AVC) video decoder: Baseline, Main and High
   profile, 8 bits, 4:2:0, progressive pictures. */
#pragma once

typedef struct H264 H264;

typedef struct {
    int width, height;
    const unsigned char *y, *u, *v; /* (valid until the next h264_picture or h264_free) */
    int y_stride, uv_stride;
    long long time;                 /* what h264_decode was given with it */
} VideoPicture;

H264 *h264_new(void);
void h264_free(H264 *d);
/* The decoder configuration from an MP4 file (the body of its avcC box).
   After it, h264_decode takes NAL units with their length in front; without
   it, with start codes (00 00 01). 0, or -1. */
int h264_config(H264 *d, const unsigned char *avcc, size_t len);
/* One access unit (the data of one picture). 0, or -1: see h264_error. */
int h264_decode(H264 *d, const unsigned char *data, size_t len, long long time);
/* The next picture in the order they are shown, if one is ready. flush: no
   more data is coming, give the last ones too. 1, or 0: none. */
int h264_picture(H264 *d, VideoPicture *out, int flush);
/* Forget everything but the configuration (to go on somewhere else). */
void h264_reset(H264 *d);
const char *h264_error(const H264 *d);
