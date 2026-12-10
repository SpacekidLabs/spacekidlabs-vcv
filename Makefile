RACK_DIR ?= ../Rack-SDK

# Same float maths as the Rust engines (no fused multiply-add), so the ports match them exactly.
FLAGS += -ffp-contract=off

SOURCES += $(wildcard src/*.cpp)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*) THIRD_PARTY.md

include $(RACK_DIR)/plugin.mk

# Rack builds with -funsafe-math-optimizations; GENDY's chaotic walks drift from the plugin's with it.
build/src/GendyModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
