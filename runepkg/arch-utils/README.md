# arch-utils

> **GPLv3 Clean-Room ISO C89 Rescue Suite & Utilities Library**

`arch-utils` is a zero-external-binary C89 library (`libarchutils`) and multi-call rescue CLI executable (`arch-utils`) providing clean-room implementations of core system utilities:

- **Filesystem & Metadata**: `mkdir -pm`, `rm -rRf`, `cp -arRpf`, `ln -sfn`, `chmod`, `chown -hH`, `touch -ctr`, `readlink -fn`
- **Archives & Streams**: `ar tx`, `tar -xtzJvfC`, `gzip -dc`, `xz -dc`, `zstd -dc`
- **Digests**: `md5sum -c`, `sha256sum -c`
- **Subsystem & Decontamination**: `runepkg_psychic`, `runepkg_antimatter`, `runepkg_defensive`

---

## Architectural Overview & Independent Entity

`arch-utils` is engineered as a completely independent entity separate from `runepkg`. It can be compiled, tested, installed, and integrated into external build systems, custom Linux distributions, rescue initrd environments, and init systems with zero dependencies beyond standard `libc` (`glibc` or `musl`).

```text
[ arch-utils Independent Suite ]
│
├───> [ 1. libarchutils (.a / .so) ] ────> Clean-Room C89 Core Engine & Filesystem/Archive/Digest APIs
│
├───> [ 2. arch-utils (Multi-Call CLI) ] ─> Busybox-Style Rescue Executable with Applet Dispatcher
│
└───> [ 3. arch-utilities (Bin Symlinks) ] ─> Standalone Symlinks for mkdir, rm, cp, ln, tar, gzip, md5sum, etc.
```

---

## Building & Installation Instructions

### Prerequisites
- Any standard ISO C89 / C90 compiler (`gcc`, `clang`, or `musl-gcc`)
- GNU `make`
- Optional compression codecs: `zlib`, `liblzma`, `libzstd` (auto-detected via pkg-config or standard flags)

### Makefile Targets

| Target | Description |
| :--- | :--- |
| `make all` | Builds static library, shared library, multi-call binary, and independent utility symlinks. |
| `make arch-utils-lib` | Builds just static (`libarchutils.a`) and shared (`libarchutils.so`) libraries. |
| `make arch-utils` | Builds just the multi-call rescue CLI executable (`arch-utils`). |
| `make arch-utilities` | Creates all independent utility symlinks in the local `bin/` directory. |
| `make install` | Installs binaries, libraries, and public headers to `PREFIX` (default: `/opt/arch-utils`). |
| `make uninstall` | Removes installed binaries, libraries, and headers from `PREFIX`. |
| `make test` | Runs the automated sandbox contract test suite (`PATH=/nonexistent` isolation). |
| `make test-install` | Verifies external package consumption of installed `libarchutils` headers and library. |
| `make clean` | Cleans all compiled objects, binaries, libraries, and `bin/` symlinks. |

### Building All Targets
```bash
make all
```

### Installing System-Wide or to Custom Prefix
```bash
# Install to default /opt/arch-utils (requires root permissions)
sudo make install

# Or install to a custom prefix
make install PREFIX=/usr/local
```

### Uninstalling
To cleanly remove `arch-utils` binaries, shared/static libraries, and include headers from `PREFIX`:
```bash
sudo make uninstall
```

---

## Running Contract Verification Tests

```bash
make test
make test-install
```

## License

`arch-utils` is licensed under the [GNU General Public License v3.0 (GPLv3)](LICENSE).
