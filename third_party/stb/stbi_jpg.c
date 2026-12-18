/*
 * VeebhaOS - Progressive & Extended JPEG Decoder Wrapper (stb_image v2.34)
 * Compiled with STBI_ONLY_JPEG + STBI_NO_HDR + STBI_NO_LINEAR + STBI_NO_SIMD
 * for zero runtime floating point instructions.
 *
 * SPDX-License-Identifier: MIT
 */

#include "stbi_jpg.h"
#include <stdlib.h>

#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 1600
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

bool stbi_jpg_info_cb(const stbi_jpg_io_t *io, void *ud, int *w, int *h)
{
    if (!io || !io->read || !io->skip || !io->eof) return false;
    stbi_io_callbacks cb = { io->read, io->skip, io->eof };
    int comp = 0;
    return stbi_info_from_callbacks(&cb, ud, w, h, &comp) != 0;
}

uint8_t *stbi_jpg_load_cb(const stbi_jpg_io_t *io, void *ud, int *w, int *h, const char **err)
{
    if (!io || !io->read || !io->skip || !io->eof) return NULL;
    stbi_io_callbacks cb = { io->read, io->skip, io->eof };
    int comp = 0;
    uint8_t *px = stbi_load_from_callbacks(&cb, ud, w, h, &comp, 3);
    if (!px && err) *err = stbi_failure_reason();
    return px;
}

void stbi_jpg_free(void *p)
{
    stbi_image_free(p);
}
