# CS454/654 Assignment 2 — Plan (WatDFS P2)

## What This Assignment Is About

**P1 (done):** WatDFS was "remote access" — every FUSE call (getattr, open, read, write, etc.) was turned into an RPC to the server. The server did the real syscalls. No file data lived on the client.

**P2 (this):** WatDFS switches to an **upload/download** model. When you open a file, the client **downloads** a copy from the server into a local cache directory. All reads and writes happen against that local copy. When you close the file (or when a timeout says the cache might be stale), the client **uploads** the file back to the server. So:

- Fewer RPCs for repeated reads/writes (data is local).
- You must implement **client-side caching** (files on disk in `path_to_cache`), **timeout-based freshness** (use cache only if still "fresh"), **mutual exclusion** so only one client can write a file at a time (server) and so the same client can't open the same file twice (client), and **atomic transfers** so a reader never sees half-updated data (use lock/unlock RPCs with the provided reader-writer lock on the server).

You also submit a **system manual** (MANUAL.pdf, ~3–4 pages) describing design, unimplemented parts, error codes, and at least two test scenarios.

---

## Implementation Order (Spec Section 7.2)

Follow the suggested order: (1) file transfer, (2) mutual exclusion, (3) timeout caching. Other behavior (getattr/truncate/mknod/utimensat when file open/closed, fsync, release flushing) is layered on top.

### Phase 1 — Client state and init

- In `watdfs_cli_init`: store `path_to_cache` and `cache_interval` in a struct, return it as `userdata`. Allocate it (e.g. `new`), set `ret_code` appropriately.
- In `watdfs_cli_destroy`: free `userdata` and any stored strings if copied.

### Phase 2 — File transfer (server → client)

- **Server:** No new RPCs yet; existing getattr/read/truncate/write stay. Server still does syscalls on its directory only.
- **Client open flow:**
  - Map FUSE path to a **cache path** (e.g. `path_to_cache + path`; normalize so no `//` or leading slash issues).
  - If file doesn't exist on server: with O_CREAT create empty file on server (mknod or open with O_CREAT semantics), then "download" (truncate local, read from server in chunks, write to local).
  - If file exists on server: truncate local cache file, getattr (size), read file from server in chunks, write to local. Then open the **local** file with the original FUSE flags (O_RDONLY/O_WRONLY/O_RDWR) and store fd (and any needed metadata) in `fi->fh` or in a structure pointed to by it.
- Track per-file metadata at client: at least local fd, path, and whether open for read or write (from flags & O_ACCMODE). You need this for mutual exclusion and freshness.
- **Releasing:** On release, close the local fd only for now; do not delete the cache file. Do not upload yet if we haven’t added lock/unlock.

### Phase 3 — Atomic transfers (lock/unlock RPCs)

- **Server:** Add a global (or per-path) `rw_lock_t` and a structure that maps path → lock or a single lock per path. Include `rw_lock.cpp` in the server Makefile.
- Implement two new RPCs: **lock(path, mode)** and **unlock(path, mode)**. Mode is read or write (e.g. int: 0 = read, 1 = write). Server: `rw_lock_lock(..., mode)` before starting a transfer, `rw_lock_unlock(..., mode)` when done. For "transfer from server to client" the client calls lock(path, read), then does getattr+read (or a dedicated "download" RPC built from existing calls), then unlock(path, read). For "transfer from client to server" the client calls lock(path, write), then writes file to server (truncate + write in chunks, or a dedicated "upload" RPC), then unlock(path, write).
- **Client:** In open, before downloading: call lock(path, read). After last read of the file from server: call unlock(path, read). In release (and later when flushing after write): before uploading, call lock(path, write); after upload, call unlock(path, write).

### Phase 4 — Mutual exclusion

- **Server:** Maintain a map (e.g. `std::map<std::string, int>` or similar) from path → open count or a status (e.g. "open for read" count, "open for write" 0/1). In the **open** handler: if the request is for write (mode & O_WRONLY or O_RDWR), check if any client already has that file open for write; if yes, return -EACCES. When a client opens for write, mark the file as "open for write". In **release**: when the client closes a file it had open for write, clear the "open for write" flag. Use a mutex (or the rw_lock) to protect this map. Multiple readers allowed; only one writer.
- **Client:** Before doing the server open (and transfer), check your own state: if this client already has this path open (e.g. in a set or map of open paths), return -EMFILE. -EMFILE has precedence over -EACCES (check client-side first). When release completes, remove the path from the "open" set. Because release is asynchronous, "open" state must remain until release has actually finished (so a subsequent open that happens before release completes still gets -EMFILE; tests will retry on EMFILE).

### Phase 5 — Timeout-based freshness and write-back

- **Metadata:** For each open file at the client, store: Tc (last validation time), T_client (mtime of local cache file when we last validated or wrote), T_server (mtime from server when we last checked). cache_interval = t (seconds).
- **Read path (file open read-only):** Before serving a read, check freshness at time T = now: (i) (T - Tc) < t, or (ii) T_client == T_server (fetch T_server via getattr RPC). If (i) holds, use cache. If (i) fails, fetch T_server; if T_server == T_client, update Tc = T and use cache. If T_server != T_client, re-download file (lock(read), transfer, unlock(read)), set T_client = T_server, Tc = T, then serve from cache.
- **Write path (file open for write):** Writes go to the local file (write syscall to cache). At the **end** of each write/truncate call, check freshness: (T - Tc) < t or T_client == T_server. If not fresh, synchronously upload file to server (lock(write), upload, unlock(write)), set T_server = T_client, Tc = T. On **release** (write mode): always upload to server, then close server and client fds, unlock, clear client open state.
- **fsync:** If open for write: upload to server immediately, update T_server and Tc. If open read-only: return error (e.g. -EINVAL or -EBADF per spec "If the file is opened in read only mode, return an error").

### Phase 6 — getattr, truncate, mknod, utimensat (Section 7.1.6)

- **File not open:** Open and transfer from server (create if needed), perform operation **locally** (on cache file), for write calls upload back to server, then close (both server and client sides). So: getattr → stat local cache; truncate → truncate local then upload; mknod → create locally and on server as needed; utimensat → set times on local file, then upload (or at least update server mtime if you have an RPC for that).
- **File already open:**  
  - Read-only open: only "read" calls allowed; do freshness check before reads as above. Write calls (truncate, mknod, utimensat modifying file) → return -EMFILE.  
  - Write open: read calls (getattr) don’t do freshness (no server updates due to write exclusion). Write calls do freshness at end of op as usual; if not fresh, upload then continue.

Implement these once open/read/write/release/fsync and locking are solid.

### Phase 7 — Release async and EMFILE

- Release is asynchronous: the application’s close() can return before watdfs_cli_release finishes. So "file is still open" at the client must include "release has not completed yet". Option: keep the path in the "open" set when release is called, and remove it only when the upload and server release (and unlock) have finished. Then any open() for the same path before that gets -EMFILE. No busy-wait in library code; tests may loop on EMFILE in their own code.

---

## Manual (MANUAL.pdf) — Write Alongside Code

Write sections as you implement. Spec Section 7.3:

1. **Design choices**
   - Steps to copy file server → client and client → server (which RPCs, lock/unlock order).
   - How transfers are atomic (lock(read) for download, lock(write) for upload; rw_lock usage).
   - How you test cache invalidation (freshness: T - Tc >= t and T_server != T_client triggers re-fetch).
   - Mutual exclusion: client (set of open paths, -EMFILE), server (map path → writer, -EACCES).

2. **Unimplemented / how you’d finish**
   - List anything not done; describe concrete steps to complete it.

3. **Error codes**
   - Table or list: which your code returns beyond those from syscalls (e.g. -EACCES, -EMFILE, -EINVAL for fsync read-only).

4. **Two test scenarios**
   - E.g. (1) open file, write, close, open again on another client, read — verify content and mutual exclusion. (2) open read-only, wait past cache_interval, have another client write the file, then read — verify re-fetch and freshness.

Keep wording direct; no filler. Use "we" or passive voice as you prefer for a report.

---

## Code and Comment Style (No AI Giveaways)

- **Comments:** Only where necessary: non-obvious invariants, mapping from spec (e.g. "7.1.3: same client double open"). No block comments above every function; no "This function does X" on every helper.
- **Names:** Normal identifiers: `cache_path`, `open_files`, `fd`, `mtime`, `last_validation`. Avoid names like `performFileTransferOrchestration`, `cacheInvalidationPredicate`.
- **Structure:** Small helpers (e.g. `get_cache_path(userdata, path)`, `is_fresh(...)`, `download_file(...)`, `upload_file(...)`) are fine. Don’t over-abstract into layers of "managers" or "handlers."
- **Errors:** Return -errno or the specified codes (-EACCES, -EMFILE); no extra logging in production paths beyond what’s needed for your own debugging (DLOG is fine during dev; can be disabled).
- **Spec:** Follow spec wording for return values and conditions; don’t paraphrase in comments in a way that sounds like documentation generation.

---

## Files to Touch

| File | Changes |
|------|--------|
| watdfs_client.cpp | userdata with path_to_cache, cache_interval; open → download with lock/unlock; release → upload then unlock; track open set; freshness in read/write/truncate; getattr/truncate/mknod/utimensat for open/closed cases; fsync flush or error. |
| watdfs_server.cpp | Track open-for-write per path; open returns -EACCES if already open for write; release clears writer; add lock(path, mode) and unlock(path, mode) RPCs using rw_lock; link rw_lock. |
| Makefile | Add rw_lock.cpp to server object list. |
| MANUAL.pdf | Written as above; submit to Crowdmark. |

---

## Checklist Before Submit

- [ ] make clean && make all on linux.student.cs.uwaterloo.ca.
- [ ] Server: only one writer per file; multiple readers; lock/unlock RPCs use rw_lock.
- [ ] Client: -EMFILE on same file open twice (including before release done); -EACCES from server passed through.
- [ ] Cache in path_to_cache; operations on local files (real write/read syscalls); CACHE_INTERVAL_SEC used as t.
- [ ] Freshness: (T - Tc) < t or T_client == T_server; re-fetch when stale; Tc/T_client/T_server updated as in spec.
- [ ] fsync: flush to server when write mode; error when read-only.
- [ ] release: always flush to server when write mode; file stays in cache; release async handled so open returns EMFILE until release completes.
- [ ] MANUAL.pdf: design, unimplemented, error codes, two tests.
- [ ] Zip: watdfs_client.cpp, watdfs_server.cpp, watdfs_client.h, rpc.h, debug.h, Makefile (and any new .cpp/.h you add). MANUAL.pdf separate to Crowdmark.

---

## Reference (Skill)

The project skill at `.cursor/skills/watdfs-p2/SKILL.md` summarizes layout, build, RPC pattern, and P2/P3 notes. Use it for quick lookup while coding; this plan is the single place for P2 execution order and manual outline.
