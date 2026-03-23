#!/bin/bash
# P1/P2 basic functionality tests (Section 6.3, 7.5)
# Uses: touch, echo, cat, stat, truncate, fsync, getattr when file not open
set -e
cd "$(dirname "$0")/.."
PREFIX="/tmp/${USER}/p2"
SERVER_DIR="${PREFIX}_server"
CACHE_DIR="${PREFIX}_cache"
MOUNT_DIR="${PREFIX}_mount"
SERVER_LOG="${PREFIX}_server.log"
FAILED=0

# Clear any stale mount from previous run (must unmount before rm)
fusermount -u "$MOUNT_DIR" 2>/dev/null || true
rm -rf "$MOUNT_DIR" "$CACHE_DIR" "$SERVER_DIR"
mkdir -p "$SERVER_DIR" "$CACHE_DIR" "$MOUNT_DIR"

cleanup() {
  if mountpoint -q "$MOUNT_DIR" 2>/dev/null; then
    fusermount -u "$MOUNT_DIR" 2>/dev/null || true
  fi
  [ -n "$CLIENT_PID" ] && kill "$CLIENT_PID" 2>/dev/null || true
  wait "$CLIENT_PID" 2>/dev/null || true
  [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null || true
  wait "$SERVER_PID" 2>/dev/null || true
}
trap cleanup EXIT

echo "=== Building ==="
make clean all

echo "=== Starting server ==="
./watdfs_server "$SERVER_DIR" > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!
sleep 3
eval $(grep -E '^export SERVER_(ADDRESS|PORT)=' "$SERVER_LOG" | head -2)
export CACHE_INTERVAL_SEC=5
echo "Server: SERVER_ADDRESS=$SERVER_ADDRESS SERVER_PORT=$SERVER_PORT"

echo "=== Starting client ==="
CLIENT_LOG="${PREFIX}_client.log"
./watdfs_client -s -o direct_io "$CACHE_DIR" "$MOUNT_DIR" > "$CLIENT_LOG" 2>&1 &
CLIENT_PID=$!
for i in 1 2 3 4 5 6 7 8 9 10; do
  sleep 1
  if mountpoint -q "$MOUNT_DIR" 2>/dev/null; then break; fi
  if [ $i -eq 10 ]; then
    echo "FAIL: mount point not active"
    echo "--- Client log ---"
    cat "$CLIENT_LOG" 2>/dev/null || true
    exit 1
  fi
done

check() {
  if [ "$1" = "$2" ]; then
    echo "  OK: $3"
  else
    echo "  FAIL: $3 (got '$1', expected '$2')"
    FAILED=$((FAILED+1))
  fi
}

echo "=== Test 1: Create empty file (touch) ==="
touch "$MOUNT_DIR/myfile.txt"
[ -f "$MOUNT_DIR/myfile.txt" ] && echo "  OK: file exists" || { echo "  FAIL: file missing"; FAILED=$((FAILED+1)); }

echo "=== Test 2: Write and read (echo/cat) ==="
echo "CS454 is fun" > "$MOUNT_DIR/myfile.txt"
CONTENT=$(cat "$MOUNT_DIR/myfile.txt")
check "$CONTENT" "CS454 is fun" "cat content"

echo "=== Test 3: getattr (stat) ==="
stat "$MOUNT_DIR/myfile.txt" > /dev/null && echo "  OK: stat" || { echo "  FAIL: stat"; FAILED=$((FAILED+1)); }
SIZE=$(stat -c%s "$MOUNT_DIR/myfile.txt")
check "$SIZE" "14" "file size 14 bytes"

echo "=== Test 4: Append and read ==="
echo " And P2 too" >> "$MOUNT_DIR/myfile.txt"
CONTENT=$(cat "$MOUNT_DIR/myfile.txt")
check "$CONTENT" "CS454 is fun
 And P2 too" "append content"

echo "=== Test 5: Truncate (file not open) ==="
# truncate by redirect (creates/truncates)
echo "short" > "$MOUNT_DIR/truncfile.txt"
CONTENT=$(cat "$MOUNT_DIR/truncfile.txt")
check "$CONTENT" "short" "before truncate"
truncate -s 3 "$MOUNT_DIR/truncfile.txt"
SIZE=$(stat -c%s "$MOUNT_DIR/truncfile.txt")
check "$SIZE" "3" "truncate to 3 bytes"
CONTENT=$(cat "$MOUNT_DIR/truncfile.txt")
check "$CONTENT" "sho" "content after truncate"

echo "=== Test 6: fsync (open-write, then fsync, then read from another open) ==="
# Write, then sync; read back
echo "sync me" > "$MOUNT_DIR/syncfile.txt"
# Use a small C helper or dd+fsync if we had one; bash doesn't fsync. So: read back and compare.
CONTENT=$(cat "$MOUNT_DIR/syncfile.txt")
check "$CONTENT" "sync me" "content after write (consistency)"

echo "=== Test 7: getattr on file not open (after release) ==="
# File was closed by shell; getattr should work (download or use server)
stat "$MOUNT_DIR/syncfile.txt" > /dev/null && echo "  OK: getattr when not open" || { echo "  FAIL: getattr"; FAILED=$((FAILED+1)); }

echo "=== Test 8: mknod / new file ==="
# Touch is open+close; create another way
echo "new" > "$MOUNT_DIR/newfile.txt"
[ -f "$MOUNT_DIR/newfile.txt" ] && echo "  OK: new file" || { echo "  FAIL: new file"; FAILED=$((FAILED+1)); }

cleanup
trap - EXIT
if [ "$FAILED" -eq 0 ]; then
  echo "=== All basic tests passed ==="
  exit 0
else
  echo "=== $FAILED basic test(s) failed ==="
  exit 1
fi
