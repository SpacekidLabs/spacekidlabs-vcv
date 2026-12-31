RACK_DIR ?= ../Rack-SDK

# Same float maths as the Rust engines (no fused multiply-add), so the ports match them exactly.
FLAGS += -ffp-contract=off

SOURCES += $(wildcard src/*.cpp)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*) THIRD_PARTY.md

include $(RACK_DIR)/plugin.mk

# Rack builds with -funsafe-math-optimizations; GENDY's chaotic walks drift from the plugin's with it.
build/src/GendyModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
# ODD DIODE is checked sample for sample against the plugin's Rust engine.
build/src/OddDiodeModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
build/src/AliasFilterModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
# WEIRD FUZZ is checked sample for sample against the plugin's Rust engine (tests/README.md).
build/src/WeirdFuzzModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
# RASTER is checked bit for bit against the plugin's Rust engine (tests/README.md).
build/src/RasterModule.cpp.o: FLAGS += -fno-unsafe-math-optimizations
