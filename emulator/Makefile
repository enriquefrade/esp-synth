# Builds the host emulator: the real firmware sketch + host shims + U8g2's portable C core.
#   make -C emulator          build emulator/build/synth_emu
#   make -C emulator test     build, then run the headless test scenarios
#   make -C emulator run      build, then start the browser bridge on :8080

ROOT     := $(abspath ..)
FW       := $(ROOT)/firmware/synth
BUILD    := build
# U8g2 is installed by `arduino-cli lib install U8g2`. Override with U8G2=/path/to/U8g2/src
U8G2     ?= $(HOME)/Documents/Arduino/libraries/U8g2/src

CXX      ?= c++
CC       ?= cc
# No -DARDUINO: U8g2's Arduino-only parts stay out and its C++ class becomes host-portable.
CPPFLAGS := -Ishim -Isrc -I$(FW) -I$(U8G2) -I$(U8G2)/clib -DU8X8_NO_HW_SPI -DU8X8_NO_HW_I2C
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra
CFLAGS   ?= -O2 -g
LDLIBS   := -lpthread

FW_SRCS   := $(FW)/engine.cpp $(FW)/fx.cpp $(FW)/notes.cpp $(FW)/cmd.cpp $(FW)/controls.cpp $(FW)/display.cpp
EMU_SRCS  := src/emu_main.cpp src/emu_hw.cpp src/host_display.cpp src/host_audio.cpp
U8G2_SRCS := $(wildcard $(U8G2)/clib/*.c)

FW_OBJS   := $(patsubst $(FW)/%.cpp,$(BUILD)/fw/%.o,$(FW_SRCS))
EMU_OBJS  := $(patsubst src/%.cpp,$(BUILD)/emu/%.o,$(EMU_SRCS))
U8G2_OBJS := $(patsubst $(U8G2)/clib/%.c,$(BUILD)/u8g2/%.o,$(U8G2_SRCS))

BIN := $(BUILD)/synth_emu

.PHONY: all test run clean check-u8g2

all: check-u8g2 $(BIN)

check-u8g2:
	@test -f $(U8G2)/U8g2lib.h || { echo "U8g2 not found at $(U8G2). Run 'arduino-cli lib install U8g2' or pass U8G2=/path/to/U8g2/src"; exit 1; }

$(BIN): $(FW_OBJS) $(EMU_OBJS) $(U8G2_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

# emu_main.cpp includes synth.ino, so it depends on every sketch header too.
$(BUILD)/emu/emu_main.o: $(FW)/synth.ino $(wildcard $(FW)/*.h)

$(BUILD)/fw/%.o: $(FW)/%.cpp $(wildcard $(FW)/*.h) $(wildcard shim/*.h shim/*/*.h)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/emu/%.o: src/%.cpp $(wildcard src/*.h) $(wildcard shim/*.h shim/*/*.h)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/u8g2/%.o: $(U8G2)/clib/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(U8G2)/clib -c $< -o $@

test: all
	python3 run_tests.py --bin $(BIN)

run: all
	python3 server.py --bin $(BIN)

clean:
	rm -rf $(BUILD)
