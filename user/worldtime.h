/* worldtime.h - what time it is in other cities, with their summer time. */
#pragma once
#include "rdx.h"

int city_count(void);
const char *city_name(int i);
/* How far a city is from UTC at a moment, in minutes. */
int city_minutes(int i, u64 utc);
/* The first city whose name starts with the text (any case), or -1. */
int city_find(const char *text);

int days_in_month(int year, int month);
/* 0 Monday to 6 Sunday. */
int day_of_week(int year, int month, int day);
/* Days since 1970-01-01. */
i64 day_number(int year, int month, int day);
