#!/bin/bash
# Comprehensive test for P1 Spec Section 6.5 Evaluation
# Tests: (a) open/create flags, (b) write, (c) read, (d) getattr+utimensat,
#        (e) fsync, (f) truncate, (g) close, (h) error codes

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

SERVER_DIR="/tmp/$USER/server"
CACHE_DIR="/tmp/$USER/cache"
MOUNT_DIR="/tmp/$USER/mount"
SERVER_OUT="/tmp/$USER/watdfs_server_out.$$"
PASSED=0
FAILED=0

cleanup() {
    fusermount -u "$MOUNT_DIR" 2>/dev/null || true
    kill "$SERVER_PID" 2>/dev/null || true
    rm -f "$SERVER_OUT"
}
trap cleanup EXIT

pass() { echo -e "${GREEN}PASS${NC}: $1"; ((PASSED++)) || true; }
fail() { echo -e "${RED}FAIL${NC}: $1"; ((FAILED++)) || true; }

echo "=== P1 Section 6.5 Evaluation Tests ==="
echo ""

# Build
echo "Building..."
make clean all >/dev/null 2>&1 || { echo "Build failed"; exit 1; }

# Setup
mkdir -p "$SERVER_DIR" "$CACHE_DIR" "$MOUNT_DIR"
fusermount -u "$MOUNT_DIR" 2>/dev/null || true

# Start server
./watdfs_server "$SERVER_DIR" 2>/dev/null > "$SERVER_OUT" &
SERVER_PID=$!
sleep 2
eval $(grep "export SERVER" "$SERVER_OUT")

# Start client
./watdfs_client -s -f -o direct_io "$CACHE_DIR" "$MOUNT_DIR" 2>/dev/null &
sleep 2

M="$MOUNT_DIR"

echo "--- (a) Opening or creating a file ---"
touch "$M/a_creat.txt" 2>/dev/null && pass "O_CREAT (touch)" || fail "O_CREAT (touch)"
echo "content" > "$M/a_writeonly.txt" && pass "O_WRONLY (echo redirect)" || fail "O_WRONLY"
cat "$M/a_writeonly.txt" >/dev/null && pass "O_RDONLY (cat)" || fail "O_RDONLY"
echo "more" >> "$M/a_append.txt" 2>/dev/null; echo "more" >> "$M/a_append.txt" && pass "O_APPEND" || fail "O_APPEND"
python3 -c "
import os
f=os.open('$M/a_rdwr.txt', os.O_CREAT|os.O_RDWR, 0o644)
os.write(f, b'rdwr')
os.lseek(f, 0, 0)
assert os.read(f, 4)==b'rdwr'
os.close(f)
" 2>/dev/null && pass "O_RDWR" || fail "O_RDWR"
python3 -c "
import os
try:
    os.open('$M/a_creat.txt', os.O_CREAT|os.O_EXCL, 0o644)
except FileExistsError:
    pass  # expected
else:
    exit(1)
" 2>/dev/null && pass "O_EXCL (fails on existing)" || fail "O_EXCL"

echo ""
echo "--- (b) Writing to a file ---"
echo "hello" > "$M/b_write.txt" && pass "write" || fail "write"
[ "$(cat $M/b_write.txt)" = "hello" ] && pass "write content verified" || fail "write content"

echo ""
echo "--- (c) Reading from a file ---"
echo "readme" > "$M/c_read.txt"
[ "$(cat $M/c_read.txt)" = "readme" ] && pass "read" || fail "read"
dd if=/dev/zero of="$M/c_big.txt" bs=70000 count=1 2>/dev/null
[ $(stat -c%s "$M/c_big.txt") -eq 70000 ] && pass "large read (>64K chunk)" || fail "large read"

echo ""
echo "--- (d) Getting file attributes and updating modification times ---"
stat "$M/c_read.txt" >/dev/null && pass "getattr (stat)" || fail "getattr"
python3 -c "
import os
os.utime('$M/c_read.txt', (1000000000, 2000000000))
s=os.stat('$M/c_read.txt')
assert s.st_mtime == 2000000000, 'utimensat'
" 2>/dev/null && pass "utimensat (modification time)" || fail "utimensat"

echo ""
echo "--- (e) Synchronizing a file ---"
python3 -c "
import os
f=os.open('$M/e_fsync.txt', os.O_CREAT|os.O_WRONLY, 0o644)
os.write(f, b'sync')
os.fsync(f)
os.close(f)
" 2>/dev/null && pass "fsync" || fail "fsync"

echo ""
echo "--- (f) Truncating a file ---"
echo "0123456789" > "$M/f_trunc.txt"
python3 -c "import os; os.truncate('$M/f_trunc.txt', 5)"
[ "$(cat $M/f_trunc.txt)" = "01234" ] && pass "truncate" || fail "truncate"

echo ""
echo "--- (g) Closing a file ---"
python3 -c "
import os
f=os.open('$M/g_close.txt', os.O_CREAT|os.O_WRONLY, 0o644)
os.write(f, b'x')
os.close(f)
" 2>/dev/null && pass "close (release)" || fail "close"

echo ""
echo "--- (h) Error codes ---"
stat "$M/nonexistent_xyz" 2>/dev/null && fail "ENOENT expected" || pass "ENOENT (no such file)"
python3 -c "
import os
try:
    os.open('$M/nonexistent', os.O_RDONLY)
except FileNotFoundError:
    pass
else:
    exit(1)
" 2>/dev/null && pass "open ENOENT" || fail "open ENOENT"

echo ""
echo "=== Summary: $PASSED passed, $FAILED failed ==="
exit $FAILED
