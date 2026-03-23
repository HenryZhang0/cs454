# WatDFS P2 test suite

Tests follow the assignment testing sections (P1-P2 Spec §6.3, §7.5) and evaluation criteria (§6.5, §7.7).

## Requirements

- **FUSE**: Tests must run on a host where FUSE mount is permitted (e.g. `linux.student.cs.uwaterloo.ca`). If you see `mount failed: Operation not permitted`, run these tests on the student environment.
- Use `/tmp/$USER/` for server, cache, and mount directories (not home directory).

## Scripts

- **`run_basic.sh`** – Basic functionality (P1 + P2):
  - touch, echo, cat, stat (getattr)
  - truncate, write/read, getattr when file not open
  - Uses one terminal: starts server and client in background, then runs commands on the mount.

- **`run_concurrent.sh`** – Two clients (P2 §7.7):
  - Same `SERVER_ADDRESS` / `SERVER_PORT`, different cache and mount per client
  - Client 1 creates/writes a file; Client 2 reads it (concurrent readers)
  - Writer exclusion (second writer gets EACCES) is best checked with a small C/Python program that checks errno

- **`test_emfile.py`** – EMFILE and async release (§7.2.6):
  - Same client opens same file twice → second open must get `EMFILE`
  - After close, open with retry until success (release is async)

## How to run

**Option A – Single script (basic)**

```bash
cd /path/to/p2
bash tests/run_basic.sh
```

**Option B – Manual (3–4 terminals)**

1. **Terminal 1 – Server**
   ```bash
   mkdir -p /tmp/$USER/p2_server
   ./watdfs_server /tmp/$USER/p2_server
   # Use printed SERVER_ADDRESS and SERVER_PORT
   ```

2. **Terminal 2 – Client**
   ```bash
   export SERVER_ADDRESS=... SERVER_PORT=...
   export CACHE_INTERVAL_SEC=5
   mkdir -p /tmp/$USER/p2_cache /tmp/$USER/p2_mount
   ./watdfs_client -s -f -o direct_io /tmp/$USER/p2_cache /tmp/$USER/p2_mount
   ```

3. **Terminal 3 – Tests**
   ```bash
   touch /tmp/$USER/p2_mount/myfile.txt
   echo "CS454 is fun" > /tmp/$USER/p2_mount/myfile.txt
   cat /tmp/$USER/p2_mount/myfile.txt
   stat /tmp/$USER/p2_mount/myfile.txt
   ```

4. **Terminal 4 (optional) – Second client for concurrent tests**
   ```bash
   export SERVER_ADDRESS=... SERVER_PORT=... CACHE_INTERVAL_SEC=5
   mkdir -p /tmp/$USER/p2_cache2 /tmp/$USER/p2_mount2
   ./watdfs_client -s -f -o direct_io /tmp/$USER/p2_cache2 /tmp/$USER/p2_mount2
   # Then from terminal 3: cat /tmp/$USER/p2_mount2/... etc.
   ```

**EMFILE test (server and one client already running):**

```bash
export SERVER_ADDRESS=... SERVER_PORT=... CACHE_INTERVAL_SEC=5
python3 tests/test_emfile.py /tmp/$USER/p2_cache /tmp/$USER/p2_mount
```

## Unmount

```bash
fusermount -u /tmp/$USER/p2_mount
# and if second client: fusermount -u /tmp/$USER/p2_mount2
```

## Comparison with example

To compare behaviour with the provided example without copying code:

1. Run the same bash commands (touch, echo, cat, stat) on the example client’s mount and on your mount.
2. Compare return values and file contents; check logs (`watdfs.log`, `rpc_client.log`, `rpc_server.log`) for differences.
