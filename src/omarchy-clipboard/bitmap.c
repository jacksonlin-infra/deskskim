// SPDX-License-Identifier: MIT
// Deskflow transmits packed little-endian DIBs without a BMP file header.
#include "bitmap.h"
#include <png.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *s)
{
    return (uint32_t)s[0] | ((uint32_t)s[1] << 8) |
           ((uint32_t)s[2] << 16) | ((uint32_t)s[3] << 24);
}

static void put32(uint8_t *s, uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        *s++ = (uint8_t)(value >> shift);
}

#define DIB_RED_MASK   UINT32_C(0x00ff0000)
#define DIB_GREEN_MASK UINT32_C(0x0000ff00)
#define DIB_BLUE_MASK  UINT32_C(0x000000ff)
#define DIB_ALPHA_MASK UINT32_C(0xff000000)
#define DIB_SRGB       UINT32_C(0x73524742)

static bool standard_rgb_masks(const uint8_t *dib)
{
    return le32(dib + 40) == DIB_RED_MASK && le32(dib + 44) == DIB_GREEN_MASK &&
           le32(dib + 48) == DIB_BLUE_MASK;
}

static bool dimensions_ok(uint32_t w, uint32_t h)
{
    return w && h && w <= 16384 && h <= 16384 &&
           (uint64_t)w * h * 4 <= DESKSKIM_CLIP_LIMIT;
}

bool bitmap_is_png(const uint8_t *data, size_t size)
{
    return size >= 8 && png_sig_cmp(data, 0, 8) == 0;
}

bool bitmap_from_png(const uint8_t *png, size_t size, uint8_t **out, size_t *length)
{
    png_image image = {.version = PNG_IMAGE_VERSION};
    if (size > DESKSKIM_CLIP_LIMIT || !png_image_begin_read_from_memory(&image, png, size))
        return false;
    bool ok = false;
    uint8_t *pixels = NULL;
    if (!dimensions_ok(image.width, image.height))
        goto done;
    image.format = PNG_FORMAT_BGRA;
    size_t count = (size_t)image.width * image.height;
    pixels = malloc(count * 4);
    if (!pixels || !png_image_finish_read(&image, NULL, pixels, 0, NULL))
        goto done;
    bool all_transparent = true;
    size_t channels = 3;
    for (size_t i = 0; i < count; ++i) {
        uint8_t alpha = pixels[4 * i + 3];
        if (alpha != 255)
            channels = 4;
        if (alpha != 0)
            all_transparent = false;
        if (channels == 4 && !all_transparent)
            break;
    }
    size_t stride = (image.width * channels + 3) & ~(size_t)3;
    // Preserve the established opaque/mixed transport. Only the all-zero alpha
    // case requires a mask to distinguish transparent pixels from BI_RGB padding.
    size_t header = all_transparent ? 124 : 40;
    size_t total = header + stride * image.height;
    if (total > DESKSKIM_CLIP_LIMIT - 12)
        goto done;
    uint8_t *dib = calloc(1, total);
    if (!dib)
        goto done;
    put32(dib, (uint32_t)header);
    put32(dib + 4, image.width);
    put32(dib + 8, image.height);
    dib[12] = 1;
    dib[14] = (uint8_t)(channels * 8);
    put32(dib + 20, (uint32_t)(total - header));
    if (all_transparent) {
        put32(dib + 16, 3); // BI_BITFIELDS
        put32(dib + 40, DIB_RED_MASK);
        put32(dib + 44, DIB_GREEN_MASK);
        put32(dib + 48, DIB_BLUE_MASK);
        put32(dib + 52, DIB_ALPHA_MASK);
        put32(dib + 56, DIB_SRGB);
        put32(dib + 108, 4); // LCS_GM_IMAGES
    }
    for (uint32_t y = 0; y < image.height; ++y) {
        uint8_t *row = dib + header + stride * (image.height - 1 - y);
        const uint8_t *source = pixels + (size_t)y * image.width * 4;
        for (uint32_t x = 0; x < image.width; ++x)
            memcpy(row + x * channels, source + x * 4, channels);
    }
    *out = dib;
    *length = total;
    ok = true;
done:
    free(pixels);
    png_image_free(&image);
    return ok;
}

bool bitmap_to_png(const uint8_t *dib, size_t size, uint8_t **out, size_t *length)
{
    if (size < 40 || size > DESKSKIM_CLIP_LIMIT ||
        dib[12] != 1 || dib[13] || dib[15] || le32(dib + 32))
        return false;
    size_t header = le32(dib);
    if ((header != 40 && header != 108 && header != 124) || size < header)
        return false;
    uint32_t w = le32(dib + 4);
    int32_t signed_h = (int32_t)le32(dib + 8);
    uint32_t h = signed_h < 0 ? (uint32_t)(-(int64_t)signed_h) : (uint32_t)signed_h;
    if (!dimensions_ok(w, h) || (dib[14] != 24 && dib[14] != 32))
        return false;
    size_t channels = dib[14] / 8;
    size_t stride = (w * channels + 3) & ~(size_t)3;
    size_t offset = header;
    uint32_t compression = le32(dib + 16);
    bool explicit_alpha = false;
    if (header != 40) {
        if (compression != 3 || channels != 4 || !standard_rgb_masks(dib) ||
            le32(dib + 52) != DIB_ALPHA_MASK || le32(dib + 56) != DIB_SRGB ||
            (le32(dib + 20) != 0 && le32(dib + 20) != stride * h))
            return false;
        // Profiles may appear between the header and pixels, or after the array.
        // Only accept the inline sRGB layout with no profile or reserved metadata.
        if (header == 124 && (le32(dib + 112) || le32(dib + 116) || le32(dib + 120)))
            return false;
        explicit_alpha = true;
    } else if (compression == 3 && channels == 4) {
        if (size < 52 || !standard_rgb_masks(dib))
            return false;
        offset = 52;
        if (size - offset == stride * h + 4 && le32(dib + 52) == DIB_ALPHA_MASK) {
            offset += 4;
            explicit_alpha = true;
        }
    } else if (compression != 0) {
        return false;
    }
    if (size - offset != stride * h)
        return false;
    // BI_RGB 32 has an ambiguous reserved byte. Treat all-zero alpha as opaque,
    // like historical opaque Windows DIBs; preserve mixed/nonzero alpha.
    bool has_alpha = explicit_alpha;
    if (channels == 4 && compression == 0) {
        for (size_t i = offset + 3; i < size && !has_alpha; i += 4)
            has_alpha = dib[i] != 0;
    }
    uint8_t *pixels = malloc((size_t)w * h * 4);
    if (!pixels)
        return false;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *row = dib + offset + stride * (signed_h < 0 ? y : h - 1 - y);
        uint8_t *dest = pixels + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; ++x) {
            memcpy(dest + x * 4, row + x * channels, 3);
            dest[x * 4 + 3] = has_alpha ? row[x * channels + 3] : 255;
        }
    }
    png_image image = {.version = PNG_IMAGE_VERSION, .width = w, .height = h, .format = PNG_FORMAT_BGRA};
    // The Wayland input loop shares this thread. Avoid compressing twice when
    // even the largest possible encoded PNG fits the clipboard budget.
    size_t n = PNG_IMAGE_PNG_SIZE_MAX(image);
    bool ok = true;
    if (n <= DESKSKIM_CLIP_LIMIT)
        image.flags |= PNG_IMAGE_FLAG_FAST;
    else
        ok = png_image_write_to_memory(&image, NULL, &n, 0, pixels, 0, NULL) && n <= DESKSKIM_CLIP_LIMIT;
    uint8_t *encoded = ok ? malloc(n) : NULL;
    ok = encoded && png_image_write_to_memory(&image, encoded, &n, 0, pixels, 0, NULL);
    free(pixels);
    png_image_free(&image);
    if (!ok) {
        free(encoded);
        return false;
    }
    *out = encoded;
    *length = n;
    return true;
}
