# Compiles the shared C++ sources and the macOS sources. Use build.sh.
#
#   CONFIG=Release|Debug   DEV=0|1 (self-tests)   CORE=1 (no desktop UI)

CONFIG ?= Release
DEV ?= 0
CORE ?= 0
TARGET ?= arm64-apple-macos14.0

variant := $(CONFIG)$(if $(filter 1,$(DEV)),-dev)$(if $(filter 1,$(CORE)),-core)
out := build/mac/$(variant)
sdk := $(shell xcrun --sdk macosx --show-sdk-path)
# The SwiftUI macros of the macOS 27 SDK need Xcode. The Command Line Tools also
# contain a macOS 26 SDK, which has the same views without macros.
swiftsdk ?= $(or $(if $(findstring /CommandLineTools,$(sdk)),$(lastword $(sort $(wildcard $(dir $(sdk))MacOSX26*.sdk)))),$(sdk))

# WinMain, PlatformWindows, SharedFoldersWindows and BlenderInstaller are the Windows counterparts of
# the files in mac/.
shared := $(filter-out src/WinMain.cpp src/PlatformWindows.cpp src/SharedFoldersWindows.cpp src/BlenderInstaller.cpp,$(wildcard src/*.cpp))
native := $(if $(filter 1,$(CORE)),mac/Main.mm mac/PlatformMac.mm mac/SharedFoldersMac.mm mac/LocalFiles.mm mac/SelfTest.mm mac/BlenderInstallerMac.mm,$(wildcard mac/*.mm))
swift := $(if $(filter 1,$(CORE)),,$(wildcard mac/app/*.swift))

objects := $(shared:%.cpp=$(out)/%.o) $(native:%.mm=$(out)/%.o)

flags := -target $(TARGET) -isysroot $(sdk) -std=c++20 -fobjc-arc -Isrc -Ithird_party \
    -Wall -Wextra -Wpedantic -Wno-gnu-conditional-omitted-operand -MMD -MP
ifeq ($(CONFIG),Release)
flags += -Os -DNDEBUG -ffunction-sections -fdata-sections
swiftflags := -O -whole-module-optimization
else
flags += -O0 -g
swiftflags := -Onone -g
endif
ifeq ($(DEV),1)
flags += -DRM_DEV_TOOLS
swiftflags += -D RM_DEV_TOOLS
endif
ifeq ($(CORE),1)
flags += -DRM_CORE_ONLY
endif

frameworks := AppKit CommonCrypto CoreGraphics Foundation IOKit Metal NetFS QuartzCore Security \
    ServiceManagement SystemConfiguration UniformTypeIdentifiers
frameworks := $(filter-out CommonCrypto,$(frameworks))
# docs/CLI.md is the text of "RenderMesh -help".
manual := ../docs/CLI.md
link := -target $(TARGET) -isysroot $(sdk) -Wl,-dead_strip -Wl,-sectcreate,__TEXT,__manual,$(manual) $(frameworks:%=-framework %)

program := $(out)/RenderMesh

all: $(program)

$(out)/%.o: %.cpp mac/Makefile
	@mkdir -p $(@D)
	@echo "  $<"
	@clang++ $(flags) -c $< -o $@

$(out)/%.o: %.mm mac/Makefile
	@mkdir -p $(@D)
	@echo "  $<"
	@clang++ $(flags) -c $< -o $@

ifneq ($(swift),)
objects += $(out)/app.o
$(out)/app.o: $(swift) mac/Bridge.h mac/Makefile
	@mkdir -p $(@D)
	@echo "  mac/app/*.swift"
	@swiftc -target $(TARGET) -sdk $(swiftsdk) -swift-version 5 $(swiftflags) -parse-as-library \
	    -module-name RenderMeshApp -import-objc-header mac/Bridge.h \
	    -whole-module-optimization -emit-object -o $@ $(swift)
link += -L$(sdk)/usr/lib/swift -Wl,-rpath,/usr/lib/swift
endif

$(program): $(objects) $(manual)
	@clang++ $(link) $(objects) -o $@
	@echo "  -> native/$@"

-include $(filter %.d,$(objects:.o=.d))

.PHONY: all
