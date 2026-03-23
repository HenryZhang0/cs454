#!/bin/bash
# Test script for WatDFS P1 implementation (remote access model).

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

SERVER_DIR="/tmp/$USER/server"
CACHE_DIR="/tmp/$USER/cache"
MOUNT_DIR="/tmp/$USER/mount"
SERVER_OUT="/tmp/$USER/watdfs_server_out.$$"

cleanup() {
    fusermount -u "$MOUNT_DIR" 2>/dev/null || true
    kill "$SERVER_PID" 2>/dev/null || true
    rm -f "$SERVER_OUT"
}
trap cleanup EXIT

echo "=== WatDFS P1 Test ==="
echo ""

echo "1. Compilation..."
if ! make clean all > /dev/null 2>&1; then
    echo -e "${RED}✗${NC} Compilation failed"
    exit 1
fi
echo -e "${GREEN}✓${NC} Build OK (libwatdfs.a, watdfs_server, watdfs_client)"

echo ""
echo "2. Executables..."
for f in watdfs_server watdfs_client libwatdfs.a; do
    [ -f "$f" ] || { echo -e "${RED}✗${NC} Missing $f"; exit 1; }
done
echo -e "${GREEN}✓${NC} All present"

echo ""
echo "3. Directories..."
mkdir -p "$SERVER_DIR" "$CACHE_DIR" "$MOUNT_DIR"
echo -e "${GREEN}✓${NC} $SERVER_DIR, $CACHE_DIR, $MOUNT_DIR"

echo ""
echo "4. Server startup..."
./watdfs_server "$SERVER_DIR" 2>/dev/null > "$SERVER_OUT" &
SERVER_PID=$!
sleep 2
if ! grep -q "export SERVER_ADDRESS" "$SERVER_OUT"; then
    echo -e "${RED}✗${NC} Server did not print SERVER_ADDRESS"
    cat "$SERVER_OUT"
    exit 1
fi
eval $(grep "export SERVER" "$SERVER_OUT")
echo -e "${GREEN}✓${NC} Server running ($SERVER_ADDRESS:$SERVER_PORT)"

echo ""
echo "5. Client mount and file ops..."
./watdfs_client -s -f -o direct_io "$CACHE_DIR" "$MOUNT_DIR" 2>/dev/null &
sleep 2

touch "$MOUNT_DIR/myfile.txt" || { echo -e "${RED}✗${NC} touch failed"; exit 1; }
echo "CS454 is fun" > "$MOUNT_DIR/myfile.txt" || { echo -e "${RED}✗${NC} echo failed"; exit 1; }
OUT=$(cat "$MOUNT_DIR/myfile.txt")
if [ "$OUT" != "CS454 is fun" ]; then
    echo -e "${RED}✗${NC} cat mismatch: got '$OUT'"
    exit 1
fi
stat "$MOUNT_DIR/myfile.txt" > /dev/null || { echo -e "${RED}✗${NC} stat failed"; exit 1; }

echo -e "${GREEN}✓${NC} touch, echo, cat, stat OK"

echo ""
echo "6. Unmount..."
fusermount -u "$MOUNT_DIR" 2>/dev/null || true
kill "$SERVER_PID" 2>/dev/null || true
trap - EXIT
rm -f "$SERVER_OUT"

echo ""
echo "=== All tests passed ==="
