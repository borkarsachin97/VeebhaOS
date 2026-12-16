/*
 * VeebhaOS - Embedded Operating System for Feature Phones
 *
 * System Monitor & Dedicated Telemetry Graph View
 *   Monitor Pages (Left/Right):
 *     1. CPU & Bus   load graph, XCPU/MemBridge clocks, 1M bench, idle gating, frame time
 *     2. Memory      heap free graph, usage bar, low-water mark, RTOS tasks, UI stack
 *     3. Power       battery voltage graph, charger/VBUS, backlight, timeout state
 *     4. Audio & IO  live audio codec/stream/underrun status + keypad IRQ/bounce stats
 *   Dedicated Graph View (enter via * in Monitor, Tools, Menu, or `open graphs`):
 *     - Zoomed full-height live graph with MIN/AVG/PEAK/NOW badges & gridlines
 *     - 2x2 Quad Telemetry dashboard plotting CPU, Heap, Battery, and Frame ms live
 *
 * SPDX-License-Identifier: MIT
 */

#include "veebha_ui.h"
#include "sdk/include/veebha_hal.h"
#include <stdio.h>
#include <string.h>

#if BOARD_HAS_HAL_SYS_STATS
#include "hal_sys_ctrl.h"
#include "hal_gouda.h"
#include "sys_stats.h"
#endif
#if BOARD_HAS_HAL_PMD
#include "hal_pmd.h"
#endif
#if BOARD_HAS_HAL_KEYPAD_MATRIX
#include "keypad.h"
#endif
#if BOARD_HAS_HAL_TIMER
#include "timer.h"
#endif
#if BOARD_HAS_RTOS_TASKS
#include "FreeRTOS.h"
#endif

/* =========================================================================
 *  Part 1: Multi-Page System Monitor
 * ========================================================================= */

enum { PG_CPU, PG_MEM, PG_POWER, PG_IO, PG_COUNT };
static const char *const s_page_names[PG_COUNT] = {
    "Monitor: CPU/Bus",
    "Monitor: Memory",
    "Monitor: Power",
    "Monitor: Audio/IO"
};

static int s_page = 0;
#if BOARD_HAS_HAL_SYS_STATS
static uint32_t s_bench_us = 0;
#endif
static screen_t s_monitor_screen;

#if !BOARD_HAS_HAL_SYS_STATS
#define SIM_HIST 60
static uint16_t s_sim_cpu[SIM_HIST];
static uint16_t s_sim_heap[SIM_HIST];
static uint16_t s_sim_batt[SIM_HIST];
static uint16_t s_sim_frame[SIM_HIST];
static int      s_sim_head = 0;
static bool     s_sim_seeded = false;

static void sim_seed_histories(void)
{
    if (s_sim_seeded) return;
    s_sim_seeded = true;
    for (int i = 0; i < SIM_HIST; i++) {
        s_sim_cpu[i]   = (uint16_t)(160 + ((i * 53) % 280));
        s_sim_heap[i]  = (uint16_t)(1470 + ((i * 7) % 36));
        s_sim_batt[i]  = (uint16_t)(4120 + ((i * 3) % 45));
        s_sim_frame[i] = (uint16_t)(12 + ((i * 5) % 18));
    }
    s_sim_head = 0;
}
#endif

static const int W_GRAPH = LCD_WIDTH - 2 * UI_PAD;
#define MONITOR_GRAPH_Y (UI_TOP + 16)
#define MONITOR_GRAPH_H 38

static void row(int y, const char *label, const char *value, uint16_t c)
{
    ui_kv(UI_PAD + 2, y, LCD_WIDTH - 2 * UI_PAD - 4, label, value, c);
}

static void draw_page_dots(void)
{
    int x = LCD_WIDTH / 2 - (PG_COUNT * 9) / 2;
    int y = UI_BOTTOM - 7;
    for (int i = 0; i < PG_COUNT; i++)
        gfx_fill(x + i * 9, y, (i == s_page) ? 7 : 4, 3, (i == s_page) ? C_ACCENT : C_CARD_HI);
}

static void monitor_draw_metric_graph(const uint16_t *data, int n, int head, int max_v, uint16_t col)
{
    gfx_graph_ex(UI_PAD, MONITOR_GRAPH_Y, W_GRAPH, MONITOR_GRAPH_H,
                 data, n, head, max_v, col, GFX_GRAPH_GRID | GFX_GRAPH_AREA,
                 NULL, NULL, NULL);
}

#if BOARD_HAS_HAL_SYS_STATS

static void page_cpu(void)
{
    char buf[40];
    int y = UI_TOP + 4;
    uint32_t load = sys_cpu_load_pm();
    uint32_t hw_mhz = hal_SysGetCpuFreqHwHz() / 1000000u;
    uint32_t mem_mhz = hal_SysGetMemFreqHwHz() / 1000000u;

    snprintf(buf, sizeof(buf), "%u.%u %%", (unsigned)(load / 10), (unsigned)(load % 10));
    row(y, "CPU Load", buf, load > 800 ? C_ERR : (load > 500 ? C_WARN : C_OK));
    monitor_draw_metric_graph(sys_hist_load(), SYS_HIST, sys_hist_head(), 1000, C_ACCENT);
    y += 54;

    snprintf(buf, sizeof(buf), "%u / %u MHz", (unsigned)hw_mhz, (unsigned)mem_mhz);
    row(y, "CPU / PSRAM", buf, C_CYAN);
    y += 12;
    if (s_bench_us)
        snprintf(buf, sizeof(buf), "%u.%u ms", (unsigned)(s_bench_us / 1000), (unsigned)((s_bench_us % 1000) / 100));
    else
        snprintf(buf, sizeof(buf), "OK = run");
    row(y, "Bench 1M", buf, C_TEXT);
    y += 12;
    row(y, "Idle gating", sys_idle_sleep_enabled() ? "ON (Cpu_Sleep)" : "OFF",
        sys_idle_sleep_enabled() ? C_OK : C_WARN);
    y += 12;
    snprintf(buf, sizeof(buf), "%u ms / %u fps", (unsigned)(sys_frame_us() / 1000u), (unsigned)sys_fps());
    row(y, "Frame", buf, C_TEXT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u wakes", (unsigned)sys_idle_wakes());
    row(y, "* Graph View", buf, C_ACCENT);
    y += 12;
    snprintf(buf, sizeof(buf), "%s %uM",
             hal_GoudaGetSpeedName(hal_GoudaGetSpeed()),
             (unsigned)((hal_GoudaGetWriteFreqKHz() + 500u) / 1000u));
    row(y, "# GOUDA", buf, C_CYAN);
}

static void page_mem(void)
{
    char buf[40];
    int y = UI_TOP + 4;
    uint32_t free_b = (uint32_t)xPortGetFreeHeapSize();
    uint32_t total_kb = (uint32_t)(configTOTAL_HEAP_SIZE / 1024u);
    uint32_t free_kb  = free_b / 1024u;
    uint32_t used_kb  = total_kb - free_kb;

    snprintf(buf, sizeof(buf), "%u / %u KB", (unsigned)free_kb, (unsigned)total_kb);
    row(y, "Heap Free", buf, C_OK);
    monitor_draw_metric_graph(sys_hist_heap(), SYS_HIST, sys_hist_head(), (int)total_kb, C_OK);
    y += 54;

    gfx_bar(UI_PAD + 2, y, LCD_WIDTH - 2 * UI_PAD - 4, 4, (int)used_kb, (int)total_kb, C_ACCENT);
    y += 9;
    snprintf(buf, sizeof(buf), "%u KB", (unsigned)(sys_heap_min_free() / 1024u));
    row(y, "Low-water", buf, C_TEXT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u KB", (unsigned)used_kb);
    row(y, "Heap Used", buf, C_TEXT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u active", (unsigned)sys_task_count());
    row(y, "RTOS tasks", buf, C_CYAN);
    y += 12;
    snprintf(buf, sizeof(buf), "%u B free", (unsigned)(sys_ui_stack_free_words() * 4u));
    row(y, "UI stack", buf, sys_ui_stack_free_words() < 128 ? C_ERR : C_OK);
}

static void page_power(void)
{
    char buf[40];
    int y = UI_TOP + 4;
    static const char *const pw_names[] = { "ON", "DIM", "OFF" };

    snprintf(buf, sizeof(buf), "%u mV (%u%%)", (unsigned)hal_PmdGetBatteryMv(), (unsigned)hal_PmdGetBatteryPercent());
    row(y, "Battery", buf, C_OK);
    monitor_draw_metric_graph(sys_hist_mv(), SYS_HIST, sys_hist_head(), 4400, C_OK);
    y += 54;

    row(y, "Charger / USB", hal_PmdIsChargerPlugged() ? "PLUGGED" : "UNPLUGGED",
        hal_PmdIsChargerPlugged() ? C_OK : C_WARN);
    y += 12;
    snprintf(buf, sizeof(buf), "%u / 7", (unsigned)hal_PmdGetBacklight());
    row(y, "Backlight", buf, C_TEXT);
    y += 12;
    row(y, "Screen", pw_names[sys_power_state()], C_TEXT);
    y += 12;
    if (sys_power_get_timeout())
        snprintf(buf, sizeof(buf), "%u s", (unsigned)sys_power_get_timeout());
    else
        snprintf(buf, sizeof(buf), "Never");
    row(y, "Auto-off", buf, C_TEXT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u s", (unsigned)(sys_power_idle_ms(timer_get_ms()) / 1000u));
    row(y, "Idle for", buf, C_DIM);
}

static void page_io(void)
{
    veebha_sys_metrics_t m;
    veebha_hal_get_sys_metrics(&m);
    char buf[40];
    int y = UI_TOP + 5;

    gfx_round(UI_PAD, y, W_GRAPH, 52, UI_RADIUS, C_CARD);
    gfx_pill(UI_PAD + 6, y + 6,
             m.audio_active ? (m.audio_playing ? "PLAY" : "PAUSE") : "IDLE",
             m.audio_playing ? C_OK : C_CARD_HI,
             m.audio_playing ? C_SEL_TEXT : C_TEXT);
    gfx_pill(UI_PAD + 50, y + 6, m.audio_format,
             m.audio_active ? C_CYAN : C_CARD_HI,
             m.audio_active ? C_SEL_TEXT : C_DIM);
    snprintf(buf, sizeof(buf), "Drop:%u", (unsigned)m.audio_underruns);
    gfx_text(UI_PAD + W_GRAPH - 6 - gfx_text_width(buf, FONT_SMALL, 1), y + 8,
             buf, m.audio_underruns ? C_ERR : C_OK, FONT_SMALL, 1, 0);

    gfx_text(UI_PAD + 6, y + 23, m.audio_active && m.audio_track[0] ? m.audio_track : "No track playing",
             C_TEXT, FONT_SMALL, 1, W_GRAPH - 12);
    snprintf(buf, sizeof(buf), "%02u:%02u / %02u:%02u",
             (unsigned)(m.audio_elapsed_s / 60u), (unsigned)(m.audio_elapsed_s % 60u),
             (unsigned)(m.audio_total_s / 60u), (unsigned)(m.audio_total_s % 60u));
    gfx_text(UI_PAD + 6, y + 36, buf, C_DIM, FONT_SMALL, 1, 0);
    y += 58;

    snprintf(buf, sizeof(buf), "%s", keypad_get_last_key_name());
    row(y, "Last key", buf, C_ACCENT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u / %u", (unsigned)keypad_get_press_count(), (unsigned)keypad_get_irq_count());
    row(y, "Press / IRQ", buf, C_TEXT);
    y += 12;
    snprintf(buf, sizeof(buf), "%u rejected", (unsigned)sys_bounce_rejected());
    row(y, "Key bounce", buf, sys_bounce_rejected() ? C_WARN : C_OK);
    y += 12;
    row(y, "Press *", "Open Graph View", C_CYAN);
}

#else /* simulator */

static void sim_page(const char *label, const char *val, const uint16_t *arr, int max_v, uint16_t col, const char *b1, const char *b2)
{
    sim_seed_histories();
    int y = UI_TOP + 4;
    row(y, label, val, col);
    monitor_draw_metric_graph(arr, SIM_HIST, s_sim_head, max_v, col);
    y += 54;
    row(y, "Bus / Mode", b1, C_CYAN);
    y += 13;
    row(y, "Detail", b2, C_DIM);
    y += 13;
    row(y, "Shortcut", "* = Open Graph View", C_ACCENT);
}

static void page_cpu(void)
{
    veebha_sys_metrics_t m;
    veebha_hal_get_sys_metrics(&m);
    char v[24];
    snprintf(v, sizeof(v), "%u.%u %%", m.cpu_load_pm / 10, m.cpu_load_pm % 10);
    sim_page("CPU Load", v, s_sim_cpu, 1000, C_ACCENT, "312 / 104 MHz", "simulator telemetry");
}

static void page_mem(void)
{
    sim_page("Heap Free", "1480 / 1536 KB", s_sim_heap, 1536, C_OK, "1440 KB low", "static + heap pool");
}

static void page_power(void)
{
    sim_page("Battery", "4150 mV (85%)", s_sim_batt, 4400, C_OK, "USB Connected", "Screen timeout 15s");
}

static void page_io(void)
{
    veebha_sys_metrics_t m;
    veebha_hal_get_sys_metrics(&m);
    int y = UI_TOP + 8;
    gfx_round(UI_PAD, y, W_GRAPH, 48, UI_RADIUS, C_CARD);
    gfx_pill(UI_PAD + 6, y + 6, "IDLE", C_CARD_HI, C_ON_HI);
    gfx_pill(UI_PAD + 44, y + 6, m.audio_format, C_CYAN, C_SEL_TEXT);
    gfx_text(UI_PAD + 6, y + 26, "Audio & I/O Telemetry", C_TEXT, FONT_SMALL, 1, W_GRAPH - 12);
    y += 56;
    row(y, "Input Mode", "Debounced 5x5", C_TEXT);
    row(y + 13, "Bounces", "0 rejected", C_OK);
    row(y + 26, "Shortcut", "* = Open Graph View", C_ACCENT);
}

#endif

static void monitor_draw(screen_t *s)
{
    s->title = s_page_names[s_page];
    switch (s_page) {
    case PG_CPU:   page_cpu();   break;
    case PG_MEM:   page_mem();   break;
    case PG_POWER: page_power(); break;
    default:       page_io();    break;
    }
    draw_page_dots();
}

#ifdef VEEBHA_MONITOR_CLEAR_OPT
bool veebha_monitor_clear_viewport(screen_t *s)
{
    if (s != &s_monitor_screen || s->draw != monitor_draw || s->overlay ||
        (s_page != PG_CPU && s_page != PG_MEM && s_page != PG_POWER) ||
        UI_PAD < 0 || UI_PAD * 2 >= LCD_WIDTH || UI_RADIUS < 0 || UI_RADIUS > 12 ||
        UI_RADIUS * 2 >= MONITOR_GRAPH_H || UI_RADIUS * 2 >= W_GRAPH ||
        UI_CONTENT_H <= 0)
        return false;
    int top = MONITOR_GRAPH_Y + UI_RADIUS;
    int bottom = MONITOR_GRAPH_Y + MONITOR_GRAPH_H - UI_RADIUS;
    if (top < UI_TOP) top = UI_TOP;
    if (bottom > UI_BOTTOM) bottom = UI_BOTTOM;
    if (bottom <= top) return false;
    gfx_fill(0, UI_TOP, LCD_WIDTH, top - UI_TOP, C_BG);
    gfx_fill(0, top, UI_PAD, bottom - top, C_BG);
    gfx_fill(LCD_WIDTH - UI_PAD, top, UI_PAD, bottom - top, C_BG);
    gfx_fill(0, bottom, LCD_WIDTH, UI_BOTTOM - bottom, C_BG);
    return true;
}
#endif

static void monitor_tick(screen_t *s)
{
    (void)s;
#if !BOARD_HAS_HAL_SYS_STATS
    sim_seed_histories();
    s_sim_cpu[s_sim_head]   = (uint16_t)(140 + (s_sim_head * 43) % 340);
    s_sim_heap[s_sim_head]  = (uint16_t)(1465 + (s_sim_head * 11) % 42);
    s_sim_batt[s_sim_head]  = (uint16_t)(4110 + (s_sim_head * 5) % 55);
    s_sim_frame[s_sim_head] = (uint16_t)(10 + (s_sim_head * 7) % 24);
    s_sim_head = (s_sim_head + 1) % SIM_HIST;
#endif
}

static void monitor_enter(screen_t *s)
{
    (void)s;
#if BOARD_HAS_HAL_SYS_STATS
    sys_power_inhibit(true);
#endif
}

static void monitor_leave(screen_t *s)
{
    (void)s;
#if BOARD_HAS_HAL_SYS_STATS
    sys_power_inhibit(false);
#endif
}

#if BOARD_HAS_HAL_SYS_STATS
static void cycle_freq(int dir)
{
    static const HAL_SYS_FREQ_T steps[] = {
        HAL_SYS_FREQ_26M, HAL_SYS_FREQ_52M, HAL_SYS_FREQ_104M, HAL_SYS_FREQ_208M, HAL_SYS_FREQ_312M
    };
    uint32_t hw = hal_SysGetCpuFreqHwHz();
    int cur = 4;
    for (int i = 0; i < 5; i++) {
        if ((uint32_t)steps[i] >= hw) { cur = i; break; }
    }
    cur += dir;
    if (cur < 0) cur = 0;
    if (cur > 4) cur = 4;
    hal_SysSetCpuFreq(steps[cur]);
    s_bench_us = 0;
}
#endif

static void monitor_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;

    if (ev->code == KEY_RIGHT) {
        s_page = (s_page + 1) % PG_COUNT;
        ui_redraw();
    } else if (ev->code == KEY_LEFT) {
        s_page = (s_page + PG_COUNT - 1) % PG_COUNT;
        ui_redraw();
    } else if (ev->code == KEY_STAR) {
        veebha_app_graphs_open();
    }
#if BOARD_HAS_HAL_SYS_STATS
    else if (s_page == PG_CPU && ev->code == KEY_CENTER) {
        s_bench_us = hal_SysBenchUs();
        ui_redraw();
    } else if (s_page == PG_CPU && ev->code == KEY_UP) {
        cycle_freq(+1);
        ui_redraw();
    } else if (s_page == PG_CPU && ev->code == KEY_DOWN) {
        cycle_freq(-1);
        ui_redraw();
    } else if (s_page == PG_CPU && ev->code == KEY_LSOFT) {
        sys_idle_sleep_enable(!sys_idle_sleep_enabled());
        ui_redraw();
    } else if (s_page == PG_CPU && ev->code == KEY_HASH) {
        hal_GoudaSetSpeed((hal_gouda_speed_t)((hal_GoudaGetSpeed() + 1) % HAL_GOUDA_SPEED_COUNT));
        ui_redraw();
    }
#endif
    else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_monitor_screen = {
    .title   = "Monitor: CPU/Bus",
    .left    = "Idle",
    .center  = "Bench",
    .right   = "Back",
    .enter   = monitor_enter,
    .leave   = monitor_leave,
    .draw    = monitor_draw,
    .key     = monitor_key,
    .tick    = monitor_tick,
    .tick_ms = 500
};

void veebha_app_monitor_open(void)
{
    s_page = 0;
    ui_push(&s_monitor_screen);
}

/* =========================================================================
 *  Part 2: Dedicated Telemetry Graph View (Zoomed & Quad Dashboard)
 * ========================================================================= */

enum { GV_CPU = 0, GV_HEAP, GV_BATT, GV_FRAME, GV_COUNT };

static int  s_gv_metric = GV_CPU;
static bool s_gv_quad   = false;
static bool s_gv_paused = false;
static screen_t s_graphs_screen;

typedef struct {
    const char *title;
    const char *short_name;
    const char *unit;
    int         fixed_max;
    uint32_t    flags;
} gv_meta_t;

static const gv_meta_t s_gv_meta[GV_COUNT] = {
    { "Graph: CPU Load",  "CPU",   "%",   1000, GFX_GRAPH_GRID | GFX_GRAPH_AREA },
    { "Graph: Free Heap", "HEAP",  "KB",  1536, GFX_GRAPH_GRID | GFX_GRAPH_AREA | GFX_GRAPH_AUTO },
    { "Graph: Battery",   "BATT",  "mV",  4400, GFX_GRAPH_GRID | GFX_GRAPH_AREA | GFX_GRAPH_AUTO },
    { "Graph: Frame ms",  "FRAME", "ms",  60,   GFX_GRAPH_GRID | GFX_GRAPH_AREA | GFX_GRAPH_AUTO }
};

static uint16_t gv_color(int m)
{
    switch (m) {
    case GV_HEAP:  return C_OK;
    case GV_BATT:  return C_OK;
    case GV_FRAME: return C_CYAN;
    case GV_CPU:
    default:       return C_ACCENT;
    }
}

static const uint16_t *gv_get_series(int m, int *n, int *head)
{
#if BOARD_HAS_HAL_SYS_STATS
    *n = SYS_HIST;
    *head = sys_hist_head();
    switch (m) {
    case GV_CPU:   return sys_hist_load();
    case GV_HEAP:  return sys_hist_heap();
    case GV_BATT:  return sys_hist_mv();
    default:       return sys_hist_frame_ms();
    }
#else
    sim_seed_histories();
    *n = SIM_HIST;
    *head = s_sim_head;
    switch (m) {
    case GV_CPU:   return s_sim_cpu;
    case GV_HEAP:  return s_sim_heap;
    case GV_BATT:  return s_sim_batt;
    default:       return s_sim_frame;
    }
#endif
}

static void gv_fmt_val(int metric, int v, char *buf, size_t n)
{
    if (metric == GV_CPU) {
        snprintf(buf, n, "%d.%d%%", v / 10, v % 10);
    } else if (metric == GV_HEAP) {
        snprintf(buf, n, "%dK", v);
    } else if (metric == GV_BATT) {
        snprintf(buf, n, "%d.%02dV", v / 1000, (v % 1000) / 10);
    } else {
        snprintf(buf, n, "%dms", v);
    }
}

static void gv_draw_quad(void)
{
    int tile_w = (LCD_WIDTH - 3 * UI_PAD) / 2;
    int tile_h = (UI_CONTENT_H - 3 * UI_PAD) / 2;
    for (int i = 0; i < GV_COUNT; i++) {
        int col = i & 1;
        int row_i = i >> 1;
        int tx = UI_PAD + col * (tile_w + UI_PAD);
        int ty = UI_TOP + UI_PAD + row_i * (tile_h + UI_PAD);
        bool sel = (i == s_gv_metric);

        ui_card_bg(tx, ty, tile_w, tile_h, sel);
        if (sel) gfx_rect(tx, ty, tile_w, tile_h, gv_color(i));

        int n = 0, head = 0, min_v = 0, max_v = 0, last_v = 0;
        const uint16_t *series = gv_get_series(i, &n, &head);
        int gh = tile_h - 20;
        gfx_graph_ex(tx + 2, ty + 16, tile_w - 4, gh,
                     series, n, head, s_gv_meta[i].fixed_max,
                     gv_color(i), s_gv_meta[i].flags,
                     &min_v, &max_v, &last_v);

        char vbuf[20];
        gv_fmt_val(i, last_v, vbuf, sizeof(vbuf));
        gfx_text(tx + 5, ty + 4, s_gv_meta[i].short_name, sel ? C_ON_HI : gv_color(i), FONT_SMALL, 1, 0);
        int vw = gfx_text_width(vbuf, FONT_SMALL, 1);
        gfx_text(tx + tile_w - 5 - vw, ty + 4, vbuf, sel ? C_ON_HI : C_TEXT, FONT_SMALL, 1, 0);
    }
}

static void gv_draw_zoom(void)
{
    const gv_meta_t *meta = &s_gv_meta[s_gv_metric];
    uint16_t color = gv_color(s_gv_metric);
    int n = 0, head = 0, min_v = 0, max_v = 0, last_v = 0;
    const uint16_t *series = gv_get_series(s_gv_metric, &n, &head);

    int y = UI_TOP + 4;
    int w = LCD_WIDTH - 2 * UI_PAD;
    int gh = UI_CONTENT_H - 46;
    int gy = y + 18;

    gfx_graph_ex(UI_PAD, gy, w, gh,
                 series, n, head, meta->fixed_max, color, meta->flags,
                 &min_v, &max_v, &last_v);

    /* Compute window average */
    int cnt = (w - 6 < n) ? (w - 6) : n;
    int64_t sum = 0;
    for (int i = 0; i < cnt; i++) {
        int idx = (head - 1 - i + n) % n;
        sum += series[idx];
    }
    int avg_v = (cnt > 0) ? (int)(sum / cnt) : 0;

    char now_buf[24], state_buf[12];
    gv_fmt_val(s_gv_metric, last_v, now_buf, sizeof(now_buf));
    snprintf(state_buf, sizeof(state_buf), s_gv_paused ? "HOLD" : "LIVE");

    gfx_pill(UI_PAD, y, meta->short_name, color, C_SEL_TEXT);
    gfx_pill(UI_PAD + 44, y, state_buf, s_gv_paused ? C_WARN : C_OK, C_SEL_TEXT);
    char hdr_val[32];
    snprintf(hdr_val, sizeof(hdr_val), "NOW %s", now_buf);
    int hw = gfx_text_width(hdr_val, FONT_SMALL, 1);
    gfx_text(LCD_WIDTH - UI_PAD - hw, y + 3, hdr_val, C_TEXT, FONT_SMALL, 1, 0);

    /* Summary stat pills below chart (all aligned cleanly inside each 1/3 box) */
    int sy = gy + gh + 5;
    int box_w = (w - 8) / 3;
    char sbuf[16];

    gv_fmt_val(s_gv_metric, min_v, sbuf, sizeof(sbuf));
    int b0 = UI_PAD;
    gfx_round(b0, sy, box_w, 18, UI_RADIUS, C_CARD);
    gfx_text(b0 + 3, sy + 5, "MN", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(b0 + box_w - 3 - gfx_text_width(sbuf, FONT_SMALL, 1), sy + 5, sbuf, C_TEXT, FONT_SMALL, 1, 0);

    gv_fmt_val(s_gv_metric, avg_v, sbuf, sizeof(sbuf));
    int b1 = UI_PAD + box_w + 4;
    gfx_round(b1, sy, box_w, 18, UI_RADIUS, C_CARD);
    gfx_text(b1 + 3, sy + 5, "AV", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(b1 + box_w - 3 - gfx_text_width(sbuf, FONT_SMALL, 1), sy + 5, sbuf, color, FONT_SMALL, 1, 0);

    gv_fmt_val(s_gv_metric, max_v, sbuf, sizeof(sbuf));
    int b2 = UI_PAD + 2 * (box_w + 4);
    gfx_round(b2, sy, box_w, 18, UI_RADIUS, C_CARD);
    gfx_text(b2 + 3, sy + 5, "PK", C_DIM, FONT_SMALL, 1, 0);
    gfx_text(b2 + box_w - 3 - gfx_text_width(sbuf, FONT_SMALL, 1), sy + 5, sbuf, C_WARN, FONT_SMALL, 1, 0);
}

static void graphs_draw(screen_t *s)
{
    s->title  = s_gv_quad ? "Graphs: Quad 4x" : s_gv_meta[s_gv_metric].title;
    s->left   = s_gv_quad ? "Zoom" : "Quad";
    s->center = s_gv_paused ? "Live" : "Hold";
    if (s_gv_quad)
        gv_draw_quad();
    else
        gv_draw_zoom();
}

static void graphs_tick(screen_t *s)
{
    (void)s;
    if (s_gv_paused) return;
#if !BOARD_HAS_HAL_SYS_STATS
    monitor_tick(s);
#endif
}

static void graphs_key(screen_t *s, const key_event_t *ev)
{
    (void)s;
    if (!ev->down) return;
    if (ev->code == KEY_RIGHT) {
        s_gv_metric = (s_gv_metric + 1) % GV_COUNT;
        ui_redraw();
    } else if (ev->code == KEY_LEFT) {
        s_gv_metric = (s_gv_metric + GV_COUNT - 1) % GV_COUNT;
        ui_redraw();
    } else if (ev->code == KEY_UP || ev->code == KEY_DOWN || ev->code == KEY_LSOFT) {
        s_gv_quad = !s_gv_quad;
        ui_redraw();
    } else if (ev->code == KEY_CENTER) {
        s_gv_paused = !s_gv_paused;
        ui_redraw();
    } else if (ev->code == KEY_RSOFT) {
        ui_pop();
    }
}

static screen_t s_graphs_screen = {
    .title   = "Graphs: CPU Load",
    .left    = "Quad",
    .center  = "Hold",
    .right   = "Back",
    .enter   = monitor_enter,
    .leave   = monitor_leave,
    .draw    = graphs_draw,
    .key     = graphs_key,
    .tick    = graphs_tick,
    .tick_ms = 500
};

void veebha_app_graphs_open(void)
{
    s_gv_paused = false;
    ui_push(&s_graphs_screen);
}
