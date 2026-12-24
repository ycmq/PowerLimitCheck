CXX_HOST ?= g++
CXX_WIN  ?= x86_64-w64-mingw32-g++
WINDRES  ?= x86_64-w64-mingw32-windres
PYTHON   ?= python3

CXXFLAGS_COMMON := -std=c++20 -O2 -Wall -Wextra -Werror
CXXFLAGS_WIN    := $(CXXFLAGS_COMMON) -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -mwindows
LDFLAGS_WIN     := -static -static-libgcc -static-libstdc++ \
                   -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -ladvapi32 \
                   -lole32 -loleaut32 -lwbemuuid -lpowrprof -lpdh

CORE_SRCS := \
	src/core/decoders.cpp \
	src/core/analyzer.cpp \
	src/core/report_format.cpp

WIN_SRCS := \
	src/win/wmi_helper.cpp \
	src/win/system_info.cpp \
	src/win/win_power.cpp \
	src/win/pdh_counters.cpp \
	src/win/event_log.cpp \
	src/win/nvml_probe.cpp \
	src/win/asus_probe.cpp \
	src/win/lenovo_probe.cpp \
	src/win/load_probe.cpp \
	src/win/power_apply.cpp \
	src/win/scanner.cpp \
	src/win/gui_window.cpp \
	src/win/main.cpp

BUILD_DIR := build
ICON_FILE := res/app.ico
RES_OBJ   := $(BUILD_DIR)/resources.o
WIN_EXE   := $(BUILD_DIR)/PowerLimitCheck.exe
TEST_BIN  := $(BUILD_DIR)/test_core

.PHONY: all test windows clean

all: test windows

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(ICON_FILE): scripts/gen_icon.py
	$(PYTHON) scripts/gen_icon.py

$(RES_OBJ): res/resources.rc res/app.manifest $(ICON_FILE) | $(BUILD_DIR)
	$(WINDRES) -I res res/resources.rc -O coff -o $(RES_OBJ)

$(TEST_BIN): $(CORE_SRCS) tests/test_core.cpp | $(BUILD_DIR)
	$(CXX_HOST) $(CXXFLAGS_COMMON) $(CORE_SRCS) tests/test_core.cpp -o $(TEST_BIN)

test: $(TEST_BIN)
	./$(TEST_BIN)

windows: $(WIN_EXE)

$(WIN_EXE): $(CORE_SRCS) $(WIN_SRCS) $(RES_OBJ) | $(BUILD_DIR)
	$(CXX_WIN) $(CXXFLAGS_WIN) $(CORE_SRCS) $(WIN_SRCS) $(RES_OBJ) -o $(WIN_EXE) $(LDFLAGS_WIN)

clean:
	rm -rf $(BUILD_DIR)
