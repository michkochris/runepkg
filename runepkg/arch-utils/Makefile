# ******************************************************************************
# * Filename:    Makefile
# * Author:      <michkochris@gmail.com>
# * Date:        2026-11-29
# * Description: Independent self-contained Makefile for arch-utils CLI, libarchutils.a, libarchutils.so, and utilities
# * LICENSE:     GPLv3
# ******************************************************************************/

CC        ?= gcc
AR        ?= ar
MUSL      ?= 0
WITH_ZLIB ?= auto
WITH_LZMA ?= auto
WITH_ZSTD ?= auto
PREFIX    ?= /opt/arch-utils

ZLIB_AVAILABLE := $(shell pkg-config --exists zlib 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -lz -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))
LZMA_AVAILABLE := $(shell pkg-config --exists liblzma 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -llzma -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))
ZSTD_AVAILABLE := $(shell pkg-config --exists libzstd 2>/dev/null && echo 1 || (echo "int main(){}" | $(CC) -x c - -lzstd -o /dev/null >/dev/null 2>&1 && echo 1 || echo 0))

ifeq ($(WITH_ZLIB),auto)
  WITH_ZLIB := $(ZLIB_AVAILABLE)
endif
ifeq ($(WITH_LZMA),auto)
  WITH_LZMA := $(LZMA_AVAILABLE)
endif
ifeq ($(WITH_ZSTD),auto)
  WITH_ZSTD := $(ZSTD_AVAILABLE)
endif

SRC_DIR ?= src

vpath %.c $(SRC_DIR) .

BASE_CFLAGS := -Wall -Wextra -Wpedantic -Werror -Wshadow -Wformat=2 -Wundef \
               -std=c89 -D_GNU_SOURCE -D_XOPEN_SOURCE=700 -g -O2 \
               -D_FORTIFY_SOURCE=2 -fstack-protector-strong -I. -Iinclude -I$(SRC_DIR)

ifeq ($(MUSL),1)
  CC := musl-gcc
  BASE_CFLAGS += -fno-stack-protector -U_FORTIFY_SOURCE
  BIN_LDFLAGS += -static
endif

LIBS :=
ifeq ($(WITH_ZLIB),1)
  BASE_CFLAGS += -DRUNEPKG_HAVE_ZLIB
  LIBS        += -lz
endif
ifeq ($(WITH_LZMA),1)
  BASE_CFLAGS += -DRUNEPKG_HAVE_LZMA
  LIBS        += -llzma
endif
ifeq ($(WITH_ZSTD),1)
  BASE_CFLAGS += -DRUNEPKG_HAVE_ZSTD
  LIBS        += -lzstd
endif

CORE_SRCS := runepkg_truematter.c runepkg_rawmatter.c runepkg_neomatter.c \
             runepkg_voidmatter.c runepkg_mirrormatter.c runepkg_spinmatter.c \
             runepkg_darkmatter.c runepkg_fluxmatter.c runepkg_oddmatter.c \
             runepkg_submatter.c runepkg_exomatter.c runepkg_digest.c \
             runepkg_redmatter.c runepkg_protomatter.c runepkg_graymatter.c \
             runepkg_nullmatter.c runepkg_psychic.c runepkg_antimatter.c \
             runepkg_defensive.c runepkg_util.c runepkg_config.c \
             runepkg_host.c runepkg_state.c runepkg_storage.c \
             runepkg_hash.c runepkg_pack.c

LIB_OBJS := $(CORE_SRCS:.c=.pic.o)

CORE_HEADERS := $(SRC_DIR)/runepkg_portable.h $(SRC_DIR)/runepkg_matter.h \
                $(SRC_DIR)/runepkg_archive_contracts.h $(SRC_DIR)/runepkg_rawmatter.h \
                $(SRC_DIR)/runepkg_darkmatter.h $(SRC_DIR)/runepkg_exomatter.h \
                $(SRC_DIR)/runepkg_fluxmatter.h $(SRC_DIR)/runepkg_oddmatter.h \
                $(SRC_DIR)/runepkg_submatter.h $(SRC_DIR)/runepkg_digest.h \
                $(SRC_DIR)/runepkg_mirrormatter.h $(SRC_DIR)/runepkg_neomatter.h \
                $(SRC_DIR)/runepkg_protomatter.h $(SRC_DIR)/runepkg_redmatter.h \
                $(SRC_DIR)/runepkg_spinmatter.h $(SRC_DIR)/runepkg_truematter.h \
                $(SRC_DIR)/runepkg_voidmatter.h $(SRC_DIR)/runepkg_graymatter.h \
                $(SRC_DIR)/runepkg_nullmatter.h $(SRC_DIR)/runepkg_psychic.h \
                $(SRC_DIR)/runepkg_antimatter.h $(SRC_DIR)/runepkg_defensive.h \
                $(SRC_DIR)/runepkg_util.h $(SRC_DIR)/runepkg_config.h \
                $(SRC_DIR)/runepkg_host.h $(SRC_DIR)/runepkg_state.h \
                $(SRC_DIR)/runepkg_storage.h $(SRC_DIR)/runepkg_hash.h \
                $(SRC_DIR)/runepkg_pack.h $(SRC_DIR)/runepkg_cpp_ffi.h

ARCH_APPLETS := mkdir rm cp ln chmod chown touch readlink ar tar gzip gunzip xz unxz zstd unzstd md5sum sha256sum

.PHONY: all clean install uninstall test test-install arch-utils arch-utils-lib arch-utilities

all: arch-utils-lib arch-utils arch-utilities

%.pic.o: %.c
	$(CC) $(BASE_CFLAGS) -fPIC -c $< -o $@

libarchutils.a: $(LIB_OBJS)
	$(AR) rcs $@ $(LIB_OBJS)

libarchutils.so: $(LIB_OBJS)
	$(CC) -shared -Wl,-soname,libarchutils.so.1 $(LIB_OBJS) -o $@ $(LIBS)

arch-utils-lib: libarchutils.a libarchutils.so

arch-utils: arch_utils_main.c libarchutils.a
	$(CC) $(BASE_CFLAGS) arch_utils_main.c libarchutils.a $(BIN_LDFLAGS) $(LIBS) -o $@

arch-utilities: arch-utils
	@mkdir -p bin
	@for applet in $(ARCH_APPLETS); do \
		ln -sf ../arch-utils bin/$$applet ; \
	done
	@echo "✅ All independent utility symlinks created in bin/"

install: all
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include/archutils
	cp arch-utils $(DESTDIR)$(PREFIX)/bin/arch-utils
	chmod 755 $(DESTDIR)$(PREFIX)/bin/arch-utils
	for applet in $(ARCH_APPLETS); do \
		ln -sf arch-utils $(DESTDIR)$(PREFIX)/bin/$$applet ; \
	done
	cp libarchutils.a libarchutils.so $(DESTDIR)$(PREFIX)/lib/
	ln -sf libarchutils.so $(DESTDIR)$(PREFIX)/lib/libarchutils.so.1
	cp include/archutils/*.h $(DESTDIR)$(PREFIX)/include/archutils/ || true

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/arch-utils
	for applet in $(ARCH_APPLETS); do \
		rm -f $(DESTDIR)$(PREFIX)/bin/$$applet ; \
	done
	rm -f $(DESTDIR)$(PREFIX)/lib/libarchutils.a
	rm -f $(DESTDIR)$(PREFIX)/lib/libarchutils.so
	rm -f $(DESTDIR)$(PREFIX)/lib/libarchutils.so.1
	rm -rf $(DESTDIR)$(PREFIX)/include/archutils
	@echo "✅ arch-utils successfully uninstalled from $(PREFIX)"

test: all
	sh ./tests/run_stage1_contracts.sh ./arch-utils
	sh ./tests/run_stage2_contracts.sh ./arch-utils
	sh ./tests/run_stage3_contracts.sh ./arch-utils

test-install: all
	@STAGE_DIR=$$(mktemp -d /tmp/archutils_stage.XXXXXX) ; \
	$(MAKE) install PREFIX=$$STAGE_DIR && \
	printf '#include <archutils/archive.h>\n#include <archutils/fs.h>\n#include <archutils/digest.h>\nint main(void) { (void)runepkg_matter_strerror(RUNEPKG_MATTER_OK); return 0; }\n' > $$STAGE_DIR/consumer_test.c && \
	$(CC) -std=c89 -Wall -Wextra -Werror $$STAGE_DIR/consumer_test.c -I$$STAGE_DIR/include -I$$STAGE_DIR/include/archutils -L$$STAGE_DIR/lib -larchutils -o $$STAGE_DIR/consumer_test && \
	LD_LIBRARY_PATH=$$STAGE_DIR/lib $$STAGE_DIR/consumer_test && \
	echo "✅ libarchutils external consumer test passed!" ; \
	rm -rf $$STAGE_DIR

clean:
	rm -f $(LIB_OBJS) arch-utils libarchutils.a libarchutils.so
	rm -rf bin
