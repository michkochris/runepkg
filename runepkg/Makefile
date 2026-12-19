# ******************************************************************************
# * Filename:    Makefile
# * Author:      <michkochris@gmail.com>
# * Date:        started 12-31-2024
# * Description: runepkg manages linux .deb pkg's for Runar Linux
# *
# * Copyright (c) 2026 runepkg (Runar Linux) All rights reserved.
# * GPLV3
# ******************************************************************************/
# Makefile for runepkg with consolidated configuration system.

# --- User Overrides ---
CC       ?= gcc
CXX      ?= g++
V        ?= 0
MUSL     ?= 0
WITH_CPP ?= auto

# --- Installation Variables ---
DESTDIR       ?=
PREFIX        ?= /usr
ETCDIR        ?= /etc
TERMUX_PREFIX ?= /data/data/com.termux/files/usr

# --- Power User Shortcut: MUSL ---
ifeq ($(MUSL),1)
  FORGE_BIN := $(CURDIR)/forge_musl/toolchain/bin
  ifneq ($(wildcard $(FORGE_BIN)/x86_64-linux-musl-gcc),)
    CC  := $(FORGE_BIN)/x86_64-linux-musl-gcc
    CXX := $(FORGE_BIN)/x86_64-linux-musl-g++
    ifneq ($(wildcard $(CURDIR)/forge_musl/deps/include),)
      override CFLAGS   += -I$(CURDIR)/forge_musl/deps/include
      override CXXFLAGS += -I$(CURDIR)/forge_musl/deps/include
      LDFLAGS           += -L$(CURDIR)/forge_musl/deps/lib
    endif
  else
    CC  := musl-gcc
    CXX := $(shell if command -v musl-g++ >/dev/null 2>&1; then echo musl-g++; else echo musl-gcc; fi)
  endif
  BASE_CFLAGS   += -fno-stack-protector -U_FORTIFY_SOURCE
  BASE_CXXFLAGS += -fno-stack-protector -U_FORTIFY_SOURCE
endif

# --- Strict Flags and Security Hardening ---
BASE_CFLAGS   += -Wall -Wextra -Wpedantic -Werror -Wshadow -Wformat=2 -Wundef \
                 -std=c89 -D_GNU_SOURCE -D_XOPEN_SOURCE=700 -DRUNEPKG_STANDALONE_BUILD -g -O2 \
                 -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE -MMD -MP \
                 -pthread -fdiagnostics-color=always
BASE_CXXFLAGS += -Wall -Wextra -Wpedantic -Werror -Wshadow -Wformat=2 -Wundef \
                 -std=c++17 -D_GNU_SOURCE -DRUNEPKG_STANDALONE_BUILD -g -O2 -D_FORTIFY_SOURCE=2 \
                 -fstack-protector-strong -fPIE -MMD -MP -pthread -fdiagnostics-color=always
BASE_LDFLAGS  += -pthread -pie -Wl,-z,relro,-z,now -Wl,-z,noexecstack

# Append user-provided flags to the base flags
CFLAGS   := $(BASE_CFLAGS) $(CFLAGS)
CXXFLAGS := $(BASE_CXXFLAGS) $(CXXFLAGS)
LDFLAGS  := $(BASE_LDFLAGS) $(LDFLAGS)
LIBS     := $(LIBS)

# --- Build Configuration Logic ---
ifneq (,$(filter all with-all with-cpp,$(MAKECMDGOALS)))
  WITH_CPP := 1
else ifeq ($(MAKECMDGOALS),install)
  ifneq ($(wildcard .config_with_cpp),)
    WITH_CPP := $(shell cat .config_with_cpp)
  endif
else ifneq (,$(filter runepkg,$(MAKECMDGOALS))$(filter 0,$(words $(MAKECMDGOALS))))
  WITH_CPP := 0
endif

# --- Color & Formatting ---
ESC    := $(shell printf '\033')
BOLD   := $(ESC)[1m
RESET  := $(ESC)[0m
RED    := $(ESC)[1;31m
GREEN  := $(ESC)[1;32m
YELLOW := $(ESC)[1;33m
BLUE   := $(ESC)[1;34m
CYAN   := $(ESC)[1;36m
PURPLE := $(ESC)[1;35m

# --- Dependency detection ---
CC_AVAILABLE       := $(shell command -v $(CC) >/dev/null 2>&1 && echo 1 || echo 0)
CXX_AVAILABLE      := $(shell command -v $(CXX) >/dev/null 2>&1 && echo 1 || echo 0)
LIBCURL_AVAILABLE  := $(shell pkg-config --exists libcurl 2>/dev/null && echo 1 || (curl-config --version >/dev/null 2>&1 && echo 1 || echo 0))
ZLIB_AVAILABLE     := $(shell pkg-config --exists zlib 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -lz -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))
LZMA_AVAILABLE     := $(shell pkg-config --exists liblzma 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -llzma -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))
ZSTD_AVAILABLE     := $(shell pkg-config --exists libzstd 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -lzstd -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))
CPP_WRAPPER_EXISTS := $(if $(wildcard runepkg_network.cpp),1,0)

ifeq ($(ZLIB_AVAILABLE),1)
  override CFLAGS   += -DRUNEPKG_HAVE_ZLIB
  override CXXFLAGS += -DRUNEPKG_HAVE_ZLIB
  LIBS              += -lz
endif
ifeq ($(LZMA_AVAILABLE),1)
  override CFLAGS   += -DRUNEPKG_HAVE_LZMA
  override CXXFLAGS += -DRUNEPKG_HAVE_LZMA
  LIBS              += -llzma
endif
ifeq ($(ZSTD_AVAILABLE),1)
  override CFLAGS   += -DRUNEPKG_HAVE_ZSTD
  override CXXFLAGS += -DRUNEPKG_HAVE_ZSTD
  LIBS              += -lzstd
endif

# Resolve 'auto' if still needed
ifeq ($(WITH_CPP),auto)
  ifeq ($(and $(filter 1,$(CXX_AVAILABLE)),$(filter 1,$(LIBCURL_AVAILABLE)),$(filter 1,$(ZLIB_AVAILABLE)),$(filter 1,$(CPP_WRAPPER_EXISTS))),1)
    WITH_CPP = 1
  else
    WITH_CPP = 0
  endif
endif

# --- Validation ---
ifeq ($(CC_AVAILABLE),0)
    $(info $(RED)!! [forge] Error: The Forge is Cold! ($(CC) not found)$(RESET))
    $(error )
endif

ifeq ($(WITH_CPP),1)
  ifneq ($(and $(filter 1,$(CXX_AVAILABLE)),$(filter 1,$(LIBCURL_AVAILABLE)),$(filter 1,$(ZLIB_AVAILABLE))),1)
    $(info $(PURPLE)!! [ritual] Error: Extended dependencies missing.$(RESET))
    $(error )
  endif
endif

# --- STAGING DIRECTORY (_install/) ---
INSTALL_DIR = _install
BIN_DIR     = $(INSTALL_DIR)/bin
LIB_DIR     = $(INSTALL_DIR)/lib
INC_DIR     = $(INSTALL_DIR)/include

TARGET       = runepkg
RUNAS_TARGET = runas

C_SOURCES = runepkg_cli.c runepkg_handle.c omni_config.c utility_utilities.c \
            utility_package.c utility_hashtable.c omni_storage.c utility_defensive.c \
            omni_completion.c runepkg_install.c runepkg_crypto.c \
            runepkg_host.c omni_state.c utility_psychic.c utility_antimatter.c \
            utility_truematter.c utility_darkmatter.c utility_exomatter.c utility_fluxmatter.c \
            utility_rawmatter.c utility_submatter.c utility_oddmatter.c utility_neomatter.c \
            utility_voidmatter.c utility_mirrormatter.c utility_spinmatter.c utility_nullmatter.c \
            utility_redmatter.c utility_protomatter.c utility_graymatter.c utility_digestion.c \
            utility_cpio.c utility_zstd.c \
            utility_tri_pkg.c utility_tri_pkg_dep.c utility_tri_pkg_deb.c \
            utility_tri_pkg_alpm.c utility_tri_pkg_rpm.c \
            omni_beacon.c omni_http_fsm.c omni_stream.c

ifeq ($(WITH_CPP),1)
  override CFLAGS   += -DENABLE_CPP_FFI
  override CXXFLAGS += -DRUNEPKG_BUILD
  LDFLAGS           += $(shell pkg-config --libs libcurl openssl libcrypto 2>/dev/null || echo "-lcurl -lcrypto") $(LIBS)
  CPP_SOURCES        = runepkg_security.cpp runepkg_utility.cpp runepkg_resolver.cpp \
                       runepkg_network.cpp runepkg_guard.cpp runepkg_multiarch.cpp \
                       runepkg_building.cpp runepkg_runas.cpp
  CPP_OBJECTS        = $(CPP_SOURCES:.cpp=.o)
  LINKER             = $(CXX)
  TARGETS_TO_BUILD   = $(BIN_DIR)/$(TARGET) $(BIN_DIR)/$(RUNAS_TARGET)
else
  CPP_SOURCES =
  CPP_OBJECTS =
  LINKER      = $(CC)
  TARGETS_TO_BUILD   = $(BIN_DIR)/$(TARGET)
endif

OBJS = $(C_SOURCES:.c=.o) $(CPP_OBJECTS)
RUNAS_OBJS = runas.o runepkg_multiarch.o runepkg_building.o runepkg_network.o \
             runepkg_security.o runepkg_utility.o runepkg_resolver.o runepkg_guard.o \
             utility_utilities.o omni_config.o runepkg_hash.o omni_storage.o \
             utility_defensive.o utility_package.o runepkg_handle.o omni_completion.o \
             runepkg_install.o  runepkg_crypto.o runepkg_host.o \
             omni_state.o utility_psychic.o utility_antimatter.o \
             utility_truematter.o utility_darkmatter.o utility_exomatter.o utility_fluxmatter.o \
             utility_rawmatter.o utility_submatter.o utility_oddmatter.o utility_neomatter.o \
             utility_voidmatter.o utility_mirrormatter.o utility_spinmatter.o utility_nullmatter.o \
             utility_redmatter.o utility_protomatter.o utility_graymatter.o utility_digestion.o \
             utility_tri_pkg.o utility_tri_pkg_dep.o utility_tri_pkg_deb.o \
             utility_tri_pkg_alpm.o utility_tri_pkg_rpm.o utility_cpio.o utility_zstd.o

HEADERS = $(wildcard runepkg_*.h) runepkg_archive_contracts.h

# Export canonical source & build metadata so forge-musl-all.sh matches `make all`
export RUNEPKG_TARGET=$(TARGET)
export RUNEPKG_RUNAS_TARGET=$(RUNAS_TARGET)
export RUNEPKG_C_SOURCES=$(C_SOURCES)
export RUNEPKG_CPP_SOURCES=$(CPP_SOURCES)
export RUNEPKG_RUNAS_OBJS=$(RUNAS_OBJS)
export RUNEPKG_HEADERS=$(HEADERS)
export RUNEPKG_CFLAGS=$(CFLAGS)
export RUNEPKG_CXXFLAGS=$(CXXFLAGS)
export RUNEPKG_LDFLAGS=$(LDFLAGS)
export RUNEPKG_LIBS=$(LIBS)

# --- Output Control ---
Q = $(if $(filter 1,$(V)),,@)
E = $(if $(filter 1,$(V)),@true,@echo)

# --- Configuration Tracking ---
.config_with_cpp: FORCE
	@echo $(WITH_CPP) > $@.tmp
	@if [ ! -f $@ ] || ! diff $@ $@.tmp >/dev/null; then \
       mv $@.tmp $@; \
    else \
       rm $@.tmp; \
    fi

# --- Targets ---

.DEFAULT_GOAL := build
.PHONY: build all clean clean-forge clean-extended clean-all install install-target-rules debug run termux-install uninstall test info with-cpp build-banner musl-all static-musl install-runas static-analysis FORCE

build: build-banner $(TARGETS_TO_BUILD)
	$(E) "  $(GREEN)[link]$(RESET)  Linking binaries: $(TARGETS_TO_BUILD)"
	$(E) "$(BOLD)$(GREEN)⚡ runepkg build complete: $(TARGETS_TO_BUILD)$(RESET)"

musl-all:
	@chmod +x forge-musl-all.sh
	@./forge-musl-all.sh

static-musl: musl-all

build-banner:
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "$(BOLD)$(CYAN)  Unearthing Runes: Compiling runepkg v1.0.4$(RESET)"
	@echo "$(BOLD)$(CYAN)--------------------------------------------------------$(RESET)"
	@echo "  Build Mode: $(if $(filter 1,$(WITH_CPP)),$(PURPLE)Extended (C++ FFI)$(RESET),$(BLUE)Core (C Minimal)$(RESET))"
	$(if $(filter 1,$(MUSL)),@echo "  Libc:       $(YELLOW)musl$(RESET)",)
	@echo ""

all:
	$(Q)if [ "$(CPP_WRAPPER_EXISTS)" = "1" ]; then \
		$(MAKE) WITH_CPP=1 build; \
	else \
		$(MAKE) WITH_CPP=0 build; \
	fi

with-all:
	$(Q)$(MAKE) WITH_CPP=1 build

$(TARGET): $(BIN_DIR)/$(TARGET)

$(BIN_DIR)/$(TARGET): $(OBJS) .config_with_cpp
	$(Q)mkdir -p $(BIN_DIR) $(INC_DIR)
	$(Q)$(LINKER) $(OBJS) -o $@ $(LDFLAGS) $(LIBS)
	$(Q)cp -f runepkg_*.h $(INC_DIR)/ 2>/dev/null || true

runas.o: runepkg_runas.cpp $(HEADERS) .config_with_cpp
	$(Q)$(CXX) $(CXXFLAGS) -U_RUNEPKG_BUILD -URUNEPKG_BUILD -c $< -o $@

$(BIN_DIR)/$(RUNAS_TARGET): $(RUNAS_OBJS) .config_with_cpp
	$(Q)mkdir -p $(BIN_DIR)
	$(Q)$(CXX) $(RUNAS_OBJS) -o $@ $(LDFLAGS) $(LIBS)

$(RUNAS_TARGET): $(BIN_DIR)/$(RUNAS_TARGET)

install-runas:
	@echo "$(CYAN)Installing $(RUNAS_TARGET) to $(DESTDIR)$(PREFIX)/bin...$(RESET)"
	$(Q)mkdir -p $(DESTDIR)$(PREFIX)/bin
	$(Q)cp $(BIN_DIR)/$(RUNAS_TARGET) $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET)
	$(Q)chmod 755 $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET)
	$(Q)mkdir -p $(DESTDIR)$(ETCDIR)/runepkg
	@echo "$(GREEN)🧙 runas installation complete!$(RESET)"

%.o: %.c $(HEADERS) .config_with_cpp
	$(E) "  $(BLUE)[forge]$(RESET) Compiling C Rune: $<"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

%.o: %.cpp $(HEADERS) .config_with_cpp
	$(E) "  $(PURPLE)[ritual]$(RESET) Compiling C++ Rune: $<"
	$(Q)$(CXX) $(CXXFLAGS) -c $< -o $@

-include $(C_SOURCES:.c=.d) $(CPP_SOURCES:.cpp=.d)

clean:
	@echo "$(YELLOW)Cleaning up build artifacts and unearthed runes...$(RESET)"
	$(Q)rm -rf $(OBJS) $(RUNAS_OBJS) *.o *.d $(TARGET) $(RUNAS_TARGET) *.deb .config_with_cpp .config_with_cpp.tmp $(INSTALL_DIR)
	@echo "$(GREEN)🧹 Clean complete. The forge is reset.$(RESET)"

clean-extended:
	@echo "$(YELLOW)Purging extended workspace artifacts (vrunepkg_dir, etc.)...$(RESET)"
	$(Q)rm -rf debs sources temp_install staging* vrunepkg_dir /tmp/archutils_stage* /tmp/runepkg_*

clean-forge:
	@echo "$(RED)Dismantling the Grand Forge (forge_musl)...$(RESET)"
	$(Q)rm -rf forge_musl
	@echo "$(GREEN)Done.$(RESET)"

clean-all: clean clean-extended clean-forge

install: all
	@echo "$(CYAN)Installing $(TARGET) to $(DESTDIR)$(PREFIX)/bin...$(RESET)"
	$(Q)mkdir -p $(DESTDIR)$(PREFIX)/bin
	@if [ -f $(BIN_DIR)/$(TARGET) ]; then \
		cp -f $(BIN_DIR)/$(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET); \
		chmod 755 $(DESTDIR)$(PREFIX)/bin/$(TARGET); \
	elif [ -f $(TARGET) ]; then \
		cp -f $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET); \
		chmod 755 $(DESTDIR)$(PREFIX)/bin/$(TARGET); \
	fi
	@if [ -f $(BIN_DIR)/$(RUNAS_TARGET) ]; then \
		echo "$(CYAN)Installing $(RUNAS_TARGET) to $(DESTDIR)$(PREFIX)/bin...$(RESET)"; \
		cp -f $(BIN_DIR)/$(RUNAS_TARGET) $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET); \
		chmod 755 $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET); \
	elif [ -f $(RUNAS_TARGET) ]; then \
		cp -f $(RUNAS_TARGET) $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET); \
		chmod 755 $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET); \
	fi
	@if [ -f runepkgconfig ]; then \
		if [ "$(shell id -u)" = "0" ] || [ -w "$(DESTDIR)$(ETCDIR)" ] 2>/dev/null; then \
			echo "$(CYAN)Installing configuration to $(DESTDIR)$(ETCDIR)/runepkg...$(RESET)"; \
			mkdir -p $(DESTDIR)$(ETCDIR)/runepkg; \
			cp runepkgconfig $(DESTDIR)$(ETCDIR)/runepkg/runepkgconfig; \
			chmod 644 $(DESTDIR)$(ETCDIR)/runepkg/runepkgconfig; \
			if [ -d targets ]; then \
				echo "$(CYAN)Installing target profiles...$(RESET)"; \
				mkdir -p $(DESTDIR)$(ETCDIR)/runepkg/targets; \
				cp targets/*.conf $(DESTDIR)$(ETCDIR)/runepkg/targets/ 2>/dev/null || true; \
				chmod 644 $(DESTDIR)$(ETCDIR)/runepkg/targets/*.conf 2>/dev/null || true; \
			fi; \
		fi; \
	fi
	@echo "$(GREEN)🧙 runepkg installation complete!$(RESET)"

install-target-rules:
	@if [ -d target-rules ]; then \
       echo "$(CYAN)Installing target rules to $(DESTDIR)$(ETCDIR)/runepkg/target-rules...$(RESET)"; \
       mkdir -p $(DESTDIR)$(ETCDIR)/runepkg/target-rules; \
       cp -r target-rules/* $(DESTDIR)$(ETCDIR)/runepkg/target-rules/; \
       echo "$(GREEN)Target rules installed.$(RESET)"; \
    else \
       echo "$(RED)Error: target-rules directory not found.$(RESET)"; \
       exit 1; \
    fi

uninstall:
	@echo "$(BOLD)$(YELLOW)Uninstalling $(TARGET) and $(RUNAS_TARGET)...$(RESET)"
	$(Q)rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	$(Q)rm -f $(DESTDIR)$(PREFIX)/bin/$(RUNAS_TARGET)
	$(Q)rm -f $(TERMUX_PREFIX)/bin/$(TARGET)
	$(Q)rm -f $(TERMUX_PREFIX)/bin/$(RUNAS_TARGET)
	$(Q)rm -f $(DESTDIR)$(ETCDIR)/runepkg/runepkgconfig
	$(Q)echo "$(GREEN)Uninstallation complete.$(RESET)"

debug: CFLAGS += -DDEBUG -O0
debug: CXXFLAGS += -DDEBUG -O0
debug: build

test-arch-utils:
	$(Q)bash ./runepkg_arch_utils_test.sh

test: $(TARGET) test-arch-utils
	$(Q)./$(TARGET) --help

static-analysis:
	@echo "$(CYAN)Running static analysis with cppcheck...$(RESET)"
	@if command -v cppcheck >/dev/null 2>&1; then \
		cppcheck --enable=warning,style,performance,portability --error-exitcode=1 $(C_SOURCES) $(CPP_SOURCES) || echo "$(YELLOW)cppcheck found warnings.$(RESET)"; \
	else \
		echo "$(YELLOW)cppcheck not found. Install cppcheck for static analysis.$(RESET)"; \
	fi
	@if command -v scan-build >/dev/null 2>&1; then \
		echo "$(CYAN)Running clang scan-build...$(RESET)"; \
		scan-build $(MAKE) clean all; \
	else \
		echo "$(YELLOW)scan-build not found. Install clang-tools for compiler static analysis.$(RESET)"; \
	fi

info:
	@echo "=== Build Information ==="
	@echo "Target:  $(TARGET)"
	@echo "CC:      $(CC)"
	@echo "CXX:     $(CXX)"
	@echo "Linker:  $(LINKER)"
	@echo "Mode:    $(if $(filter 1,$(WITH_CPP)),Extended,Core)"
	@echo "Libc:    $(if $(filter 1,$(MUSL)),musl,glibc/default)"
