/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Antialiased glyph rendered at its exact output size. */
typedef struct {
    bool ready;
    int16_t width, height, left, top; /* top is measured from the line's top edge */
    uint8_t *coverage;
} FontGlyph;

/* Pixel sizes up to 160 are supported. Use from the presentation thread only.
 * Returns NULL only if the font cannot be read or memory runs out. */
const FontGlyph *font_glyph(bool bold, int pixels, unsigned character);
/* Advance in 1/64 pixel, so spacing stays even at small sizes. */
int font_advance(bool bold, int pixels, unsigned character);
