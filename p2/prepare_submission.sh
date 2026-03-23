#!/usr/bin/env bash
set -euo pipefail

SRC_DIR="/u5/y3739zhang/cs454/p2"

if [ ! -d "$SRC_DIR" ]; then
  echo "Error: SRC_DIR does not exist: $SRC_DIR" >&2
  exit 1
fi

STAGING_PARENT="$SRC_DIR/.submission_staging"
STAMP="$(date +%Y%m%d_%H%M%S)"
STAGING_DIR="$STAGING_PARENT/p2_${STAMP}"
ZIP_OUT="$SRC_DIR/watdfs.zip"

# Minimal required files for P1/P2 Marmoset build:
#   - Makefile
#   - watdfs_client.cpp
#   - watdfs_server.cpp
#   - rw_lock.cpp
#   - required headers (rpc.h, watdfs_client.h, rw_lock.h, debug.h)
REQUIRED_CPP_FILES=(
  "watdfs_client.cpp"
  "watdfs_server.cpp"
  "rw_lock.cpp"
)
REQUIRED_HEADERS=(
  "rpc.h"
  "watdfs_client.h"
  "rw_lock.h"
  "debug.h"
)

cleanup() {
  # Intentionally keep staging dir for inspection; uncomment to auto-delete.
  # rm -rf "$STAGING_DIR" 2>/dev/null || true
  :
}
trap cleanup EXIT

mkdir -p "$STAGING_PARENT"
rm -rf "$STAGING_DIR"
mkdir -p "$STAGING_DIR"

copy_one() {
  local f="$1"
  if [ ! -f "$SRC_DIR/$f" ]; then
    echo "Error: missing required file: $f (expected at $SRC_DIR/$f)" >&2
    exit 1
  fi
  cp -a "$SRC_DIR/$f" "$STAGING_DIR/"
}

echo "Staging required submission files into: $STAGING_DIR"

copy_one "Makefile"
for f in "${REQUIRED_CPP_FILES[@]}"; do
  copy_one "$f"
done
for h in "${REQUIRED_HEADERS[@]}"; do
  copy_one "$h"
done

echo "Creating zip (Makefile at archive root): $ZIP_OUT"
rm -f "$ZIP_OUT"
( cd "$STAGING_DIR" && zip -r "$ZIP_OUT" ./* >/dev/null )

echo "Done."
echo "Zip: $ZIP_OUT"

