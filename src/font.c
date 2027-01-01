/* SPDX-License-Identifier: GPL-3.0-only */
#include "font.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "../third_party/stb_truetype.h"
#pragma clang diagnostic pop

extern const unsigned char font_regular[], font_bold[];

enum { FIRST = 32, LAST = 126, SIZE_LIMIT = 160 };
typedef struct {
    float scale;
    int ascent;
    int advance[LAST - FIRST + 1];
    FontGlyph glyphs[LAST - FIRST + 1];
} Face;

static stbtt_fontinfo fonts[2];
static Face *faces[2][SIZE_LIMIT + 1];

static Face *face_at(bool bold, int pixels)
{
    if (pixels < 1 || pixels > SIZE_LIMIT) return NULL;
    Face *face = faces[bold][pixels];
    if (face) return face;
    stbtt_fontinfo *font = &fonts[bold];
    if (!font->data) {
        const unsigned char *bytes = bold ? font_bold : font_regular;
        if (!stbtt_InitFont(font, bytes, 0)) {
            font->data = NULL;
            return NULL;
        }
    }
    face = calloc(1, sizeof(*face));
    if (!face) return NULL;
    face->scale = stbtt_ScaleForMappingEmToPixels(font, (float)pixels);
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(font, &ascent, &descent, &gap);
    face->ascent = (int)(ascent * face->scale + 0.5f);
    for (int ch = FIRST; ch <= LAST; ++ch) {
        int advance, bearing;
        stbtt_GetCodepointHMetrics(font, ch, &advance, &bearing);
        face->advance[ch - FIRST] = (int)(advance * face->scale * 64.0f + 0.5f);
    }
    return faces[bold][pixels] = face;
}

static unsigned printable(unsigned character)
{
    return (character >= FIRST && character <= LAST ? character : '?') - FIRST;
}

const FontGlyph *font_glyph(bool bold, int pixels, unsigned character)
{
    Face *face = face_at(bold, pixels);
    if (!face) return NULL;
    const unsigned index = printable(character);
    FontGlyph *glyph = &face->glyphs[index];
    if (glyph->ready) return glyph;
    int width = 0, height = 0, left = 0, top = 0;
    unsigned char *coverage = stbtt_GetCodepointBitmap(&fonts[bold], face->scale, face->scale,
                                                       (int)index + FIRST, &width, &height, &left, &top);
    *glyph = (FontGlyph){.ready = coverage || index == 0, .width = (int16_t)width, .height = (int16_t)height,
                         .left = (int16_t)left, .top = (int16_t)(face->ascent + top), .coverage = coverage};
    return glyph->ready ? glyph : NULL;
}

int font_advance(bool bold, int pixels, unsigned character)
{
    const Face *face = face_at(bold, pixels);
    return face ? face->advance[printable(character)] : 0;
}
