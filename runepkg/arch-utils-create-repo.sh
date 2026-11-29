#!/usr/bin/env bash
# ==============================================================================
# - Filename:    arch-utils-create-repo.sh
# - Author:      <michkochris@gmail.com>
# - Date:        2026-11-29
# - Description: Automated exporter to generate/sync a standalone Git repo for arch-utils
# - LICENSE:     GPLv3
# ==============================================================================

set -eu
set -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

DEST_DIR="${1:-/tmp/arch-utils-repo}"

BOLD='\033[1m'
RESET='\033[0m'
GREEN='\033[1;32m'
RED='\033[1;31m'
YELLOW='\033[1;33m'
CYAN='\033[1;36m'

echo -e "${BOLD}${CYAN}========================================================================${RESET}"
echo -e "${BOLD}${CYAN}  arch-utils Standalone Repository Generator & Exporter  ${RESET}"
echo -e "${BOLD}${CYAN}========================================================================${RESET}"
echo -e "Source: ${BOLD}$SCRIPT_DIR${RESET}"
echo -e "Target: ${BOLD}$DEST_DIR${RESET}\n"

# 1. Prepare target directory tree
mkdir -p "$DEST_DIR/src" "$DEST_DIR/include/archutils" "$DEST_DIR/tests"

# 2. List of core C source files to export
CORE_SRCS=(
    runepkg_truematter.c
    runepkg_rawmatter.c
    runepkg_neomatter.c
    runepkg_voidmatter.c
    runepkg_mirrormatter.c
    runepkg_spinmatter.c
    runepkg_darkmatter.c
    runepkg_fluxmatter.c
    runepkg_oddmatter.c
    runepkg_submatter.c
    runepkg_exomatter.c
    runepkg_digest.c
    runepkg_redmatter.c
    runepkg_protomatter.c
    runepkg_graymatter.c
    runepkg_nullmatter.c
)

# 3. List of core header files to export
CORE_HDRS=(
    runepkg_portable.h
    runepkg_matter.h
    runepkg_archive_contracts.h
    runepkg_rawmatter.h
    runepkg_darkmatter.h
    runepkg_exomatter.h
    runepkg_fluxmatter.h
    runepkg_oddmatter.h
    runepkg_submatter.h
    runepkg_digest.h
    runepkg_mirrormatter.h
    runepkg_neomatter.h
    runepkg_protomatter.h
    runepkg_redmatter.h
    runepkg_spinmatter.h
    runepkg_truematter.h
    runepkg_voidmatter.h
    runepkg_graymatter.h
    runepkg_nullmatter.h
)

echo "Copying C89 core matter sources to $DEST_DIR/src/ ..."
for src in "${CORE_SRCS[@]}"; do
    cp "$SCRIPT_DIR/$src" "$DEST_DIR/src/$src"
done

echo "Copying core headers to $DEST_DIR/include/archutils/ and $DEST_DIR/src/ ..."
for hdr in "${CORE_HDRS[@]}"; do
    cp "$SCRIPT_DIR/$hdr" "$DEST_DIR/include/archutils/$hdr"
    cp "$SCRIPT_DIR/$hdr" "$DEST_DIR/src/$hdr"
done

cp "$SCRIPT_DIR/arch-utils/arch_utils_main.c" "$DEST_DIR/src/arch_utils_main.c"

echo "Copying public headers to $DEST_DIR/include/archutils/ ..."
cp "$SCRIPT_DIR/arch-utils/include/archutils/"*.h "$DEST_DIR/include/archutils/"

echo "Copying contract tests to $DEST_DIR/tests/ ..."
cp -r "$SCRIPT_DIR/arch-utils/tests/"* "$DEST_DIR/tests/"

if [ -f "$SCRIPT_DIR/../LICENSE" ]; then
    cp "$SCRIPT_DIR/../LICENSE" "$DEST_DIR/LICENSE"
elif [ -f "$SCRIPT_DIR/LICENSE" ]; then
    cp "$SCRIPT_DIR/LICENSE" "$DEST_DIR/LICENSE"
fi

# 4. Generate standalone Makefile
cat << 'EOF' > "$DEST_DIR/Makefile"
# ******************************************************************************
# * Filename:    Makefile
# * Description: Standalone dual-mode build for arch-utils CLI, libarchutils.a, and libarchutils.so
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
               -D_FORTIFY_SOURCE=2 -fstack-protector-strong -I. -Iinclude -Iinclude/archutils -I$(SRC_DIR)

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
             runepkg_nullmatter.c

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
                $(SRC_DIR)/runepkg_nullmatter.h

.PHONY: all clean install test test-install

all: arch-utils libarchutils.a libarchutils.so

%.pic.o: %.c
	$(CC) $(BASE_CFLAGS) -fPIC -c $< -o $@

libarchutils.a: $(LIB_OBJS)
	$(AR) rcs $@ $(LIB_OBJS)

libarchutils.so: $(LIB_OBJS)
	$(CC) -shared -Wl,-soname,libarchutils.so.1 $(LIB_OBJS) -o $@ $(LIBS)

arch-utils: $(SRC_DIR)/arch_utils_main.c libarchutils.a
	$(CC) $(BASE_CFLAGS) $(SRC_DIR)/arch_utils_main.c libarchutils.a $(BIN_LDFLAGS) $(LIBS) -o $@

install: all
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include/archutils
	cp arch-utils $(DESTDIR)$(PREFIX)/bin/arch-utils
	chmod 755 $(DESTDIR)$(PREFIX)/bin/arch-utils
	cp libarchutils.a libarchutils.so $(DESTDIR)$(PREFIX)/lib/
	ln -sf libarchutils.so $(DESTDIR)$(PREFIX)/lib/libarchutils.so.1
	cp include/archutils/*.h $(DESTDIR)$(PREFIX)/include/archutils/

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
EOF

# 5. Generate .gitignore
cat << 'EOF' > "$DEST_DIR/.gitignore"
*.o
*.pic.o
*.a
*.so
arch-utils
consumer_test
EOF

# 6. Generate README.md for arch-utils
cat << 'EOF' > "$DEST_DIR/README.md"
# arch-utils

> **GPLv3 Clean-Room ISO C89 Rescue Suite & Utilities Library**

`arch-utils` is a zero-external-binary C89 library (`libarchutils`) and multi-call rescue CLI executable (`arch-utils`) providing clean-room implementations of core system utilities:

- **Filesystem & Metadata**: `mkdir -pm`, `rm -rRf`, `cp -arRpf`, `ln -sfn`, `chmod`, `chown -hH`, `touch -ctr`, `readlink -fn`
- **Archives & Streams**: `ar tx`, `tar -xtzJvfC`, `gzip -dc`, `xz -dc`, `zstd -dc`
- **Digests**: `md5sum -c`, `sha256sum -c`

## Building & Installation

```bash
make all
sudo make install PREFIX=/opt/arch-utils
```

## Running Contract Tests

```bash
make test
make test-install
```

## License

`arch-utils` is licensed under the [GNU General Public License v3.0 (GPLv3)](LICENSE).
EOF

# 7. Initialize Git repo in target directory if needed
if command -v git >/dev/null 2>&1; then
    (
        cd "$DEST_DIR"
        if [ ! -d ".git" ]; then
            git init -q -b main
        fi
        if ! git config user.email >/dev/null 2>&1; then
            git config user.email "runepkg@gmail.com"
        fi
        if ! git config user.name >/dev/null 2>&1; then
            git config user.name "runepkg bot"
        fi
        git add .
        if git diff --staged --quiet; then
            echo "No changes to commit in $DEST_DIR."
        else
            git commit -m "sync(arch-utils): export C89 clean-room suite from runepkg core [$(date -u +'%Y-%m-%d %H:%M:%S UTC')]"
            echo "Committed updated files to local git repository in $DEST_DIR."
        fi
    )
fi

# 8. Test the exported repository to ensure it builds and passes tests
echo -e "\n${BOLD}${YELLOW}Verifying generated standalone repo build & tests in $DEST_DIR ...${RESET}"
(
    cd "$DEST_DIR"
    make clean >/dev/null
    make all >/dev/null
    make test
    make test-install
)

echo -e "\n${BOLD}${GREEN}========================================================================${RESET}"
echo -e "${BOLD}${GREEN}  ✅ Standalone arch-utils repository created successfully!           ${RESET}"
echo -e "${BOLD}${GREEN}========================================================================${RESET}"
echo -e "Location: ${BOLD}$DEST_DIR${RESET}"
echo ""
echo -e "To push this standalone repo to GitHub:"
echo -e "  cd $DEST_DIR"
echo -e "  git remote add origin git@github.com:runar-linux/arch-utils.git"
echo -e "  git push -u origin main"
