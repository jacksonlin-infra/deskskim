// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DESKSKIM_CLIP_LIMIT (16u * 1024u * 1024u)
bool bitmap_is_png(const uint8_t *bytes, size_t size);
bool bitmap_from_png(const uint8_t *png, size_t size, uint8_t **dib, size_t *length);
bool bitmap_to_png(const uint8_t *dib, size_t size, uint8_t **png, size_t *length);
