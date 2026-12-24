# ******************************************************************************
# * Filename:    Makefile.runepkg
# * Author:      Christopher Michael Michko <michkochris@gmail.com> & Gemini AI
# * Description: Standalone & In-Tree Build System for runepkg + runas
# *              Step 1: Layer 0 arch-utils (libarchutils.a)
# *              Step 2: Tier 1 Pure ANSI C89 runepkg core
# *              Step 3: Tier 2 C++20 FFI extensions & companion runas
# *
# * Copyright (c) 2026 runepkg (Runar Linux) All rights reserved.
# * GPLv3
# ******************************************************************************/

TOOLCHAIN ?= auto

ifeq ($(TOOLCHAIN),auto)
  ifneq ($(shell command -v clang 2>/dev/null),)
    EFFECTIVE_TOOLCHAIN := clang
  else
    EFFECTIVE_TOOLCHAIN := gcc
  endif
else
  EFFECTIVE_TOOLCHAIN := $(TOOLCHAIN)
endif

ifeq ($(EFFECTIVE_TOOLCHAIN),clang)
  CC  ?= clang
  CXX ?= clang++
  AR  = llvm-ar
else
  CC  ?= gcc
  CXX ?= g++
  AR  = llvm-ar
endif

PREFIX  ?= /usr/local
DESTDIR ?=
ETCDIR  ?= /etc
V       ?= 0

# Auto-detect isolated layer0/ directory (exported standalone repo) or flat in-tree layout
LAYER0_DIR := $(if $(wildcard layer0/utility_config.c),layer0,.)

OPT_FLAGS ?= -O2 -DNDEBUG
INC_FLAGS  = -I. -I$(LAYER0_DIR)
C89_FLAGS  = -std=c89 -Wall -Wextra $(OPT_FLAGS) $(INC_FLAGS) -D_GNU_SOURCE -D_XOPEN_SOURCE=700
CXX_FLAGS  = -std=c++20 -Wall -Wextra $(OPT_FLAGS) $(INC_FLAGS) -D_GNU_SOURCE
LDFLAGS    = -pthread

# --- Color Definitions ---
ESC    := $(shell printf '\033')
BOLD   := $(ESC)[1m
RESET  := $(ESC)[0m
RED    := $(ESC)[1;31m
GREEN  := $(ESC)[1;32m
YELLOW := $(ESC)[1;33m
BLUE   := $(ESC)[1;34m
CYAN   := $(ESC)[1;36m
PURPLE := $(ESC)[1;35m

# --- Output Control ---
Q = $(if $(filter 1,$(V)),,@)
E = $(if $(filter 1,$(V)),@true,@echo)

# ------------------------------------------------------------------------------
# LAYER 0: Pure ANSI C89 arch-utils Foundation (zero external dependencies)
# ------------------------------------------------------------------------------
LAYER0_CORE_NAMES = \
	utility_config.c \
	utility_state.c \
	utility_stream.c \
	utility_http_fsm.c \
	utility_net.c \
	utility_h2.c \
	utility_h3.c \
	utility_cpio.c \
	utility_tri_pkg.c \
	utility_tri_pkg_deb.c \
	utility_tri_pkg_rpm.c \
	utility_tri_pkg_alpm.c \
	utility_digestion.c \
	utility_defensive.c \
	utility_host.c \
	utility_antimatter.c \
	utility_deflate.c \
	utility_xz.c \
	utility_zstd.c \
	utility_truematter.c \
	utility_rawmatter.c \
	utility_neomatter.c \
	utility_voidmatter.c \
	utility_mirrormatter.c \
	utility_spinmatter.c \
	utility_darkmatter.c \
	utility_fluxmatter.c \
	utility_oddmatter.c \
	utility_submatter.c \
	utility_exomatter.c \
	utility_nullmatter.c \
	utility_tls13.c

# Extended Layer 0 utility modules used by runepkg (isolated inside $(LAYER0_DIR))
LAYER0_SUPPORT_NAMES = \
	utility_utilities.c \
	utility_exec.c \
	utility_hashtable.c \
	utility_package.c \
	utility_tri_pkg_dep.c \
	utility_psychic.c \
	utility_redmatter.c \
	utility_protomatter.c \
	utility_graymatter.c

LAYER0_OBJS          = $(LAYER0_CORE_NAMES:.c=.l0.o)
LAYER0_SUP_T1_OBJS   = $(LAYER0_SUPPORT_NAMES:.c=.l0t1.o)
LAYER0_SUP_T2_OBJS   = $(LAYER0_SUPPORT_NAMES:.c=.l0t2.o)

# ------------------------------------------------------------------------------
# TIER 1: Domain-Pure ANSI C89 runepkg Core (ZERO omni_* files)
# ------------------------------------------------------------------------------
RUNEPKG_C_SOURCES = \
	runepkg_cli.c \
	runepkg_config.c \
	runepkg_storage.c \
	runepkg_state.c \
	runepkg_completion.c \
	runepkg_handle.c \
	runepkg_install.c \
	runepkg_crypto.c \
	runepkg_host.c

RUNEPKG_T1_OBJS = $(RUNEPKG_C_SOURCES:.c=.t1.o)
RUNEPKG_T2_OBJS = $(RUNEPKG_C_SOURCES:.c=.t2.o)

# ------------------------------------------------------------------------------
# TIER 2: Optional C++20 FFI Extensions & Companion `runas`
# ------------------------------------------------------------------------------
TIER2_CXX_SOURCES = \
	runepkg_ext_utility.cc \
	runepkg_ext_security.cc \
	runepkg_ext_guard.cc \
	runepkg_ext_multiarch.cc \
	runepkg_ext_building.cc \
	runepkg_ext_resolver.cc \
	runepkg_ext_network.cc

TIER2_CXX_OBJS = $(TIER2_CXX_SOURCES:.cc=.t2.o)

RUNAS_CXX_SOURCES = runas_main.cc
RUNAS_CXX_OBJS    = $(RUNAS_CXX_SOURCES:.cc=.t2.o)
RUNAS_C_OBJS      = $(filter-out runepkg_cli.t2.o,$(RUNEPKG_T2_OBJS)) $(LAYER0_SUP_T2_OBJS)

.DEFAULT_GOAL := build
.PHONY: build all runepkg runepkg-ext runas musl-all static-musl clean clean-all install install-runas layer0 build-banner-core build-banner-ext

# ------------------------------------------------------------------------------
# LAYER 0 FOUNDATION ARCHIVE (libarchutils.a)
# ------------------------------------------------------------------------------
%.l0.o: $(LAYER0_DIR)/%.c
	$(E) "  $(CYAN)[layer0]$(RESET)  Compiling arch-utils: $(notdir $<)"
	$(Q)$(CC) $(C89_FLAGS) -D_POSIX_C_SOURCE=200809L -c $< -o $@

libarchutils.a: $(LAYER0_OBJS)
	$(E) "  $(CYAN)[archive]$(RESET) Creating Layer 0 Archive: $@"
	$(Q)$(AR) rcs $@ $(LAYER0_OBJS)

layer0: libarchutils.a

%.l0t1.o: $(LAYER0_DIR)/%.c
	$(E) "  $(CYAN)[layer0]$(RESET)  Compiling arch-utils support (C89): $(notdir $<)"
	$(Q)$(CC) $(C89_FLAGS) -DRUNEPKG_STANDALONE_BUILD -c $< -o $@

%.l0t2.o: $(LAYER0_DIR)/%.c
	$(E) "  $(CYAN)[layer0]$(RESET)  Compiling arch-utils support (FFI): $(notdir $<)"
	$(Q)$(CC) $(C89_FLAGS) -DRUNEPKG_STANDALONE_BUILD -DRUNEPKG_EXTENDED_FFI -DENABLE_CPP_FFI -c $< -o $@

# ------------------------------------------------------------------------------
# TIER 1: Core C Minimal (`make runepkg`)
# ------------------------------------------------------------------------------
build-banner-core:
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "$(BOLD)$(CYAN)  Unearthing Runes: Compiling runepkg v1.0.4$(RESET)"
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "  Toolchain:  $(CYAN)$(EFFECTIVE_TOOLCHAIN) ($(CC))$(RESET) | Layer 0: $(LAYER0_DIR)"
	@echo "  Build Mode: $(BLUE)Tier 1 Core (Pure ANSI C89)$(RESET)"
	@echo ""

%.t1.o: %.c
	$(E) "  $(BLUE)[forge]$(RESET)   Compiling C Rune: $<"
	$(Q)$(CC) $(C89_FLAGS) -DRUNEPKG_STANDALONE_BUILD -c $< -o $@

runepkg: build-banner-core libarchutils.a $(LAYER0_SUP_T1_OBJS) $(RUNEPKG_T1_OBJS)
	$(E) "  $(GREEN)[link]$(RESET)    Linking binary: runepkg"
	$(Q)$(CC) $(C89_FLAGS) $(RUNEPKG_T1_OBJS) $(LAYER0_SUP_T1_OBJS) libarchutils.a -o runepkg $(LDFLAGS)
	@echo "$(BOLD)$(GREEN)⚡ runepkg Tier 1 core build complete: runepkg$(RESET)"

# ------------------------------------------------------------------------------
# TIER 2: Enhanced C++20 FFI Engine & Companion `runas` (`make` / `make all`)
# ------------------------------------------------------------------------------
build-banner-ext:
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "$(BOLD)$(CYAN)  Unearthing Runes: Compiling runepkg v1.0.4$(RESET)"
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "  Toolchain:  $(CYAN)$(EFFECTIVE_TOOLCHAIN) ($(CC) / $(CXX))$(RESET) | Layer 0: $(LAYER0_DIR)"
	@echo "  Build Mode: $(PURPLE)Tier 2 Extended (C++20 FFI + runas)$(RESET)"
	@echo ""

%.t2.o: %.c
	$(E) "  $(BLUE)[forge]$(RESET)   Compiling C Rune: $<"
	$(Q)$(CC) $(C89_FLAGS) -DRUNEPKG_STANDALONE_BUILD -DRUNEPKG_EXTENDED_FFI -DENABLE_CPP_FFI -c $< -o $@

%.t2.o: %.cc
	$(E) "  $(PURPLE)[ritual]$(RESET)  Compiling C++ Rune: $<"
	$(Q)$(CXX) $(CXX_FLAGS) -DRUNEPKG_EXTENDED_FFI -DENABLE_CPP_FFI -c $< -o $@

runepkg-ext: libarchutils.a $(LAYER0_SUP_T2_OBJS) $(RUNEPKG_T2_OBJS) $(TIER2_CXX_OBJS)
	$(E) "  $(GREEN)[link]$(RESET)    Linking binary: runepkg"
	$(Q)$(CXX) $(CXX_FLAGS) $(RUNEPKG_T2_OBJS) $(LAYER0_SUP_T2_OBJS) $(TIER2_CXX_OBJS) libarchutils.a -o runepkg $(LDFLAGS)

runas: libarchutils.a $(RUNAS_C_OBJS) $(TIER2_CXX_OBJS) $(RUNAS_CXX_OBJS)
	$(E) "  $(GREEN)[link]$(RESET)    Linking binary: runas"
	$(Q)$(CXX) $(CXX_FLAGS) $(RUNAS_C_OBJS) $(TIER2_CXX_OBJS) $(RUNAS_CXX_OBJS) libarchutils.a -o runas $(LDFLAGS)

all: build-banner-ext runepkg-ext runas
	@echo "$(BOLD)$(GREEN)⚡ runepkg suite build complete: runepkg runas$(RESET)"

build: all

# ------------------------------------------------------------------------------
# INDESTRUCTIBLE STATIC MUSL BUILD (`make musl-all` / `make static-musl`)
# ------------------------------------------------------------------------------
musl-all:
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "$(BOLD)$(CYAN)   runepkg: The Grand Ritual of the Static Binary      $(RESET)"
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@if command -v musl-gcc >/dev/null 2>&1; then \
		$(MAKE) clean >/dev/null && \
		$(MAKE) CC="musl-gcc" C89_FLAGS="$(C89_FLAGS)" libarchutils.a && \
		$(MAKE) CC="musl-gcc" CXX="$(CXX)" C89_FLAGS="$(C89_FLAGS)" CXX_FLAGS="$(CXX_FLAGS)" LDFLAGS="-static -pthread" all; \
		echo "$(BOLD)$(GREEN)✅ The Grand Ritual is Complete: runepkg runas$(RESET)"; \
	else \
		echo "$(YELLOW)Warning: musl-gcc not found; attempting static build with host toolchain...$(RESET)"; \
		$(MAKE) clean >/dev/null && \
		$(MAKE) LDFLAGS="-static -pthread" all; \
	fi

static-musl: musl-all

# ------------------------------------------------------------------------------
# CLEANUP & INSTALLATION
# ------------------------------------------------------------------------------
clean:
	@echo "$(YELLOW)Cleaning up build artifacts and unearthed runes...$(RESET)"
	$(Q)rm -f *.o *.l0.o *.l0t1.o *.l0t2.o *.t1.o *.t2.o libarchutils.a runepkg runas *.exe
	@echo "$(GREEN)🧹 Clean complete. The forge is reset.$(RESET)"

clean-all: clean
	@echo "$(RED)Deep cleaning all intermediates and staging directories...$(RESET)"
	$(Q)rm -rf _install build_qemu *.log *.profdata

install: all
	@echo "$(CYAN)Installing runepkg & runas to $(DESTDIR)$(PREFIX)/bin...$(RESET)"
	$(Q)mkdir -p $(DESTDIR)$(PREFIX)/bin
	$(Q)cp -f runepkg $(DESTDIR)$(PREFIX)/bin/runepkg
	$(Q)chmod 755 $(DESTDIR)$(PREFIX)/bin/runepkg
	$(Q)if [ -f runas ]; then \
		cp -f runas $(DESTDIR)$(PREFIX)/bin/runas; \
		chmod 755 $(DESTDIR)$(PREFIX)/bin/runas; \
	fi
	@echo "$(GREEN)🧙 runepkg installation complete!$(RESET)"

install-runas: runas
	@echo "$(CYAN)Installing runas to $(DESTDIR)$(PREFIX)/bin...$(RESET)"
	$(Q)mkdir -p $(DESTDIR)$(PREFIX)/bin
	$(Q)cp -f runas $(DESTDIR)$(PREFIX)/bin/runas
	$(Q)chmod 755 $(DESTDIR)$(PREFIX)/bin/runas
	@echo "$(GREEN)🧙 runas installation complete!$(RESET)"
