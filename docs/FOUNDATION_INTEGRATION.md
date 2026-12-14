# runepkg & arch-utils — Complete 15-Module Clean-Room ISO C89 Foundation

All **15 `runepkg_*matter` modules** plus clean-room **RFC 1321 MD5 / FIPS 180-4 SHA-256** (`runepkg_digest`), public **`libarchutils` C API headers** (`include/archutils/{archive,fs,digest}.h`), and **`Makefile.archutils`** (`arch-utils`, `libarchutils.a`, `libarchutils.so`) are complete, strictly **ISO C89/C90** under **GPLv3**, compiled with zero warnings under your exact hardening flags (`-Wall -Wextra -Wpedantic -Werror -Wshadow -Wformat=2 -Wundef -std=c89 -D_GNU_SOURCE -D_XOPEN_SOURCE=700`), and verified under `LC_ALL=C TZ=UTC env -i -- PATH=/nonexistent`.

## Complete 15-Module Inventory (Zero `runepkg` Globals)

1. `runepkg_truematter.{h,c}` — Magic-byte sniffing (`ar`, `tar`, `gz`, `xz`, `zst`, `ELF`), lexical normalization, relative-aware sysroot jail, loop-safe `readlink` / `readlink -f`.
2. `runepkg_darkmatter.{h,c}` — Clean-room `ar` archive stream parser (`ar t`, `ar x`).
3. `runepkg_exomatter.{h,c}` — `.deb` container orchestrator (`debian-binary` + `control.tar*` + `data.tar*`).
4. `runepkg_fluxmatter.{h,c}` — Pluggable decompression dispatcher (`RAW` built-in; optional `-DRUNEPKG_HAVE_ZLIB`, `-DRUNEPKG_HAVE_LZMA`, `-DRUNEPKG_HAVE_ZSTD`).
5. `runepkg_rawmatter.{h,c}` — Chunked FD/memory streams with `max_bytes` extraction-bomb enforcement and POSIX `setrlimit` caps.
6. `runepkg_submatter.{h,c}` — Single-pass streaming USTAR/GNU/PAX tar parser & jail-checked extractor.
7. `runepkg_oddmatter.{h,c}` — GNU `'L'`/`'K'` longnames and POSIX PAX `'x'`/`'g'` extended headers (including nanosecond `mtime`).
8. `runepkg_neomatter.{h,c}` — Iterative `mkdir -p`, atomic temp+`rename()` `cp`, and recursive `-a` tree copy.
9. `runepkg_voidmatter.{h,c}` — Non-symlink-following `rm -rf` with `/` and `sysroot` boundary refusal.
10. `runepkg_mirrormatter.{h,c}` — Jail-checked `ln` and `ln -s`.
11. `runepkg_spinmatter.{h,c}` — Octal `chmod`, numeric `uid:gid` `lchown`, and UTC `touch -t` / `-r` via `utimensat`.
12. `runepkg_nullmatter.{h,c}` — Multi-call CLI/applet dispatcher covering all **14/14 utilities** (`ar`, `tar`, `gzip`/`gunzip`, `xz`/`unxz`, `zstd`/`unzstd`, `mkdir`, `rm`, `cp`, `ln`, `chmod`, `chown`, `touch`, `md5sum`/`sha256sum`, `readlink`).
13. `runepkg_redmatter.{h,c}` — Emergency sysroot repair engine (loop-safe symlink scanner + atomic `/var/lib/dpkg/status` stanza repair).
14. `runepkg_protomatter.{h,c}` — Zero-shell bare-metal Debian usrmerge FHS rootfs bootstrapper.
15. `runepkg_graymatter.{h,c}` — Static C89 <-> C++ ABI FFI facade (`RUNEPKG_GRAYMATTER_ABI_VERSION`).
- Plus `runepkg_matter.h`, `runepkg_archive_contracts.h`, `runepkg_digest.{h,c}`, `arch_utils_main.c`, `include/archutils/*.h`, and `Makefile.archutils`.

## Quick Drop-In Commands

- **Standalone `arch-utils` + `libarchutils.a` + `libarchutils.so`:**
  ```sh
  make -f Makefile.archutils WITH_ZLIB=1 all
  # Static musl rescue build:
  make -f Makefile.archutils MUSL=1 all
  ```
- **Add to `runepkg/runepkg/Makefile`:**
  Add all 16 `.c` files (`runepkg_*matter.c` + `runepkg_digest.c`) to `C_SOURCES` and `RUNAS_OBJS`, and their `.h` files + `runepkg_matter.h` + `runepkg_archive_contracts.h` to `HEADERS`.
- **Replace `system()` shellouts:**
  - `runepkg_psychic.c` -> `runepkg_neomatter_copy_tree()` + `runepkg_voidmatter_remove()`.
  - `runepkg_util_extract_deb_complete()` -> `runepkg_exomatter_extract_deb()`.
  - `runepkg_cli.c` -> `if (argc >= 2 && runepkg_nullmatter_is_applet(argv[1])) return runepkg_nullmatter_dispatch(...);`.
