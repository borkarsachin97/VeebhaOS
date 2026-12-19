# VeebhaOS Root Makefile Helper
# SPDX-License-Identifier: MIT

BUILD_DIR ?= build
CMAKE ?= cmake
BOARD ?= simulator

.PHONY: all build sim test asan ubsan lsan san clean

all: build

ifeq ($(BOARD),obtel_b10)

BSP_DIR ?= boards/obtel_b10

ifneq ($(wildcard $(BSP_DIR)/Makefile),)
build:
	@$(MAKE) -C $(BSP_DIR) TOP_DIR=$(CURDIR) all

clean:
	@$(MAKE) -C $(BSP_DIR) TOP_DIR=$(CURDIR) clean
	@rm -rf $(BUILD_DIR)
else
build:
	@echo "=================================================================="
	@echo "[!] OBTEL B10 Board Support Package (BSP) not found at: $(BSP_DIR)"
	@echo "[!] The RDA8809 hardware drivers are maintained in an external"
	@echo "[!] repository due to proprietary vendor SDK licensing."
	@echo ""
	@echo "    To build for OBTEL B10:"
	@echo "      1. Clone the BSP: git clone <bsp-repo> boards/obtel_b10"
	@echo "      2. Or specify BSP_DIR: make BOARD=obtel_b10 BSP_DIR=/path/to/bsp"
	@echo "=================================================================="
	@exit 1

clean:
	@rm -rf $(BUILD_DIR)
endif

else ifeq ($(BOARD),jio_f320b)

BUILD_DIR = build_jio_f320b
CROSS_COMPILE ?= arm-linux-gnueabihf-

$(BUILD_DIR)/CMakeCache.txt: CMakeLists.txt
	@$(CMAKE) -B $(BUILD_DIR) -S . \
		-DBOARD=jio_f320b \
		-DCMAKE_C_COMPILER=$(CROSS_COMPILE)gcc \
		-DCMAKE_SYSTEM_NAME=Linux \
		-DCMAKE_SYSTEM_PROCESSOR=arm

build: $(BUILD_DIR)/CMakeCache.txt
	@$(CMAKE) --build $(BUILD_DIR) -j$$(nproc)

clean:
	@echo "[CLEAN] Removing Jio F320B build directory..."
	@rm -rf $(BUILD_DIR)

else

V2_SIM_SRCS = \
	boards/simulator/board_info.c \
	boards/simulator/sim_ui_main.c \
	sdk/ui/src/veebha_ui.c \
	sdk/ui/src/veebha_gfx.c \
	sdk/ui/src/veebha_font_montserrat.c \
	sdk/ui/src/veebha_font_deva.c \
	sdk/ui/src/veebha_deva_demo.c \
	sdk/ui/src/veebha_icons.c \
	sdk/ui/src/veebha_emu_rot.c \
	sdk/ui/src/veebha_widgets.c \
	sdk/ui/src/veebha_textedit.c \
	sdk/ui/src/veebha_panel.c \
	sdk/ui/src/veebha_notif.c \
	sdk/ui/src/veebha_phone.c \
	sdk/ui/src/veebha_home.c \
	sdk/ui/src/veebha_db.c \
	sdk/ui/src/veebha_app_messages.c \
	sdk/ui/src/veebha_app_contacts.c \
	sdk/ui/src/veebha_app_tools.c \
	sdk/ui/src/veebha_app_timer.c \
	sdk/ui/src/veebha_app_sysinfo.c \
	sdk/ui/src/veebha_app_music.c \
	sdk/ui/src/veebha_app_files.c \
	sdk/ui/src/veebha_app_games.c \
	sdk/ui/src/veebha_app_chip8.c \
	sdk/ui/src/veebha_app_gb.c \
	sdk/ui/src/veebha_app_nes_ui.c \
	sdk/ui/src/veebha_app_notes.c \
	sdk/ui/src/veebha_app_alarm.c \
	sdk/ui/src/veebha_app_recorder.c \
	sdk/ui/src/veebha_app_camera.c \
	sdk/ui/src/veebha_app_radio.c \
	sdk/ui/src/veebha_app_snake.c \
	sdk/ui/src/veebha_app_usb.c \
	sdk/ui/src/veebha_app_monitor.c \
	sdk/ui/src/veebha_app_mgr.c \
	sdk/ui/src/veebha_app_j2me.c \
	sdk/ui/src/veebha_j2me_stubs.c \
	sdk/ui/src/veebha_app_img.c \
	sdk/ui/src/veebha_app_reader.c \
	third_party/tjpgdec/tjpgd.c \
	third_party/stb/stbi_jpg.c \
	sdk/ui/src/veebha_shell.c \
	sdk/ui/src/veebha_shell_fs.c \
	sdk/ui/src/veebha_shell_hw.c

NJ_DIR = build/ports_src/nano_j2me
ifneq ($(wildcard $(NJ_DIR)/include/nj2me/nj.h),)
NJ_CFLAGS = -I$(NJ_DIR)/include -I$(NJ_DIR)/src/core -I$(NJ_DIR)/src/midp -I$(NJ_DIR)/src/gfx \
	-DVEEBHA_HAS_NANO_J2ME=1 -DNJ_USE_LIBC=1 -DNJ_THREADED_DISPATCH=1 \
	-DNJ_VEEBHA_LITE=1 -DNJ_ENABLE_SUPERINSTR=1 \
	-DNJ_MAX_STATICS=4096 -DNJ_MAX_STACK_SLOTS=2048 -DNJ_MAX_FRAMES=128 \
	-DNJ_MAX_CLASSES=384 -DNJ_MAX_INTERNED=256 -DNJ_MAX_THREADS=16 \
	-DNJ_ENABLE_M3G=0 -DNJ_ENABLE_MASCOT=0 -DNJ_ENABLE_SAX=0 \
	-DNJ_ENABLE_VIDEO=0 -DNJ_ENABLE_H263=0 -DNJ_ENABLE_M4V=0 \
	-DNJ_ENABLE_AMR=0 -DNJ_ENABLE_MP3=0 -DNJ_ENABLE_TTF=0 \
	-DNJ_ENABLE_FONT_CJK=0 -DNJ_ENABLE_FONT_CJK_AA=0 \
	-DNJ_PIXFMT=NJ_PIXFMT_RGB565 -DNJ_ENABLE_JPEG=1 -DNJ_ENABLE_MIDI=1 \
	-DNJ_ENABLE_MEDIA=1 -DNJ_ENABLE_FLOAT=1

NJ_REL_SRCS = \
	core/nj_app.c core/nj_avcodec.c core/nj_builtins.c core/nj_cheat.c \
	core/nj_class.c core/nj_detect.c core/nj_device.c core/nj_engine.c \
	core/nj_heap.c core/nj_interp.c core/nj_lib_boxing.c core/nj_lib_math.c \
	core/nj_lib_object.c core/nj_lib_string.c core/nj_lib_system.c \
	core/nj_lib_thread.c core/nj_native.c core/nj_save.c core/nj_string.c \
	core/nj_thread.c core/nj_vm.c \
	gfx/nj_codec.c gfx/nj_font.c gfx/nj_gfx.c gfx/nj_gfx_raster.c \
	gfx/nj_gfx_triangles.c gfx/nj_gif.c gfx/nj_jpeg.c gfx/nj_png.c gfx/nj_text.c \
	zip/nj_inflate.c zip/nj_zip.c \
	midp/nj_lib_lcdui.c midp/nj_lib_game.c midp/nj_lib_rms.c midp/nj_lib_midlet.c \
	midp/nj_lib_media.c midp/nj_lib_nokia.c midp/nj_lib_fc.c midp/nj_lib_io.c \
	midp/nj_lib_util.c midp/nj_midi.c

NJ_SIM_OBJS  = $(patsubst %.c,$(BUILD_DIR)/nj_sim/%.o,$(NJ_REL_SRCS))
NJ_ASAN_OBJS = $(patsubst %.c,$(BUILD_DIR)_asan/nj_asan/%.o,$(NJ_REL_SRCS))

$(BUILD_DIR)/nj_sim/%.o: $(NJ_DIR)/src/%.c
	@mkdir -p $(dir $@)
	@gcc -O2 -std=c99 -w $(NJ_CFLAGS) -c $< -o $@

$(BUILD_DIR)_asan/nj_asan/%.o: $(NJ_DIR)/src/%.c
	@mkdir -p $(dir $@)
	@gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -std=c99 -w $(NJ_CFLAGS) -c $< -o $@
else
NJ_CFLAGS    =
NJ_SIM_OBJS  =
NJ_ASAN_OBJS =
endif

$(BUILD_DIR)/veebha_ui_sim: $(V2_SIM_SRCS) $(NJ_SIM_OBJS)
	@mkdir -p $(BUILD_DIR)
	@gcc -O2 -Wall -Wextra \
		-I . -I boards/ -I sdk/include -I sdk/ui/include -I third_party/tjpgdec -I third_party/stb $(NJ_CFLAGS) \
		$(V2_SIM_SRCS) $(NJ_SIM_OBJS) \
		-lSDL2 -lm -o $(BUILD_DIR)/veebha_ui_sim

build: $(BUILD_DIR)/veebha_ui_sim

sim: build
	@echo "[SIM] Launching Native VeebhaOS Desktop Simulator..."
	@./$(BUILD_DIR)/veebha_ui_sim

test: build
	@echo "[TEST] Running automated test verification..."
	@./$(BUILD_DIR)/veebha_ui_sim --test

asan: $(NJ_ASAN_OBJS)
	@echo "[ASAN+UBSAN+LSAN] Building with AddressSanitizer + UBSan + LeakSanitizer..."
	@mkdir -p $(BUILD_DIR)_asan
	@gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra \
		-I . -I boards/ -I sdk/include -I sdk/ui/include -I third_party/tjpgdec -I third_party/stb $(NJ_CFLAGS) \
		$(V2_SIM_SRCS) $(NJ_ASAN_OBJS) \
		-lSDL2 -lm -o $(BUILD_DIR)_asan/veebha_ui_sim
	@echo "[ASAN+UBSAN+LSAN] Running automated test verification..."
	@ASAN_OPTIONS=detect_leaks=1:strict_string_checks=1:detect_stack_use_after_return=1:abort_on_error=1 \
	 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	 ./$(BUILD_DIR)_asan/veebha_ui_sim --test

ubsan: asan
lsan: asan
san: asan

sim_v2: sim
test_v2: test

BSP_DIR ?= boards/obtel_b10

obtel:
	@if [ -f "$(BSP_DIR)/Makefile" ]; then \
		$(MAKE) -C "$(BSP_DIR)" TOP_DIR="$(CURDIR)" v2; \
	else \
		echo "=================================================================="; \
		echo "[!] Hardware BSP not found at: $(BSP_DIR)"; \
		echo "    Pass BSP_DIR=/path/to/bsp or clone BSP into boards/obtel_b10"; \
		echo "=================================================================="; \
		exit 1; \
	fi

obtel_v2: obtel

clean:
	@echo "[CLEAN] Removing simulator build artifacts..."
	@rm -rf $(BUILD_DIR)/nj_sim $(BUILD_DIR)/veebha_ui_sim $(BUILD_DIR)_asan
	@if [ -f "$(BSP_DIR)/Makefile" ]; then $(MAKE) -C "$(BSP_DIR)" TOP_DIR="$(CURDIR)" clean 2>/dev/null || true; fi

endif
