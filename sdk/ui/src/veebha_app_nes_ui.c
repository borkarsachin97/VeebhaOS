/*
 * VeebhaOS - NES Console Stub (used when InfoNES C++ core is not linked)
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"

#ifndef VEEBHA_HAS_INFONES

void veebha_app_nes_open_file(const char *path)
{
    (void)path;
    ui_message("NES Console", "InfoNES core is not linked on this target.\nPut .nes ROMs on SD card!");
}

void veebha_app_nes_open(void)
{
    veebha_app_nes_open_file(NULL);
}

#endif
