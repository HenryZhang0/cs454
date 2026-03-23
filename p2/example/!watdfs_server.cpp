//
// Starter code for CS 454/654
// You SHOULD change this file
//

#include "debug.h"
#include "rpc.h"
INIT_LOG

#include <dirent.h>
#include <errno.h>
#include <fuse.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

#include "rw_lock.h"

// Note: All functions here return 0. If there's an error, we indicate it in
// ret, which is one of the void** args.

// Keeping the server directory as a static global variable.
pthread_mutex_t server_persist_dir_mutex;
static char *server_persist_dir = nullptr;

// Keep track of the file=>fh association on the server too, for utimensat.
pthread_mutex_t file_to_fh_mutex;
static std::unordered_map<std::string, int> file_to_fh;

// Keep track of opened/closed file modes in a map.
pthread_mutex_t entry_modes_mutex;
static std::unordered_map<std::string, int> entry_modes;

// Keep track of what's coming to and from the server with rw locks.
static std::unordered_map<std::string, rw_lock*> entry_locks;

char *get_full_path(char *short_path) {
  int short_path_len = strlen(short_path);
  int dir_len = strlen(server_persist_dir);
  int full_len = dir_len + short_path_len + 1;

  char *full_path = (char *)malloc(full_len);

  // First fill in the directory.
  strcpy(full_path, server_persist_dir);
  // Then append the path.
  strcat(full_path, short_path);
  DLOG("Full path: %s\n", full_path);

  return full_path;
}

// The server implementation of getattr.
int watdfs_getattr(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  struct stat *statbuf = (struct stat *)args[1];
  int *ret = (int *)args[2];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = stat(full_path, statbuf);

  if (sys_ret < 0) {
    *ret = -errno;
  }

  free(full_path);

  DLOG("Returning code: %d", *ret);
  return 0;
}

// The server implementation of mknod.
int watdfs_mknod(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  mode_t mode = *(mode_t *)args[1];
  dev_t dev = *(dev_t *)args[2];
  int *ret = (int *)args[3];

  DLOG("mknod server received path: %s, mode: %d, dev: %ld", short_path, mode,
       dev);

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = mknod(full_path, mode, dev);
  if (sys_ret < 0) {
    *ret = -errno;
  }

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

// The server implementation of open.
int watdfs_open(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
  int *ret = (int *)args[2];

  char *full_path = get_full_path(short_path);
  *ret = 0;
  int flags = fi->flags;

  DLOG("fi->flags: %d", fi->flags);

  int sys_ret = open(full_path, flags, S_IRWXU);
  DLOG("fd opened serverside is %d", sys_ret);
  if (sys_ret < 0) {
    *ret = -errno;
  } else {
    // The return value of open is the server-side fh, so we map it to the
    // full path of the file to keep track of it while closing.
    // We don't set ret to anything on success.
    pthread_mutex_lock(&file_to_fh_mutex);
    file_to_fh[std::string(short_path)] = sys_ret;
    pthread_mutex_unlock(&file_to_fh_mutex);
    fi->fh = sys_ret;
  }

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

// The server implementation of release.
int watdfs_release(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
  int *ret = (int *)args[2];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = close(fi->fh);
  if (sys_ret < 0) {
    *ret = -errno;
  }

  pthread_mutex_lock(&file_to_fh_mutex);
  file_to_fh.erase(std::string(short_path));
  pthread_mutex_unlock(&file_to_fh_mutex);

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

// The server implementation of utimensat.
int watdfs_utimensat(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  const struct timespec *ts = (const struct timespec *)args[1];
  int *ret = (int *)args[2];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret =
      utimensat(file_to_fh[std::string(short_path)], full_path, ts, 0);
  if (sys_ret < 0) {
    *ret = -errno;
  }
  DLOG("ts[0].tv_sec: %ld", ts[0].tv_sec);
  DLOG("ts[1].tv_sec: %ld", ts[1].tv_sec);

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

int watdfs_read(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  char *buf = (char *)args[1];
  size_t *size = (size_t *)args[2];
  off_t *offset = (off_t *)args[3];
  struct fuse_file_info *fi = (struct fuse_file_info *)args[4];
  int *ret = (int *)args[5];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = pread(fi->fh, buf, *size, *offset);
  if (sys_ret < 0) {
    *ret = -errno;
  } else {
    *ret = sys_ret;  // On success, ret is the number of bytes read.
  }

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

int watdfs_write(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  char *buf = (char *)args[1];
  size_t *size = (size_t *)args[2];
  off_t *offset = (off_t *)args[3];
  struct fuse_file_info *fi = (struct fuse_file_info *)args[4];
  int *ret = (int *)args[5];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = pwrite(fi->fh, buf, *size, *offset);
  if (sys_ret < 0) {
    *ret = -errno;
  } else {
    *ret = sys_ret;  // On success, ret is the number of bytes written.
  }

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

int watdfs_truncate(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  off_t *newsize = (off_t *)args[1];
  int *ret = (int *)args[2];

  DLOG("newsize: %ld", *newsize);

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = truncate(full_path, *newsize);
  if (sys_ret < 0) {
    *ret = -errno;
  }

  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

int watdfs_fsync(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
  int *ret = (int *)args[2];

  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = fsync(fi->fh);
  if (sys_ret < 0) {
    *ret = -errno;
  }
  free(full_path);
  DLOG("Returning code: %d", *ret);
  return 0;
}

// This version of tserver just checks the directory directly.
int watdfs_tserver(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  time_t *tserver = (time_t *)args[1];
  int *ret = (int *)args[2];

  *ret = 0;

  struct stat statbuf;
  char *full_path = get_full_path(short_path);
  *ret = 0;

  int sys_ret = stat(full_path, &statbuf);
  if (sys_ret < 0) {
    DLOG("ok, file actually doesnt exist");
    return sys_ret;
  }

  *tserver = statbuf.st_mtim.tv_sec;
  DLOG("T_server for %s is %ld", short_path, *tserver);

  DLOG("Returning code: %d", *ret);
  free(full_path);
  return 0;
}

// changeentry changes the entry_modes map to keep track of what's
// opened/closed.
int watdfs_changeentry(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  int *mode = (int *)args[1];
  int *ret = (int *)args[2];

  int passedmode = *mode;

  *ret = 0;

  if (passedmode != -1 && passedmode != 0 && passedmode != 1) {
    DLOG("Invalid mode passed: %d", passedmode);
    *ret = -1;
    return 0;
  }

  int newmode = -1;

  if (entry_modes.find(std::string(short_path)) != entry_modes.end()) {
    DLOG("Entry already exists");
    int cur_mode = entry_modes[std::string(short_path)];

    if (cur_mode == -1) {
      if (passedmode == -1) newmode = -1;
      if (passedmode == 0) newmode = 0;
      if (passedmode == 1) newmode = 1;

    } else if (cur_mode == 0) {
      if (passedmode == -1) newmode = -1;
      if (passedmode == 0) newmode = 0;
      if (passedmode == 1) newmode = 1;

    } else if (cur_mode == 1) {
      if (passedmode == -1) newmode = -1;
      if (passedmode == 0) newmode = 1;
      if (passedmode == 1) {
        DLOG(
            "A client tried to open a file writably, but it was already "
            "writable by someone else.");
        *ret = -EACCES;
      }
    }
  } else {
    DLOG("mode wasn't previously set");
    newmode = passedmode;
  }

  pthread_mutex_lock(&entry_modes_mutex);
  entry_modes[std::string(short_path)] = newmode;
  pthread_mutex_unlock(&entry_modes_mutex);

  DLOG("Mode for %s is now %d", short_path, newmode);
  DLOG("Returning code: %d", *ret);
  return 0;
}

// changelock either acquires or relinquishes a rw lock associated with a
// particular file.
int watdfs_changelock(int *argTypes, void **args) {
  char *short_path = (char *)args[0];
  int *acquire = (int *)args[1];
  int *read = (int *)args[2];
  int *ret = (int *)args[3];

  if ((*acquire != 1 && *acquire != 0) || (*read != 1 && *read != 0)) {
    DLOG("invalid args passed to changelock");
    return -1;
  }

  // We're locking something that hasn't been locked before.
  if (entry_locks.find(short_path) == entry_locks.end()) {
    DLOG("making a new lock for %s!", short_path);
    static rw_lock lock;
    *ret = rw_lock_init(&lock);
    if (*ret < 0) return 0;

    entry_locks[short_path] = &lock;
  }

  rw_lock_mode mode;
  mode = *read == 1 ? RW_READ_LOCK : RW_WRITE_LOCK;

  if (*acquire == 1) {
    DLOG("A client is trying to acquire a lock");
    *ret = rw_lock_lock(entry_locks[short_path], mode);
    if (*ret < 0) return 0;
  } else {
    DLOG("A client is trying to release a lock");
    *ret = rw_lock_unlock(entry_locks[short_path], mode);
    if (*ret < 0) return 0;
  }

  DLOG("Returning code: %d", *ret);
  return 0;
}

// The main function of the server.
int main(int argc, char *argv[]) {
  pthread_mutex_init(&server_persist_dir_mutex, NULL);
  pthread_mutex_init(&file_to_fh_mutex, NULL);
  pthread_mutex_init(&entry_modes_mutex, NULL);

  if (argc != 2) {
    return -1;
  }
  // Store the directory in a global variable.
  pthread_mutex_lock(&server_persist_dir_mutex);
  server_persist_dir = argv[1];
  pthread_mutex_unlock(&server_persist_dir_mutex);

  int ret = 0;
  ret = rpcServerInit();
  DLOG("Initializing server...");

  if (ret) {
    DLOG("Error with server init, code %d.", ret);
    return ret;
  }

  {  // getattr
    int argTypes[4];
    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
    // statbuf.
    argTypes[1] =
        (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    // null terminator.
    argTypes[3] = 0;

    ret = rpcRegister((char *)"getattr", argTypes, watdfs_getattr);
    if (ret < 0) {
      DLOG("rpcRegister for getattr failed!");
      return ret;
    }
  }

  {  // mknod
    // 4 args.
    int argTypes[5];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // mode.
    argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);

    // dev.
    argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // retcode.
    argTypes[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[4] = 0;

    // Register function.
    ret = rpcRegister((char *)"mknod", argTypes, watdfs_mknod);
    if (ret < 0) {
      DLOG("rpcRegister for mknod failed!");
      return ret;
    }
  }

  {  // open
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // fi.
    argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) |
                  (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"open", argTypes, watdfs_open);
    if (ret < 0) {
      DLOG("rpcRegister for open failed!");
      return ret;
    }
  }

  {  // release
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // fi.
    argTypes[1] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"release", argTypes, watdfs_release);
    if (ret < 0) {
      DLOG("rpcRegister for release failed!");
      return ret;
    }
  }

  {  // utimensat
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // ts.
    argTypes[1] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"utimensat", argTypes, watdfs_utimensat);
    if (ret < 0) {
      DLOG("rpcRegister for utimensat failed!");
      return ret;
    }
  }

  {  // read
    // 6 args.
    int argTypes[7];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // buf.
    argTypes[1] =
        (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // size.
    argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // offset.
    argTypes[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // fi.
    argTypes[4] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[6] = 0;

    // Register function.
    ret = rpcRegister((char *)"read", argTypes, watdfs_read);
    if (ret < 0) {
      DLOG("rpcRegister for read failed!");
      return ret;
    }
  }

  {  // write
    // 6 args.
    int argTypes[7];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // buf.
    argTypes[1] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // size.
    argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // offset.
    argTypes[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // fi.
    argTypes[4] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[6] = 0;

    // Register function.
    ret = rpcRegister((char *)"write", argTypes, watdfs_write);
    if (ret < 0) {
      DLOG("rpcRegister for write failed!");
      return ret;
    }
  }

  {  // truncate
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // newsize.
    argTypes[1] = (1u << ARG_INPUT) | (ARG_LONG << 16u);

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"truncate", argTypes, watdfs_truncate);
    if (ret < 0) {
      DLOG("rpcRegister for truncate failed!");
      return ret;
    }
  }

  {  // fsync
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // fi.
    argTypes[1] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"fsync", argTypes, watdfs_fsync);
    if (ret < 0) {
      DLOG("rpcRegister for fsync failed!");
      return ret;
    }
  }

  {  // tserver
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // tserver.
    argTypes[1] = (1u << ARG_OUTPUT) | (ARG_LONG << 16u);

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"tserver", argTypes, watdfs_tserver);
    if (ret < 0) {
      DLOG("rpcRegister for tserver failed!");
      return ret;
    }
  }

  {  // changeentry
    // 3 args.
    int argTypes[4];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // mode.
    argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);

    // retcode.
    argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[3] = 0;

    // Register function.
    ret = rpcRegister((char *)"changeentry", argTypes, watdfs_changeentry);
    if (ret < 0) {
      DLOG("rpcRegister for changeentry failed!");
      return ret;
    }
  }

  {  // changelock
    // 4 args.
    int argTypes[5];

    // path.
    argTypes[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;

    // acquire.
    argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);

    // read.
    argTypes[2] = (1u << ARG_INPUT) | (ARG_INT << 16u);

    // retcode.
    argTypes[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // null terminator.
    argTypes[4] = 0;

    // Register function.
    ret = rpcRegister((char *)"changelock", argTypes, watdfs_changelock);
    if (ret < 0) {
      DLOG("rpcRegister for changelock failed!");
      return ret;
    }
  }

  ret = rpcExecute();
  if (ret) {
    DLOG("rpcExecute failed, code %d", ret);
  }

  pthread_mutex_destroy(&server_persist_dir_mutex);
  pthread_mutex_destroy(&file_to_fh_mutex);
  pthread_mutex_destroy(&entry_modes_mutex);

  // Destroy all the locks that are in the map.
  for (auto& pair : entry_locks) {
    rw_lock* lock = pair.second;
    rw_lock_destroy(lock);
  }

  return ret;
}
