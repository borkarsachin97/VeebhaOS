/*
 * VeebhaOS - Minimal J2ME Stubs for Excluded Optional Modules (NJ_VEEBHA_LITE)
 * Provides clean link-time stubs when BT/HTTP/Sockets/Sensors/M3G are trimmed.
 * SPDX-License-Identifier: MIT
 */

#if defined(NJ_VEEBHA_LITE) && NJ_VEEBHA_LITE

#include "nj_midp.h"

void nj_m3g_flush_why(nj_vm *vm, int why)
{
    (void)vm;
    (void)why;
}

int nj_m3g_pending(nj_vm *vm)
{
    (void)vm;
    return 0;
}

void nj_sensor_frame(nj_vm *vm)
{
    (void)vm;
}

void nj_sensor_shutdown(nj_vm *vm)
{
    (void)vm;
}

void nj_bt_frame(nj_vm *vm)
{
    (void)vm;
}

void nj_bt_shutdown(nj_vm *vm)
{
    (void)vm;
}

static nj_ref stub_conn_not_found(nj_vm *vm, const char *url)
{
    if (vm && !nj_has_exception(vm)) {
        (void)nj_throw(vm, "javax/microedition/io/ConnectionNotFoundException",
                       url ? url : "network/bt disabled");
    }
    return NULL;
}

nj_ref nj_http_new(nj_vm *vm, const char *url)
{
    return stub_conn_not_found(vm, url);
}

nj_ref nj_socket_new(nj_vm *vm, const char *url)
{
    return stub_conn_not_found(vm, url);
}

nj_ref nj_datagram_new(nj_vm *vm, const char *url)
{
    return stub_conn_not_found(vm, url);
}

nj_ref nj_bt_listen(nj_vm *vm, const char *url)
{
    (void)vm;
    (void)url;
    return NULL;
}

const char *nj_bt_listen_error(nj_vm *vm, const char *url)
{
    (void)vm;
    return url ? url : "Bluetooth disabled";
}

nj_ref nj_bt_connect(nj_vm *vm, const char *url)
{
    (void)vm;
    (void)url;
    return NULL;
}

const char *nj_bt_connect_error(nj_vm *vm, const char *url)
{
    (void)vm;
    return url ? url : "Bluetooth disabled";
}

nj_render_mirror *nj_midp_hd_target(nj_vm *vm, const nj_surface *logical)
{
    (void)vm;
    (void)logical;
    return NULL;
}

const nj_surface *nj_midp_hd_source(nj_vm *vm, const nj_image *image)
{
    (void)vm;
    (void)image;
    return NULL;
}

void nj_midp_hd_invalidate(nj_vm *vm, const nj_surface *logical)
{
    (void)vm;
    (void)logical;
}

void nj_midp_hd_collect(nj_vm *vm)
{
    (void)vm;
}

void nj_midp_hd_dispose(nj_vm *vm)
{
    (void)vm;
}

int nj_midp_hd_present(nj_vm *vm)
{
    (void)vm;
    return 0;
}

int nj_midp_hd_present_image(nj_vm *vm, const nj_image *image)
{
    (void)vm;
    (void)image;
    return 0;
}

#endif /* NJ_VEEBHA_LITE */

typedef int veebha_j2me_stubs_tu_nonempty;
