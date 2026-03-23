//
// Starter code for CS 454/654
// You SHOULD change this file
//

#include "watdfs_client.h"

#include <algorithm>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "debug.h"
INIT_LOG

#include <utility>

#include "rpc.h"

using std::get;
using std::make_tuple;
using std::pair;
using std::string;
using std::tuple;
using std::unordered_map;
using std::unordered_set;

// FileProperties contains informaiton about all locally cached files, including
// closed ones.
// NOTE: flags being -1 means the file is closed.
// NOTE: every open file in the cache will be RDWR, but we will track which ones
// are actually readonly/writeonly at a higher level.
struct FileProperties {
 private:
  int fd;     // Will be -1 if file isn't open.
  int flags;  // Literally copying fi->flags over.
  time_t tc;  // Time at which this cache entry was last refetched from server.
  time_t tclient;  // Time at which entry was last modified (clientside).
  bool newfile;    // Will be true if we've just created the cached file, but
                   // still need to open it (which we will immediately after
                   // creating it), such as in a getattr/mknod before an open.

  bool read;
  bool write;

 public:
  void set_read(bool _read) { read = _read; }
  void set_write(bool _write) { write = _write; }
  bool is_readonly() { return (read && !write); }
  bool is_writeonly() { return (!read && write); }
  bool is_readwrite() { return (read && write); }
  bool is_writable() { return (is_writeonly() || is_readwrite()); }
  void set_fd(int _fd) { fd = _fd; }
  int get_fd() { return fd; }
  void close() { set_fd(-1); }
  bool is_open() { return fd != -1; }
  int get_flags() { return flags; }
  time_t get_tc() { return tc; }
  time_t get_tclient() { return tclient; }
  void set_tclient(time_t _tclient) { tclient = _tclient; }
  void set_tc(time_t _tc) { tc = _tc; }
  bool is_new() { return newfile == true; }
  void set_new(bool _new) { newfile = _new; }

  void set_flags(int _flags) {
    flags = _flags;
    int masked_flags = flags & O_ACCMODE;
    if (masked_flags == O_RDONLY) {
      set_read(true);
      set_write(false);
    } else if (masked_flags == O_WRONLY) {
      set_read(false);
      set_write(true);
    } else if (masked_flags == O_RDWR) {
      set_read(true);
      set_write(true);
    } else {
      DLOG("Unknown flags!");
    }
  }

  FileProperties(int _fd) : fd{_fd} {}
  FileProperties() : fd{-1} {}
};

struct GlobalState {
  const char *path_to_cache;
  time_t cache_interval;
  unordered_map<string, FileProperties> cached_files;

  GlobalState(const char *_path_to_cache, time_t _cache_interval,
              unordered_map<string, FileProperties> _cached_files)
      : path_to_cache{_path_to_cache},
        cache_interval{_cache_interval},
        cached_files{_cached_files} {}
};

// SETUP AND TEARDOWN
void *watdfs_cli_init(struct fuse_conn_info *conn, const char *path_to_cache,
                      time_t cache_interval, int *ret_code) {
  *ret_code = rpcClientInit();
  if (*ret_code) {
    DLOG("Client init failed with code %d", *ret_code);
    return nullptr;
  }

  static GlobalState gs = GlobalState(path_to_cache, cache_interval,
                                      unordered_map<string, FileProperties>());
  void *userdata = &gs;

  *ret_code = 0;
  return userdata;
}

void watdfs_cli_destroy(void *userdata) {
  DLOG("watdfs_cli_destroy called");
  userdata = nullptr;
  rpcClientDestroy();
}

// GET FILE ATTRIBUTES
int watdfs_cli_getattr_rpc(void *userdata, const char *path,
                           struct stat *statbuf) {
  // SET UP THE RPC CALL
  DLOG("watdfs_cli_getattr_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 (uint)sizeof(struct stat);  // statbuf
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

  args[0] = (void *)path;
  args[1] = (void *)statbuf;
  int ret_code = 0;
  args[2] = (void *)&ret_code;
  arg_types[3] = 0;

  // MAKE THE RPC CALL
  int rpc_ret = rpcCall((char *)"getattr", arg_types, args);

  // HANDLE THE RETURN
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("getattr rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  if (fxn_ret < 0) {
    // If the return code of watdfs_cli_getattr is negative (an error), then
    // we need to make sure that the stat structure is filled with 0s.
    // Otherwise, FUSE will be confused by the contradicting return values.
    memset(statbuf, 0, sizeof(struct stat));
  }

  delete[] args;
  return fxn_ret;
}

// CREATE, OPEN AND CLOSE
int watdfs_cli_mknod_rpc(void *userdata, const char *path, mode_t mode,
                         dev_t dev) {
  // Setup the rpc.
  DLOG("mknod_rpc client sending path: %s, mode: %d, dev: %ld", path, mode,
       dev);
  int ARG_COUNT = 4;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
  arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[4] = 0;

  args[0] = (void *)path;
  args[1] = (void *)&mode;
  args[2] = (void *)&dev;
  int ret_code = 0;
  args[3] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"mknod", arg_types, args);

  // Handle the return.
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("mknod rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  DLOG("mknod gonna return %d", fxn_ret);

  delete[] args;
  return fxn_ret;
}

int watdfs_cli_open_rpc(void *userdata, const char *path,
                        struct fuse_file_info *fi) {
  DLOG("watdfs_cli_open_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) |
                 (ARG_CHAR << 16u) | sizeof(struct fuse_file_info);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  args[0] = (void *)path;
  args[1] = (void *)fi;
  int ret_code = 0;
  args[2] = (void *)&ret_code;

  // Make the rpc (fi->fh will be populated for us).
  // Note: RPC_RET ISN'T USEFUL! ret_code is!
  int rpc_ret = rpcCall((char *)"open", arg_types, args);
  DLOG("rpc_ret for open: %d", rpc_ret);

  // Handle the return.
  int fxn_ret = 0;

  // NOTE: rpc_ret will be 0 even if the file hasn't been opened!
  // if (rpc_ret < 0) {
  //   DLOG("open rpc failed with error '%d'", rpc_ret);
  //   fxn_ret = -EINVAL;
  // }  //  No else case, since we return fxn_ret = 0 if no error.

  if (ret_code < 0) {
    DLOG("open rpc failed with error '%d'", ret_code);
    // fxn_ret = -EINVAL;
    fxn_ret = ret_code;  // changing it to return the actual code
  }  //  No else case, since we return fxn_ret = 0 if no error.

  delete[] args;
  return fxn_ret;
}

int watdfs_cli_release_rpc(void *userdata, const char *path,
                           struct fuse_file_info *fi) {
  // Called during close, but possibly asynchronously.

  // Setup the rpc.
  DLOG("watdfs_cli_release_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 sizeof(struct fuse_file_info);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  // Fill in fi->fh.
  // fi->fh = file_to_fh[std::string(path)];
  // DLOG("closing file with fh %ld", fi->fh);

  args[0] = (void *)path;
  args[1] = (void *)fi;
  int ret_code = 0;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"release", arg_types, args);

  // Handle the return.
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("open rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  delete[] args;
  return fxn_ret;
}

int watdfs_cli_truncate_rpc(void *userdata, const char *path, off_t newsize) {
  // Change the file size to newsize.

  // Setup the rpc.
  DLOG("watdfs_cli_truncate_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  args[0] = (void *)path;
  args[1] = (void *)&newsize;
  int ret_code = 0;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"truncate", arg_types, args);

  // Handle the return.
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("truncate rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  delete[] args;
  return fxn_ret;
}

int watdfs_cli_fsync_rpc(void *userdata, const char *path,
                         struct fuse_file_info *fi) {
  // Force a flush of file data.

  // Setup the rpc.
  DLOG("watdfs_cli_fsync_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 sizeof(struct fuse_file_info);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  args[0] = (void *)path;
  args[1] = (void *)fi;
  int ret_code = 0;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"fsync", arg_types, args);

  // Handle the return.
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("fsync rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  delete[] args;
  return fxn_ret;
}

// CHANGE METADATA
int watdfs_cli_utimensat_rpc(void *userdata, const char *path,
                             const struct timespec ts[2]) {
  // Change file access and modification times.

  // Setup the rpc.
  DLOG("watdfs_cli_utimensat_rpc called for '%s'", path);
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 sizeof(struct timespec[2]);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  args[0] = (void *)path;
  args[1] = (void *)ts;
  int ret_code = 0;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"utimensat", arg_types, args);

  // Handle the return.
  int fxn_ret = 0;
  if (rpc_ret < 0) {
    DLOG("utimensat rpc failed with error '%d'", rpc_ret);
    fxn_ret = -EINVAL;
  } else {
    fxn_ret = ret_code;
  }

  delete[] args;
  return fxn_ret;
}

// READ AND WRITE DATA
int watdfs_cli_read_rpc(void *userdata, const char *path, char *buf,
                        size_t size, off_t offset, struct fuse_file_info *fi) {
  // Read size amount of data at offset of file into buf.

  // Remember that size may be greater than the maximum array size of the RPC
  // library.

  // Setup the rpc.
  DLOG("watdfs_cli_read_rpc called for '%s'", path);
  int ARG_COUNT = 6;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;
  // int buflen = strlen(buf) + 1;

  // // Ensure buflen is at most size, for some reason.
  // buflen = std::min(buflen, (int)size);

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  // arg_types[1] =
  //     (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
  //     (uint)buflen;
  arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 sizeof(struct fuse_file_info);
  arg_types[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[6] = 0;

  // Note- we might attempt to read more data than MAX_ARRAY_LEN. That is, size
  // > 2^16 - 1. In this case, we need to make multiple rpc requests.
  if (size == 0) return 0;

  size_t sizeLeft = size;
  off_t curOffset = offset;
  int fxn_ret = 0;
  char *curBuf = buf;

  while (sizeLeft > 0) {
    size_t sizeToRead = std::min(sizeLeft, (size_t)MAX_ARRAY_LEN);
    sizeLeft -= sizeToRead;
    arg_types[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                   (uint)sizeToRead;

    args[0] = (void *)path;
    args[1] = (void *)curBuf;
    args[2] = (void *)&sizeToRead;
    args[3] = (void *)&curOffset;
    args[4] = (void *)fi;
    int ret_code = 0;
    args[5] = (void *)&ret_code;

    // DLOG("fi->fh in read: %d", fi->fh);

    // Make the rpc.
    int rpc_ret = rpcCall((char *)"read", arg_types, args);

    // Handle the return.
    if (rpc_ret < 0) {
      DLOG("read rpc failed with error '%d'", rpc_ret);
      delete[] args;
      return -EINVAL;
    } else {
      fxn_ret += ret_code;
    }

    // Change the offset and buf starting point for the next iteration.
    curOffset += sizeToRead;
    curBuf += sizeToRead;
  }

  delete[] args;
  return fxn_ret;
}

int watdfs_cli_write_rpc(void *userdata, const char *path, const char *buf,
                         size_t size, off_t offset, struct fuse_file_info *fi) {
  // Write size amount of data at offset of file from buf.

  // Remember that size may be greater than the maximum array size of the RPC
  // library.

  // Setup the rpc.
  DLOG("watdfs_cli_write called for '%s'", path);
  int ARG_COUNT = 6;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];
  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
  arg_types[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                 sizeof(struct fuse_file_info);
  arg_types[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[6] = 0;

  // Note- we might attempt to write more data than MAX_ARRAY_LEN. That is, size
  // > 2^16 - 1. In this case, we need to make multiple rpc requests.
  if (size == 0) return 0;

  size_t sizeLeft = size;
  off_t curOffset = offset;
  int fxn_ret = 0;
  char *curBuf = const_cast<char *>(buf);

  while (sizeLeft > 0) {
    size_t sizeToWrite = std::min(sizeLeft, (size_t)MAX_ARRAY_LEN);

    sizeLeft -= sizeToWrite;
    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                   (uint)sizeToWrite;

    args[0] = (void *)path;
    args[1] = (void *)curBuf;
    args[2] = (void *)&sizeToWrite;
    args[3] = (void *)&curOffset;
    args[4] = (void *)fi;
    int ret_code = 0;
    args[5] = (void *)&ret_code;

    DLOG("fi->fh in write: %ld", fi->fh);
    DLOG("sizeToWrite: %ld", sizeToWrite);

    // Make the rpc.
    int rpc_ret = rpcCall((char *)"write", arg_types, args);

    // Handle the return.
    if (rpc_ret < 0) {
      DLOG("write rpc failed with error '%d'", rpc_ret);
      delete[] args;
      fxn_ret = -EINVAL;
    } else {
      fxn_ret += ret_code;
    }

    // Change the offset and buf starting point for the next iteration.
    curOffset += sizeToWrite;
    curBuf += sizeToWrite;
  }

  delete[] args;
  return fxn_ret;
}

// ----------------------------------------------------------------------------
//
//
//
//
//
//
//
//
// Project 2 RPCs beyond this point.
//
//
//
//
//
//
//
//
// ----------------------------------------------------------------------------

// A new RPC to get the T_server entry associated with a server-side file.
int watdfs_cli_tserver_rpc(void *userdata, const char *path, time_t *tserver) {
  DLOG("watdfs_cli_tserver_rpc called for '%s'", path);

  // Setup the rpc.
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];

  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_OUTPUT) | (ARG_LONG << 16u);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  int fxn_ret = 0;
  int ret_code = 0;
  time_t T_server;

  args[0] = (void *)path;
  args[1] = (void *)&T_server;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"tserver", arg_types, args);

  // Handle the return.
  if (rpc_ret < 0) {
    DLOG("tserver rpc invocation failed with error '%d'", rpc_ret);
    fxn_ret = rpc_ret;
  } else if (ret_code < 0) {
    DLOG("tserver rpc failed with some other error '%d'", ret_code);
    fxn_ret = ret_code;
  } else {
    DLOG("tserver sent: '%ld'", T_server);
    *tserver = T_server;
  }

  delete[] args;
  return fxn_ret;
}

// A new RPC to indicate a file is now open in some mode on a server, or closed.
int watdfs_cli_changeentry_rpc(void *userdata, const char *path, int mode) {
  // Mode is either -1 if closed, 0 if open for readonly, 1 if open writable.
  DLOG("watdfs_cli_changeentry_rpc called for '%s'", path);

  // Setup the rpc.
  int ARG_COUNT = 3;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];

  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
  arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[3] = 0;

  int fxn_ret = 0;
  int ret_code = 0;

  args[0] = (void *)path;
  args[1] = (void *)&mode;
  args[2] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"changeentry", arg_types, args);

  // Handle the return.
  if (rpc_ret < 0) {
    DLOG("changeentry rpc invocation failed with error '%d'", rpc_ret);
    fxn_ret = rpc_ret;
  } else if (ret_code < 0) {
    DLOG("changeentry rpc failed with some other error '%d'", ret_code);
    fxn_ret = ret_code;
  } else {
    DLOG("changeentry succeeded");
  }

  delete[] args;
  return fxn_ret;
}

// A new RPC to acquire a lock, or relinquish a lock. Used before we download
// (acquire for reading) or upload (acquire for writing).
int watdfs_cli_changelock_rpc(void *userdata, const char *path, int acquire,
                              int read) {
  // acquire and read are really just bools- acquire is 1 if we're acquiring and
  // 0 if we're releasing, and read is 1 if we're acquiring a read lock, 0 if
  // we're acquiring a write lock (same for releasing).
  DLOG("watdfs_cli_changelock_rpc called for '%s'", path);

  // Setup the rpc.
  int ARG_COUNT = 4;
  void **args = new void *[ARG_COUNT];
  int arg_types[ARG_COUNT + 1];

  int pathlen = strlen(path) + 1;

  // Setup the args and their corresponding types.
  arg_types[0] =
      (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (uint)pathlen;
  arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
  arg_types[2] = (1u << ARG_INPUT) | (ARG_INT << 16u);
  arg_types[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
  arg_types[4] = 0;

  int fxn_ret = 0;
  int ret_code = 0;

  args[0] = (void *)path;
  args[1] = (void *)&acquire;
  args[2] = (void *)&read;
  args[3] = (void *)&ret_code;

  // Make the rpc.
  int rpc_ret = rpcCall((char *)"changelock", arg_types, args);

  // Handle the return.
  if (rpc_ret < 0) {
    DLOG("changelock rpc invocation failed with error '%d'", rpc_ret);
    fxn_ret = rpc_ret;
  } else if (ret_code < 0) {
    DLOG("changelock rpc failed with some other error '%d'", ret_code);
    fxn_ret = ret_code;
  } else {
    DLOG("changelock succeeded");
  }

  delete[] args;
  return fxn_ret;
}

// --------------------------------------------------------------------------
//
// Helpers.
//
// --------------------------------------------------------------------------

// download downloads a file from the server.
// After downloading, the cached file will be closed (even if the cached file
// was originally open, it will be refetched and closed).
int download(void *userdata, const char *path) {
  DLOG("download called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;
  string local_file_path = (string)gs->path_to_cache + (string)path;

  // --------------------------------------------------------------------------
  // STEP 0: Close the local file if was open (don't care about flags here).
  // --------------------------------------------------------------------------
  if (gs->cached_files.find(path) != gs->cached_files.end() &&
      gs->cached_files[path].is_open()) {
    DLOG("File was open, so we're closing!");
    ret = close(gs->cached_files[path].get_fd());
    if (ret < 0) return ret;
    gs->cached_files.erase(path);  // Erase the old entry entirely!
  }

  // --------------------------------------------------------------------------
  // STEP 1: Setup the flags to open the file at the server.
  // --------------------------------------------------------------------------
  DLOG("step 1!");
  struct fuse_file_info fi_server;
  fi_server.flags = O_RDWR;

  // --------------------------------------------------------------------------
  // STEP 2: Open the file on the server.
  // --------------------------------------------------------------------------
  DLOG("step 2!");
  ret = watdfs_cli_open_rpc(userdata, path, &fi_server);
  if (ret < 0) {
    DLOG(
        "The file likely doesn't exist on the server, so stop (we won't create "
        "it here). Ret: %d",
        ret);
    return ret;
  }

  // fi_server->fh now contains the server side fd.
  int serverside_fd = fi_server.fh;
  DLOG("serverside fd: %d", serverside_fd);

  // --------------------------------------------------------------------------
  // STEP 3: Open the local file.
  // --------------------------------------------------------------------------
  DLOG("step 3!");

  ret = open(local_file_path.c_str(), O_CREAT | O_RDWR, S_IRWXU);
  if (ret < 0) return ret;
  int local_fd = ret;
  DLOG("fd locally is: %d", local_fd);

  // --------------------------------------------------------------------------
  // STEP 4: Truncate (erase) the file at the client.
  // --------------------------------------------------------------------------
  DLOG("step 4!");
  ret = truncate(local_file_path.c_str(), 0);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 5: Get the specs of the file on the server.
  // --------------------------------------------------------------------------
  DLOG("step 5!");
  struct stat statbuf;
  ret = watdfs_cli_getattr_rpc(userdata, path, &statbuf);
  if (ret < 0) return ret;
  off_t filesize = statbuf.st_size;
  timespec atime = statbuf.st_atim;
  timespec mtime = statbuf.st_mtim;
  DLOG("size of file: %ld", filesize);

  // --------------------------------------------------------------------------
  // STEP 6: Read the server file's contents into a buffer.
  // --------------------------------------------------------------------------
  DLOG("step 6!");
  char *buf = (char *)malloc(filesize);
  buf[filesize] = 0;
  ret = watdfs_cli_read_rpc(userdata, path, buf, filesize, 0, &fi_server);
  if (ret < 0) return ret;
  DLOG("This is what we just read: `%s`", buf);

  // --------------------------------------------------------------------------
  // STEP 7: Close the server file.
  // --------------------------------------------------------------------------
  DLOG("step 7!");
  ret = watdfs_cli_release_rpc(userdata, path, &fi_server);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 8: Write the server file's contents into the local file.
  // --------------------------------------------------------------------------
  DLOG("step 8!");

  ret = write(local_fd, buf, filesize);
  if (ret < 0) return ret;

  DLOG("write was fine");

  struct timespec ts[2] = {atime, mtime};

  ret = utimensat(local_fd, local_file_path.c_str(), ts, 0);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 9: Close the local file.
  // --------------------------------------------------------------------------

  DLOG("step 9!");
  ret = close(local_fd);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 10: Create a new (closed) entry for it in our map.
  // --------------------------------------------------------------------------
  DLOG("step 10!");
  gs->cached_files[path] = FileProperties(-1);

  free(buf);
  return 0;
}

// upload uploads a local file to the server.
// We assume that the file is open before we upload it.
// Note: This is only called in release.
int upload(void *userdata, const char *path) {
  DLOG("upload called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;
  string local_file_path = (string)gs->path_to_cache + (string)path;

  // --------------------------------------------------------------------------
  // STEP 0: Some base checks.
  // --------------------------------------------------------------------------
  // If the file doesn't even exist locally, error out.
  DLOG("step 0!");
  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("File isn't even cached!");
    return -1;
  }

  if (!gs->cached_files[path].is_open()) {
    DLOG("File isn't even open!");
    return -1;
  }

  FileProperties &props = gs->cached_files[path];

  // --------------------------------------------------------------------------
  // STEP 1: Open the file on the server.
  // --------------------------------------------------------------------------
  DLOG("step 1!");
  // If the file doesn't even exist on the server, we won't do anything.
  struct fuse_file_info fi_server;
  fi_server.flags = O_WRONLY;

  ret = watdfs_cli_open_rpc(userdata, path, &fi_server);
  if (ret < 0) {
    DLOG(
        "The file likely doesn't exist on the server, so stop (we won't create "
        "it here). Ret: %d",
        ret);
    return ret;
  }
  // fi_server->fh now contains the server side fd.
  int serverside_fd = fi_server.fh;
  DLOG("serverside fd: %d", serverside_fd);

  // --------------------------------------------------------------------------
  // STEP 2: Get the size of the local file.
  // --------------------------------------------------------------------------
  DLOG("step 2!");
  struct stat statbuf;
  ret = stat(local_file_path.c_str(), &statbuf);
  if (ret < 0) return -errno;
  off_t filesize = statbuf.st_size;
  timespec atime = statbuf.st_atim;
  timespec mtime = statbuf.st_mtim;
  DLOG("size of local file: %ld", filesize);

  // --------------------------------------------------------------------------
  // STEP 3: Read the local file's contents in a buffer.
  // --------------------------------------------------------------------------
  DLOG("step 3!");
  char *buf = (char *)malloc(filesize);

  ret = pread(props.get_fd(), buf, filesize, 0);
  if (ret < 0) {
    DLOG("error while preading!");
    DLOG("fd: %d", props.get_fd());
    DLOG("filesize: %ld", filesize);
    DLOG("errno: %d", errno);
    return ret;
  }
  DLOG("This is what we just read: `%s`", buf);

  // --------------------------------------------------------------------------
  // STEP 4: Truncate (erase) the server file.
  // --------------------------------------------------------------------------
  DLOG("step 4!");
  ret = watdfs_cli_truncate_rpc(userdata, path, 0);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 5: Write buf to the server file.
  // --------------------------------------------------------------------------
  DLOG("step 5!");
  struct fuse_file_info server_fi;
  server_fi.fh = serverside_fd;

  ret = watdfs_cli_write_rpc(userdata, path, buf, filesize, 0, &server_fi);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 6: Update the server file's metadata (a/m times).
  // --------------------------------------------------------------------------
  DLOG("step 6!");

  struct timespec ts[2];
  ts[0] = atime;
  ts[1] = mtime;

  ret = watdfs_cli_utimensat_rpc(userdata, path, ts);
  if (ret < 0) return ret;

  // --------------------------------------------------------------------------
  // STEP 7: Close the server file.
  // --------------------------------------------------------------------------
  DLOG("step 7!");
  ret = watdfs_cli_release_rpc(userdata, path, &server_fi);
  if (ret < 0) return ret;

  free(buf);
  return 0;
}

// Determine if the file indicated by path is still fresh.
// This is if T-Tc < t, or T_client == T_server.
int is_fresh(void *userdata, const char *path) {
  DLOG("is_fresh called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;

  // If the file isn't even open, then we shouldn't be doing any freshness
  // checks on it.
  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("File isn't even open...");
    return -1;
  }

  FileProperties &props = gs->cached_files[path];

  time_t T = time(0);
  time_t Tc = props.get_tc();

  DLOG("T (current time): %ld", T);
  DLOG("Tc: %ld", Tc);
  DLOG("Cache interval: %ld", gs->cache_interval);

  if (T - Tc < gs->cache_interval) {
    return true;
  }

  DLOG("Freshness first case failed...");

  time_t T_client = props.get_tclient();

  time_t T_server;
  ret = watdfs_cli_tserver_rpc(userdata, path, &T_server);
  if (ret < 0) return ret;

  DLOG("T_client: %ld", T_client);
  DLOG("T_server: %ld", T_server);

  if (T_client == T_server) {
    return true;
  }

  DLOG("Freshness both cases failed...");

  return false;
}

// --------------------------------------------------------------------------
//
// open.
//
// --------------------------------------------------------------------------

int watdfs_cli_open(void *userdata, const char *path,
                    struct fuse_file_info *fi) {
  DLOG("watdfs_cli_open called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;
  string local_file_path = (string)gs->path_to_cache + (string)path;

  if (gs->cached_files.find(path) != gs->cached_files.end() &&
      gs->cached_files[path].is_open()) {
    DLOG("opening an already open file!");
    return -EMFILE;
  }

  // We must redownload if the file isn't cached, or if the file is cached and
  // not open, but isn't fresh.
  if (gs->cached_files.find(path) == gs->cached_files.end() ||
      !is_fresh(userdata, path)) {
    DLOG("File isn't cached or file is outdated- must download first.");
    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 1);
    if (ret < 0) return ret;

    ret = download(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 1);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;
  }

  int flags = fi->flags & O_ACCMODE;

  int mode = -1;
  if (flags == O_RDONLY) {
    DLOG("Opening a readonly file!");
    mode = 0;
  } else {
    DLOG("Opening a writable file!");
    mode = 1;
  }

  // Before we open locally, tell the server we're going to open in the
  // specified mode and see if we're allowed.
  ret = watdfs_cli_changeentry_rpc(userdata, path, mode);
  if (ret < 0) return ret;  // We might return -EACCES here.

  // Open the file (always open with O_RDWR, but keep track of real flags).
  ret = open(local_file_path.c_str(), O_RDWR, S_IRWXU);
  if (ret < 0) return ret;

  DLOG("fd is now: %d", ret);
  fi->fh = ret;

  gs->cached_files[path] = FileProperties(ret);
  FileProperties &props = gs->cached_files[path];

  // Set the flags.
  DLOG("setting flags: %d", fi->flags);
  props.set_flags(fi->flags);
  DLOG("Readonly: %d", props.is_readonly());
  DLOG("Writeonly: %d", props.is_writeonly());
  DLOG("ReadWrite: %d", props.is_readwrite());
  DLOG("Writable: %d", props.is_writable());

  // Fetch T_server from the server and set T_client to it.
  time_t tserver;
  ret = watdfs_cli_tserver_rpc(userdata, path, &tserver);
  if (ret < 0) return ret;
  DLOG("getting tserver was fine, %ld", tserver);
  gs->cached_files[path].set_tclient(tserver);
  gs->cached_files[path].set_tc(tserver);

  return 0;
}

// --------------------------------------------------------------------------
//
// close.
//
// --------------------------------------------------------------------------

int watdfs_cli_release(void *userdata, const char *path,
                       struct fuse_file_info *fi) {
  DLOG("watdfs_cli_release called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;

  DLOG("fi->flags: %d", fi->flags);

  // If we're closing a file that doesn't exist / isn't open, error.
  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("Closing a file that doesn't exist, bad!.");
    return -1;
  }

  // Tell the server we've closed this file.
  ret = watdfs_cli_changeentry_rpc(userdata, path, -1);
  if (ret < 0) return ret;

  // We shouldn't have to worry about the file's new state, this should be false
  // since the file is open.
  FileProperties &props = gs->cached_files[path];

  // If we're releasing a writable file, we need to commit to the server
  // (7.2.5).
  if (props.is_writable()) {
    DLOG("File is writable!");

    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 0);
    if (ret < 0) return ret;

    ret = upload(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 0);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;
  }

  DLOG("Everything went well, now we're closing the local file.");

  // Update the file registry to close it.
  props.close();
  // gs->cached_files.erase(path);

  return 0;
}

// --------------------------------------------------------------------------
//
// getattr.
//
// --------------------------------------------------------------------------

int watdfs_cli_getattr(void *userdata, const char *path, struct stat *statbuf) {
  DLOG("watdfs_cli_getattr called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  int ret = 0;
  string local_file_path = (string)gs->path_to_cache + (string)path;

  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("FILE ISN'T CACHED FOR GETATTR, NEEDS TO BE CACHED!");

    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 1);
    if (ret < 0) return ret;

    ret = download(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 1);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;
  }

  DLOG("Continuing with watdfs_cli_getattr");

  FileProperties &props = gs->cached_files[path];

  // If the file is read only and expired, refetch.
  if (props.is_open() && props.is_readonly() && !is_fresh(userdata, path)) {
    DLOG("File expired, refetching!");

    int flags = props.get_flags();

    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 1);
    if (ret < 0) return ret;

    ret = download(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 1);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;

    struct fuse_file_info fi;
    fi.flags = flags;

    ret = watdfs_cli_open(userdata, path, &fi);
    if (ret < 0) return ret;
  }

  // Now, we know that it exists locally, we can get its attributes.
  DLOG("full path: %s", local_file_path.c_str());

  ret = stat(local_file_path.c_str(), statbuf);
  if (ret < 0) return -errno;

  return 0;
}

// --------------------------------------------------------------------------
//
// mknod.
//
// --------------------------------------------------------------------------

int watdfs_cli_mknod(void *userdata, const char *path, mode_t mode, dev_t dev) {
  DLOG("watdfs_cli_mknod called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // Make the inode on the server.
  ret = watdfs_cli_mknod_rpc(userdata, path, S_IRUSR | S_IWUSR | mode, dev);
  if (ret < 0) return ret;

  return 0;
}

// --------------------------------------------------------------------------
//
// truncate.
//
// --------------------------------------------------------------------------

int watdfs_cli_truncate(void *userdata, const char *path, off_t newsize) {
  DLOG("watdfs_cli_truncate called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // If the file is already open.
  if (gs->cached_files.find(path) != gs->cached_files.end()) {
    if (gs->cached_files[path].is_readonly()) {
      DLOG("Trying to write to a readonly file!");
      return -EMFILE;
    }

    DLOG("file isn't readonly");

    ret = truncate(local_file_path.c_str(), newsize);
    if (ret < 0) return ret;

    DLOG("truncate was fine");

    // See if we need to write back to server.
    if (is_fresh(userdata, path)) {
      DLOG("File is still fresh, so no need to write back.");
      return 0;
    }

    // Otherwise, write the data back to the server, and update T_client.
    // We don't release it at this point.
    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 0);
    if (ret < 0) return ret;

    ret = upload(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 0);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;

    time_t tserver;
    ret = watdfs_cli_tserver_rpc(userdata, path, &tserver);
    if (ret < 0) return ret;
    gs->cached_files[path].set_tclient(tserver);
    gs->cached_files[path].set_tc(tserver);

    return 0;
  }

  // If the file isn't open- download it, open it, write to it, upload it, close
  // it.

  return 0;
}

// --------------------------------------------------------------------------
//
// utimensat.
//
// --------------------------------------------------------------------------

int watdfs_cli_utimensat(void *userdata, const char *path,
                         const struct timespec ts[2]) {
  DLOG("watdfs_cli_utimensat called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // If the file is already open.
  if (gs->cached_files.find(path) != gs->cached_files.end()) {
    if (gs->cached_files[path].is_readonly()) {
      DLOG("Trying to write to a readonly file!");
      return -EMFILE;
    }

    DLOG("file isn't readonly");

    ret = utimensat(gs->cached_files[path].get_fd(), local_file_path.c_str(),
                    ts, 0);
    if (ret < 0) return ret;

    DLOG("utimensat was fine");

    // See if we need to write back to server.
    if (is_fresh(userdata, path)) {
      DLOG("File is still fresh, so no need to write back.");
      return 0;
    }

    // Otherwise, write the data back to the server, and update T_client.
    // We don't release it at this point.
    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 0);
    if (ret < 0) return ret;

    ret = upload(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 0);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;
    time_t tserver;
    ret = watdfs_cli_tserver_rpc(userdata, path, &tserver);
    if (ret < 0) return ret;
    gs->cached_files[path].set_tclient(tserver);
    gs->cached_files[path].set_tc(tserver);

    return 0;
  }

  // If the file isn't open- download it, open it, write to it, upload it, close
  // it.

  return 0;
}

// --------------------------------------------------------------------------
//
// fsync.
//
// --------------------------------------------------------------------------

int watdfs_cli_fsync(void *userdata, const char *path,
                     struct fuse_file_info *fi) {
  DLOG("watdfs_cli_fsync called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // If the file is already open.
  if (gs->cached_files.find(path) != gs->cached_files.end()) {
    if (gs->cached_files[path].is_readonly()) {
      DLOG("Trying to write to a readonly file!");
      return -EMFILE;
    }

    DLOG("file isn't readonly");

    // Write back to the client immediately.
    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 0);
    if (ret < 0) return ret;

    ret = upload(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 0);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;

    // Open the server file.
    struct fuse_file_info fi;
    ret = watdfs_cli_open_rpc(userdata, path, &fi);
    if (ret < 0) return ret;
    DLOG("opening server file was fine.");

    // Fsync on the server too through an rpc.
    ret = watdfs_cli_fsync_rpc(userdata, path, &fi);
    if (ret < 0) return ret;
    DLOG("fsyncing server file was fine");

    // Close the server file.
    ret = watdfs_cli_release_rpc(userdata, path, &fi);
    if (ret < 0) return ret;
    DLOG("releasing server file was fine");

    time_t tserver;
    ret = watdfs_cli_tserver_rpc(userdata, path, &tserver);
    if (ret < 0) return ret;
    gs->cached_files[path].set_tclient(tserver);
    gs->cached_files[path].set_tc(tserver);

    return 0;
  }

  // If the file is closed.

  return 0;
}

// --------------------------------------------------------------------------
//
// read.
//
// --------------------------------------------------------------------------

int watdfs_cli_read(void *userdata, const char *path, char *buf, size_t size,
                    off_t offset, struct fuse_file_info *fi) {
  DLOG("watdfs_cli_read called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // File must be open to read.
  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("File not even open!");
    return -EMFILE;
  }

  FileProperties &props = gs->cached_files[path];

  bool downloaded = false;
  if (props.is_readonly()) {
    DLOG("Reading a readonly file.");
    if (!is_fresh(userdata, path)) {
      DLOG("Cached file isn't fresh anymore, must redownload.");
      ret = watdfs_cli_changelock_rpc(userdata, path, 1, 1);
      if (ret < 0) return ret;

      ret = download(userdata, path);  // Closes the file.

      int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 1);
      if (ret2 < 0) return ret2;

      if (ret < 0) return ret;

      downloaded = true;
    }
  }

  // If we downloaded the file, we need to reopen it.
  if (downloaded) {
    watdfs_cli_open(userdata, path, fi);
  }

  DLOG("fd to read: %d", props.get_fd());
  DLOG("amount to read: %ld", size);

  ret = pread(props.get_fd(), buf, size, offset);

  if (ret < 0) return ret;
  DLOG("here's what we read: %s", buf);
  int amtread = ret;

  return amtread;
}

// ----------------------------------------------------------------------------
//
// Write.
//
// ----------------------------------------------------------------------------

int watdfs_cli_write(void *userdata, const char *path, const char *buf,
                     size_t size, off_t offset, struct fuse_file_info *fi) {
  DLOG("watdfs_cli_write called!");
  GlobalState *gs = static_cast<GlobalState *>(userdata);
  string local_file_path = (string)gs->path_to_cache + (string)path;
  int ret = 0;

  // File must be open to write.
  if (gs->cached_files.find(path) == gs->cached_files.end()) {
    DLOG("File not even open!");
    return -EMFILE;
  }

  FileProperties &props = gs->cached_files[path];

  if (props.is_readonly()) {
    DLOG("Writing to a readonly file.");
    return -EMFILE;
  }

  ret = pwrite(props.get_fd(), buf, size, offset);
  if (ret < 0) return ret;
  int amtwritten = ret;

  // If the file isn't fresh anymore, write it back.
  if (!is_fresh(userdata, path)) {
    ret = watdfs_cli_changelock_rpc(userdata, path, 1, 0);
    if (ret < 0) return ret;

    ret = upload(userdata, path);

    int ret2 = watdfs_cli_changelock_rpc(userdata, path, 0, 0);
    if (ret2 < 0) return ret2;

    if (ret < 0) return ret;

    time_t tserver;
    ret = watdfs_cli_tserver_rpc(userdata, path, &tserver);
    props.set_tc(tserver);
    props.set_tclient(tserver);
  }

  return amtwritten;
}
