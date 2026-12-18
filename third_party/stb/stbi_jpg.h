/*
 * VeebhaOS - Slim Progressive/Extended JPEG Fallback Wrapper (stb_image)
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef STBI_JPG_WRAPPER_H
#define STBI_JPG_WRAPPER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int  (*read)(void *user, char *data, int size);
    void (*skip)(void *user, int n);
    int  (*eof)(void *user);
} stbi_jpg_io_t;

bool     stbi_jpg_info_cb(const stbi_jpg_io_t *io, void *ud, int *w, int *h);
uint8_t *stbi_jpg_load_cb(const stbi_jpg_io_t *io, void *ud, int *w, int *h, const char **err);
void     stbi_jpg_free(void *p);

#ifdef __cplusplus
}
#endif

#endif /* STBI_JPG_WRAPPER_H */
