#pragma once
#include "../jump.h"
typedef jump_place jmp_buf;
#define setjmp(place) jump_set(place)
#define longjmp(place, value) jump_back(place, value)
