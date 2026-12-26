/* jump.h - back to a place in a function that called this one, over
   everything between: jump_set() remembers the place and gives 0;
   jump_back(place, 5) goes there, where jump_set() now gives 5. The
   function that called jump_set() must not have ended. */
#pragma once
typedef unsigned long long jump_place[30];
__attribute__((returns_twice)) int jump_set(jump_place place);
__attribute__((noreturn)) void jump_back(jump_place place, int value);
