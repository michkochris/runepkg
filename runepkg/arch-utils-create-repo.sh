#!/usr/bin/env bash
set -e

REPO_DIR="arch-utils"
if [ ! -d "$REPO_DIR" ]; then
    echo "❌ Error: $REPO_DIR directory not found in current path."
    exit 1
fi

echo "🔄 Synchronizing, copying, and overwriting latest files into $REPO_DIR..."
echo ""

# Function to copy with clear output
sync_file() {
    local src="$1"
    local dest="$2"
    if [ -f "$src" ]; then
        mkdir -p "$(dirname "$dest")"
        cp -f "$src" "$dest"
        echo "  [COPY / OVERWRITE] $src  ==>  $dest"
    fi
}

# 1. Sync all core matter implementation and header files
echo "📦 Syncing core C89 matter modules & headers..."
for f in runepkg_*.c runepkg_*.h; do
    if [ -f "$f" ]; then
        sync_file "$f" "$REPO_DIR/src/$f"
    fi
done

# 2. Sync main CLI entrypoint
sync_file "arch_utils_main.c" "$REPO_DIR/src/arch_utils_main.c"
sync_file "arch_utils_main.c" "$REPO_DIR/arch_utils_main.c"

# 3. Clean any existing build artifacts
if [ -f "$REPO_DIR/Makefile.archutils" ]; then
    echo ""
    echo "🔨 Cleaning previous build artifacts in $REPO_DIR..."
    make -C "$REPO_DIR" -f Makefile.archutils clean >/dev/null 2>&1 || true
    echo "  [CLEAN] Removed temporary object files and binaries."
fi

echo ""
echo "============================================================"
echo "✅ arch-utils sync complete! All files copied and overwritten."
echo "📁 Target Directory: $(pwd)/$REPO_DIR"
echo "============================================================"
echo ""
echo "Next steps (you can now run git commands yourself):"
echo "  cd $REPO_DIR"
echo "  git init"
echo "  git add ."
echo "  git commit -m \"chore: initial release of arch-utils independent clean-room C89 rescue suite\""
echo "  git remote add origin https://github.com/<your-username>/arch-utils.git"
echo "  git push -u origin main"
