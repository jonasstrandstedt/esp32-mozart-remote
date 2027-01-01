// Fetches album covers from the internet, one at a time.
#pragma once
#include <stdint.h>

// pixels is NULL if there is no usable picture at that address. They stay valid until the next cover_want.
typedef void (*cover_ready_t)(const char *url, const uint16_t *pixels, int w, int h);

void cover_start(cover_ready_t ready); // called from a task of its own
void cover_want(const char *url);      // replaces the previous wish
