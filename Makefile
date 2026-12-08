RACK_DIR ?= ../Rack-SDK

FLAGS += -ffp-contract=off

SOURCES += $(wildcard src/*.cpp)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*) THIRD_PARTY.md

include $(RACK_DIR)/plugin.mk
