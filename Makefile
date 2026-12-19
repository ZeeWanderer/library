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
BUILD_DIR := $(CURDIR)/build/$(PRESET)
# An explicit prefix stages launchers without touching the user's menu.
DATA_DIR := $(if $(PREFIX),$(PREFIX)/share,$(or $(XDG_DATA_HOME),$(HOME)/.local/share))
APPLICATIONS := $(DESTDIR)$(DATA_DIR)/applications
JOBS ?= $(or $(CMAKE_BUILD_PARALLEL_LEVEL),6)
export VCPKG_DISABLE_METRICS := 1

# Scope compiler scratch and package caches to build commands. In particular
# make run must give the application the same environment as a KDE launch.
build release debug configure test install icons: export TMPDIR := $(BUILD_DIR)/tmp
build release debug configure test install icons: export XDG_CACHE_HOME := $(CURDIR)/build/cache
build release debug configure test install icons: export CCACHE_DIR := $(CURDIR)/build/cache/ccache

.PHONY: build release debug configure test run desktop install icons help
configure:
	@mkdir -p "$(TMPDIR)" "$(XDG_CACHE_HOME)"
	@bash tools/configure-linux "$(PRESET)" "$(BUILD_DIR)"

# Cross-config builds duplicate C++ module map outputs in CMake 4.5.1.
# Select each configuration in turn so shared Qt generators never race.
build: configs := Release Debug
release: configs := Release
debug: configs := Debug
# Build tests in the same Ninja invocation as their module providers. With
# a separate test build we observed a link before its importer recompiled.
test: release_target := all
build release debug: configure
	@for config in $(configs); do \
		target=library; \
		if [[ $$config == Release ]]; then target=$(or $(release_target),library); fi; \
		cmake --build --preset "$(PRESET)" --config "$$config" --parallel "$(JOBS)" --target "$$target" || exit $$?; \
	done
	@bash tools/publish-linux "$(BUILD_DIR)/bin" $(if $(filter Release,$(configs)),library-render library) $(if $(filter Debug,$(configs)),library-renderd libraryd)

test: build
	QT_QPA_PLATFORM=wayland ctest --preset "$(PRESET)" -C Release --output-on-failure

run: release
	QT_QPA_PLATFORM=wayland "$(CURDIR)/bin/library"

icons: configure
	cmake --build --preset "$(PRESET)" --config Release --parallel "$(JOBS)" --target icons

# The executables and icons stay in the checkout. Both names register it once.
desktop: install
install: release
	install -DCm644 -t "$(APPLICATIONS)" "$(BUILD_DIR)/src/library.desktop" \
		"$(BUILD_DIR)/src/library-reader.desktop"
	@if [[ -z "$(DESTDIR)$(PREFIX)" ]] && command -v update-desktop-database >/dev/null; then \
		update-desktop-database "$(APPLICATIONS)"; \
	fi

help:
	@printf '%s\n' 'make [build|release|debug|test|run|desktop|install|icons]' \
	  'build publishes the app, reader launcher and rendering workers in bin/. release and debug select a configuration.' \
	  'run starts Library. install (alias desktop) registers the two checkout launchers in $(APPLICATIONS).' \
	  'icons regenerates the checked-in shelf icons from the wood scans.' \
	  'Use CMake 3.28+, Ninja 1.11+, Clang with clang-scan-deps and a bootstrapped VCPKG_ROOT.' \
	  'Linux x86-64 fetches the Qt kit pinned in linux/qt.lock using curl. Set QT_ROOT_DIR to supply your own.' \
	  'Override CC and CXX together.' \
	  'Options: PRESET=$(PRESET) JOBS=$(JOBS) PREFIX=$(PREFIX) DESTDIR= FORCE_CONFIGURE=1'
