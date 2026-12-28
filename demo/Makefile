# Browser demo: the tablet's own screens (src/ui.cpp and the modules it uses) compiled to WebAssembly.
# See README.md. Needs the Emscripten SDK on PATH (em++), and the same libraries as the firmware.
#
#   make deps    # fetch M5GFX, M5Unified and TinyGPSPlus, pinned to the commits below, into build/deps
#   make         # build/dist/ with index.html, demo.js, openrowcoach_demo.js and .wasm
#   make test    # runs the build in Node: Home draws, a tap changes the screen, the replay matches the card files
#   make serve   # http://localhost:8000/ (any static server works; no special headers are needed)

ROOT := $(abspath ..)
BUILD := $(abspath build)
DEPS := $(BUILD)/deps
M5GFX_SRC ?= $(firstword $(wildcard $(ROOT)/.pio/libdeps/*/M5GFX/src) $(DEPS)/M5GFX/src)
M5UNIFIED_SRC ?= $(firstword $(wildcard $(ROOT)/.pio/libdeps/*/M5Unified/src) $(DEPS)/M5Unified/src)
TINYGPS_SRC ?= $(firstword $(wildcard $(ROOT)/.pio/libdeps/*/TinyGPSPlus/src) $(DEPS)/TinyGPSPlus/src)
FW_VERSION ?= $(shell git -C $(ROOT) describe --tags --exact-match 2>/dev/null | sed 's/^v//')
ifeq ($(FW_VERSION),)
FW_VERSION := 0.0.0-dev
endif
NODE ?= $(or $(EMSDK_NODE),node)
FW_BUILD ?= $(shell git -C $(ROOT) rev-parse --short=7 HEAD 2>/dev/null || echo nogit)

CXX := em++
CC := emcc
# __linux__ makes M5GFX pick its framebuffer back end, which only the software renderer of it is used here.
# Exceptions let a task body unwind when it waits for a notification (demo/shim/m5_shim.cpp).
COMMON := -O2 -w -fexceptions -D__linux__=1 -DLGFX_LINUX_FB -DOPENROW_DEMO=1 -DOPENROWCOACH_DEMO -DFW_VERSION='"$(FW_VERSION)"' -DFW_BUILD='"$(FW_BUILD)"'
INC := -I$(ROOT)/demo -I$(ROOT)/demo/shim -I$(ROOT)/src -I$(M5GFX_SRC) -I$(M5UNIFIED_SRC) -I$(TINYGPS_SRC)
CXXFLAGS := -std=gnu++17 $(COMMON) $(INC)
CFLAGS := -w -O2 -I$(M5GFX_SRC)

# Firmware modules that run unchanged. Everything else the screens call is in demo/stubs.
FIRMWARE := ui efficiency gps_nav i18n icons imu_stroke keyboard map_data maps_ui map_view metrics oar_control_ui oar_test_ui \
  ota_notes_ui oars remote segments sessions_ui settings startup_oars startup_ui stroke_anatomy stroke_detector targets track \
  training training_history training_session training_session_device training_store training_ui
OWN := main shim/m5_shim stubs/device stubs/network stubs/replay stubs/storage stubs/display_fb
LGFX := LGFXBase lgfx_v1 lgfx_fonts lgfx_v1_platforms lgfx_v1_panel lgfx_v1_touch

OBJ_FW := $(FIRMWARE:%=$(BUILD)/obj/src/%.o)
OBJ_OWN := $(OWN:%=$(BUILD)/obj/demo/%.o)
OBJ_LGFX := $(LGFX:%=$(BUILD)/obj/lgfx/%.o)
UTIL_C := $(notdir $(basename $(wildcard $(M5GFX_SRC)/lgfx/utility/*.c)))
OBJ_UTIL := $(UTIL_C:%=$(BUILD)/obj/lgfx/utility/%.o)
OBJ_GPS := $(BUILD)/obj/TinyGPS++.o

OUT := $(BUILD)/dist
# Bundled into the WebAssembly file system as the SD card's /map folder (OpenStreetMap data, ODbL).
MAPS := $(ROOT)/maps/tromp.rmap $(ROOT)/maps/tromp.rmap.json
EMBED := --embed-file $(ROOT)/maps/tromp.rmap@/map/tromp.rmap --embed-file $(ROOT)/maps/tromp.rmap.json@/map/tromp.rmap.json \
  --embed-file $(ROOT)/demo/data@/data
DATA := $(wildcard $(ROOT)/demo/data/*.csv)
EXPORTS := _demo_init,_demo_pointer,_demo_step,_demo_millis,_demo_frame,_demo_width,_demo_height,_demo_prefs,_demo_set_speed,_demo_theme,_demo_lang,_demo_restart_requested,_demo_firmware,_demo_format,_demo_load_session,_demo_set_settle,_demo_error,_demo_metric,_demo_oar_metric

WEB := index.html demo.js embed.js

all: $(OUT)/openrowcoach_demo.js $(WEB:%=$(OUT)/%)

$(OUT)/openrowcoach_demo.js: $(OBJ_FW) $(OBJ_OWN) $(OBJ_LGFX) $(OBJ_UTIL) $(OBJ_GPS) $(MAPS) $(DATA)
	@mkdir -p $(OUT)
	$(CXX) -fexceptions -O2 $(filter %.o,$^) $(EMBED) -o $@ -sMODULARIZE=1 -sEXPORT_NAME=createDemo -sENVIRONMENT=web,node \
	  -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB -sSTACK_SIZE=2MB \
	  -sEXPORTED_FUNCTIONS=$(EXPORTS),_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,ccall,cwrap,UTF8ToString,stringToNewUTF8

$(WEB:%=$(OUT)/%): $(OUT)/%: web/%
	@mkdir -p $(OUT)
	cp $< $@

$(BUILD)/obj/src/%.o: $(ROOT)/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# map_data.cpp reads /map/*.rmap through SD_MMC; demo/mapfs/SD_MMC.h serves the bundled files read-only.
$(BUILD)/obj/src/map_data.o: CXXFLAGS := -I$(ROOT)/demo/mapfs $(CXXFLAGS)

$(BUILD)/obj/demo/%.o: $(ROOT)/demo/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/obj/lgfx/%.o: $(M5GFX_SRC)/lgfx/v1/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/obj/lgfx/utility/%.o: $(M5GFX_SRC)/lgfx/utility/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/TinyGPS++.o: CXXFLAGS += -DARDUINO=1
$(BUILD)/obj/TinyGPS++.o: $(TINYGPS_SRC)/TinyGPS++.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# The libraries are pinned so a PR build and a release build use the same copies, whatever their upstream does
# next. The firmware's platformio.ini does not pin them, so move these with it when it matters. Override a
# *_REF to try another commit.
M5GFX_REF ?= 7b6f7d104c910a924e679af249334c17f8d132c3
M5UNIFIED_REF ?= 9aac9ffe76ad186583d9a155dc45bb98e551976c
TINYGPS_REF ?= 0a205759da22a1c54c5f5285480fe6132592a4e2

# fetch_pinned DIR URL REF: leaves DIR checked out at exactly REF (re-run safe).
define fetch_pinned
	@if [ "$$(git -C $(1) rev-parse HEAD 2>/dev/null)" != "$(3)" ]; then \
	  rm -rf $(1) && mkdir -p $(1) && git -C $(1) init -q && \
	  git -C $(1) fetch -q --depth 1 $(2) $(3) && git -C $(1) checkout -q FETCH_HEAD; fi
	@echo "$(1) at $$(git -C $(1) rev-parse HEAD)"
endef

deps:
	mkdir -p $(DEPS)
	$(call fetch_pinned,$(DEPS)/M5GFX,https://github.com/M5Stack/M5GFX,$(M5GFX_REF))
	$(call fetch_pinned,$(DEPS)/M5Unified,https://github.com/M5Stack/M5Unified,$(M5UNIFIED_REF))
	$(call fetch_pinned,$(DEPS)/TinyGPSPlus,https://github.com/mikalhart/TinyGPSPlus,$(TINYGPS_REF))

test: all
	$(NODE) smoke.mjs $(OUT)/openrowcoach_demo.js
	$(NODE) embed_test.mjs
	$(NODE) replay_check.mjs $(OUT)/openrowcoach_demo.js

serve: all
	cd $(OUT) && python3 -m http.server 8000

clean:
	rm -rf $(BUILD)/obj $(BUILD)/dist

.PHONY: all deps test serve clean
