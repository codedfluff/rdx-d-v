/* media/aac.h - an AAC audio decoder: the Low Complexity profile. (Of
   HE-AAC it plays the lower half of the spectrum, which is plain AAC.) */
#pragma once

typedef struct Aac Aac;

/* From an AudioSpecificConfig (in an MP4 file's esds box). NULL: not
   something this can decode (why, if not NULL, says what it is). */
Aac *aac_new(const unsigned char *config, size_t len, const char **why);
void aac_free(Aac *a);
int aac_rate(const Aac *a);     /* samples per second */
/* One frame: 1024 samples for left and right, interleaved. -1: damaged
   (silence instead). */
int aac_decode(Aac *a, const unsigned char *data, size_t len, short out[2048]);
void aac_reset(Aac *a);         /* before going on somewhere else */
