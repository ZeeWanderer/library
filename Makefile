SHELL := /bin/bash
.DEFAULT_GOAL := build

# Ninja can re-run CMake (and vcpkg) during a build. Keep the same compiler
# environment there as in the explicit configure step.
ifeq ($(origin CC),default)
CC := clang
endif
ifeq ($(origin CXX),default)
CXX := clang++
endif
export CC CXX

# The local preset is optional. A supplied Qt kit selects the shared preset.
PRESET ?= $(if $(QT_ROOT_DIR),linux,$(if $(shell grep -l '"local"' CMakeUserPresets.json 2>/dev/null),local,linux))
BUILD_DIR := $(CURDIR)/research/build/$(PRESET)
PREFIX ?= $(HOME)/.local
XDG_DATA_HOME ?= $(HOME)/.local/share
JOBS ?= $(or $(CMAKE_BUILD_PARALLEL_LEVEL),6)
export TMPDIR := $(CURDIR)/research/tmp
export XDG_CACHE_HOME := $(CURDIR)/research/cache
export VCPKG_DISABLE_METRICS := 1
export CCACHE_DIR := $(XDG_CACHE_HOME)/ccache

.PHONY: build release debug configure test run desktop install help
configure:
	@mkdir -p "$(TMPDIR)" "$(XDG_CACHE_HOME)"
	@bash tools/configure-linux "$(PRESET)" "$(BUILD_DIR)"

# One Ninja invocation schedules shared Qt generators only once.
build: outputs := Release/library Debug/libraryd
release: outputs := Release/library
debug: outputs := Debug/libraryd
build release debug: configure
	cmake --build --preset "$(PRESET)" --parallel "$(JOBS)" --target $(outputs)
	@mkdir -p bin
	@set -e; for output in $(outputs); do \
		link="bin/$${output##*/}"; \
		if [[ -e "$$link" && ! -L "$$link" ]]; then echo "Refusing to replace $$link" >&2; exit 1; fi; \
		[[ "$$link" -ef "$(BUILD_DIR)/$$output" ]] || ln -sfnT "../research/build/$(PRESET)/$$output" "$$link"; \
	done

test: build
	cmake --build --preset "$(PRESET)" --config Release --parallel "$(JOBS)"
	QT_QPA_PLATFORM=wayland ctest --preset "$(PRESET)" -C Release --output-on-failure

run: release
	QT_QPA_PLATFORM=wayland "$(CURDIR)/bin/library"

# Point KDE at the checkout. Subsequent builds update the same executable.
desktop: release
	install -Dm644 "$(BUILD_DIR)/src/dev/library.desktop" "$(XDG_DATA_HOME)/applications/library.desktop"

install: release
	cmake --install "$(BUILD_DIR)" --config Release --prefix "$(PREFIX)"

help:
	@printf '%s\n' 'make [build|release|debug|test|run|desktop|install]' \
	  'build produces bin/library and bin/libraryd. release and debug build them individually.' \
	  'run and desktop use bin/library. install deploys Release with a private Qt runtime.' \
	  'Use CMake 3.28+, Ninja 1.11+, Clang with clang-scan-deps, and Qt 6.12.1.' \
	  'Use QT_ROOT_DIR and VCPKG_ROOT or the local CMake preset. Override CC and CXX together.' \
	  'Options: PRESET=$(PRESET) JOBS=$(JOBS) PREFIX=$(PREFIX) DESTDIR= FORCE_CONFIGURE=1'
