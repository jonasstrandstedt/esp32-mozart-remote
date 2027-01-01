// Reads a JPEG and scales it down. No hardware or ESP-IDF code here, so it also builds on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Gives up to len bytes more of the file, and returns how many; buf can be NULL to skip them.
typedef size_t (*picture_read_t)(void *from, uint8_t *buf, size_t len);

// Fills out with RGB565 pixels, at most max * max. The picture keeps its shape and is never enlarged.
// Progressive JPEGs can't be read.
bool picture_decode(picture_read_t read, void *from, uint16_t *out, int max, int *w, int *h);
