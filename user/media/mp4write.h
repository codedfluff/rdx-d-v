/* media/mp4write.h - writing an MP4 file with one track of H.264 pictures. */
#pragma once

typedef struct Mp4Writer Mp4Writer;

/* config: the decoder configuration (h264enc_config). NULL: last_error says why. */
Mp4Writer *mp4_write(const char *path, int width, int height, const unsigned char *config, int config_len);
/* One picture, shown from `when` on (thousandths of a second from the start). 0, or -1. */
int mp4_write_picture(Mp4Writer *w, const void *data, size_t len, int key, long long when);
/* The end, with the time the last picture is shown until. Without it there
   is no file. 0, or -1. */
int mp4_write_end(Mp4Writer *w, long long until);
