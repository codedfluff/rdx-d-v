/* RDX: see stdio.h */
#pragma once
#ifdef __cplusplus
extern "C"
#endif
int mkdir(const char *path, ...); /* (rights are not looked at: RDX has none) */
