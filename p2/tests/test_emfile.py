#!/usr/bin/env python3
"""
P2 EMFILE test (Section 7.2.6): same client must not open the same file twice
until release has completed. If open() returns EMFILE, the test app should retry.
Run with: SERVER_ADDRESS and SERVER_PORT set, and pass cache_dir and mount_dir.
Example:
  export SERVER_ADDRESS=... SERVER_PORT=... CACHE_INTERVAL_SEC=5
  python3 tests/test_emfile.py /tmp/$USER/p2_cache /tmp/$USER/p2_mount
"""
import os
import sys
import time
import errno

def main():
    if len(sys.argv) != 3:
        print("Usage: test_emfile.py <cache_dir> <mount_dir>", file=sys.stderr)
        sys.exit(1)
    cache_dir, mount_dir = sys.argv[1], sys.argv[2]
    path = os.path.join(mount_dir, "emfile_test.txt")
    # Create file first
    with open(path, "w") as f:
        f.write("test")
    # Open once (fd1), then try to open again (should get EMFILE)
    fd1 = os.open(path, os.O_RDWR)
    got_emfile = False
    fd2 = None
    for _ in range(20):
        try:
            fd2 = os.open(path, os.O_RDWR)
            break
        except OSError as e:
            if e.errno == errno.EMFILE:
                got_emfile = True
                break
            raise
    if fd2 is not None:
        print("FAIL: second open succeeded (expected EMFILE)")
        os.close(fd2)
        os.close(fd1)
        sys.exit(1)
    if not got_emfile:
        print("FAIL: second open did not return EMFILE")
        os.close(fd1)
        sys.exit(1)
    print("OK: second open got EMFILE as expected")
    os.close(fd1)
    # After close, open with retry (release may be async)
    for attempt in range(50):
        try:
            fd = os.open(path, os.O_RDONLY)
            os.close(fd)
            print("OK: open after release succeeded (attempt %d)" % (attempt + 1))
            break
        except OSError as e:
            if e.errno == errno.EMFILE:
                time.sleep(0.1)
                continue
            raise
    else:
        print("FAIL: open after release still EMFILE after 50 retries")
        sys.exit(1)
    print("All EMFILE tests passed.")

if __name__ == "__main__":
    main()
