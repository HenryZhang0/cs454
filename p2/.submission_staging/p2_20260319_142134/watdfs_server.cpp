//
// Starter code for CS 454/654
// You SHOULD change this file
//

#include "rpc.h"
#include "debug.h"
#include "rw_lock.h"
INIT_LOG

#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <cstring>
#include <cstdlib>
#include <fuse.h>
#include <map>
#include <string>

char *server_persist_dir = nullptr;

static pthread_mutex_t path_locks_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::map<std::string, rw_lock_t *> path_locks;

struct file_open_state {
    int readers;
    bool writer;
};
static pthread_mutex_t open_state_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::map<std::string, file_open_state> open_state_map;

// Important: the server needs to handle multiple concurrent client requests.
// You have to be careful in handling global variables, especially for updating them.
// Hint: use locks before you update any global variable.

// We need to operate on the path relative to the server_persist_dir.
// This function returns a path that appends the given short path to the
// server_persist_dir. The character array is allocated on the heap, therefore
// it should be freed after use.
// Tip: update this function to return a unique_ptr for automatic memory management.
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
    // Get the arguments.
    // The first argument is the path relative to the mountpoint.
    char *short_path = (char *)args[0];
    // The second argument is the stat structure, which should be filled in
    // by this function.
    struct stat *statbuf = (struct stat *)args[1];
    // The third argument is the return code, which should be set be 0 or -errno.
    int *ret = (int *)args[2];

    // Get the local file name, so we call our helper function which appends
    // the server_persist_dir to the given path.
    char *full_path = get_full_path(short_path);

    // Make the stat system call, which is the corresponding system call needed
    // to support getattr. You should use the statbuf as an argument to the stat system call.
    int sys_ret = stat(full_path, statbuf);

    if (sys_ret < 0) {
        // If there is an error on the system call, then the return code should
        // be -errno.
        *ret = -errno;
    } else {
        // rturn code is already 0
        *ret = 0;
    }

    free(full_path);
    return 0;
}

int watdfs_mknod(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    int *mode_arg = (int *)args[1];
    long *dev_arg = (long *)args[2];
    int *ret = (int *)args[3];

    char *full_path = get_full_path(short_path);
    int sys_ret = mknod(full_path, (mode_t)*mode_arg, (dev_t)*dev_arg);

    if (sys_ret < 0) {
        *ret = -errno;
    } else {
        *ret = 0;
    }
    free(full_path);
    return 0;
}

int watdfs_open(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
    int *ret = (int *)args[2];

    std::string path(short_path);
    bool is_write = (fi->flags & O_ACCMODE) != O_RDONLY;

    pthread_mutex_lock(&open_state_mutex);
    file_open_state &st = open_state_map[path];
    if (is_write) {
        if (st.writer) {
            pthread_mutex_unlock(&open_state_mutex);
            *ret = -EACCES;
            return 0;
        }
        st.writer = true;
    } else {
        st.readers++;
    }
    pthread_mutex_unlock(&open_state_mutex);

    char *full_path = get_full_path(short_path);
    int fd = open(full_path, fi->flags);

    if (fd < 0) {
        pthread_mutex_lock(&open_state_mutex);
        if (is_write)
            open_state_map[path].writer = false;
        else {
            if (--open_state_map[path].readers <= 0)
                open_state_map.erase(path);
        }
        pthread_mutex_unlock(&open_state_mutex);
        *ret = -errno;
    } else {
        fi->fh = (uint64_t)fd;
        *ret = 0;
    }
    free(full_path);
    return 0;
}

int watdfs_release(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
    int *ret = (int *)args[2];

    std::string path(short_path);
    bool was_write = (fi->flags & O_ACCMODE) != O_RDONLY;

    pthread_mutex_lock(&open_state_mutex);
    auto it = open_state_map.find(path);
    if (it != open_state_map.end()) {
        if (was_write)
            it->second.writer = false;
        else {
            if (--it->second.readers <= 0)
                open_state_map.erase(it);
        }
    }
    pthread_mutex_unlock(&open_state_mutex);

    int fd = (int)fi->fh;
    int sys_ret = close(fd);

    if (sys_ret < 0) {
        *ret = -errno;
    } else {
        *ret = 0;
    }
    return 0;
}

int watdfs_read(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    char *buf = (char *)args[1];
    long *size = (long *)args[2];
    long *offset = (long *)args[3];
    struct fuse_file_info *fi = (struct fuse_file_info *)args[4];
    int *ret = (int *)args[5];

    (void)short_path;
    int fd = (int)fi->fh;
    ssize_t bytes_read = pread(fd, buf, (size_t)*size, *offset);

    if (bytes_read < 0) {
        *ret = -errno;
    } else {
        *ret = (int)bytes_read;
    }
    return 0;
}

int watdfs_write(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    char *buf = (char *)args[1];
    long *size = (long *)args[2];
    long *offset = (long *)args[3];
    struct fuse_file_info *fi = (struct fuse_file_info *)args[4];
    int *ret = (int *)args[5];

    (void)short_path;
    int fd = (int)fi->fh;
    ssize_t bytes_written = pwrite(fd, buf, (size_t)*size, *offset);

    if (bytes_written < 0) {
        *ret = -errno;
    } else {
        *ret = (int)bytes_written;
    }
    return 0;
}

int watdfs_truncate(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    long *newsize = (long *)args[1];
    int *ret = (int *)args[2];

    char *full_path = get_full_path(short_path);
    int sys_ret = truncate(full_path, (off_t)*newsize);

    if (sys_ret < 0) {
        *ret = -errno;
    } else {
        *ret = 0;
    }
    free(full_path);
    return 0;
}

int watdfs_fsync(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    struct fuse_file_info *fi = (struct fuse_file_info *)args[1];
    int *ret = (int *)args[2];

    (void)short_path;
    int fd = (int)fi->fh;
    int sys_ret = fsync(fd);

    if (sys_ret < 0) {
        *ret = -errno;
    } else {
        *ret = 0;
    }
    return 0;
}

int watdfs_utimensat(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    struct timespec *ts = (struct timespec *)args[1];
    int *ret = (int *)args[2];

    char *full_path = get_full_path(short_path);
    int sys_ret = utimensat(AT_FDCWD, full_path, ts, 0);

    if (sys_ret < 0) {
        *ret = -errno;
    } else {
        *ret = 0;
    }
    free(full_path);
    return 0;
}

static rw_lock_mode_t mode_from_int(int m) {
    return m ? RW_WRITE_LOCK : RW_READ_LOCK;
}

int watdfs_lock(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    int *mode_arg = (int *)args[1];
    int *ret = (int *)args[2];

    std::string path(short_path);
    rw_lock_t *lock = nullptr;

    pthread_mutex_lock(&path_locks_mutex);
    auto it = path_locks.find(path);
    if (it == path_locks.end()) {
        lock = new rw_lock_t;
        if (rw_lock_init(lock) < 0) {
            delete lock;
            pthread_mutex_unlock(&path_locks_mutex);
            *ret = -errno;
            return 0;
        }
        path_locks[path] = lock;
    } else {
        lock = it->second;
    }
    pthread_mutex_unlock(&path_locks_mutex);

    int r = rw_lock_lock(lock, mode_from_int(*mode_arg));
    *ret = (r < 0) ? r : 0;
    return 0;
}

int watdfs_unlock(int *argTypes, void **args) {
    char *short_path = (char *)args[0];
    int *mode_arg = (int *)args[1];
    int *ret = (int *)args[2];

    std::string path(short_path);
    pthread_mutex_lock(&path_locks_mutex);
    auto it = path_locks.find(path);
    pthread_mutex_unlock(&path_locks_mutex);

    if (it == path_locks.end()) {
        *ret = -EINVAL;
        return 0;
    }
    int r = rw_lock_unlock(it->second, mode_from_int(*mode_arg));
    *ret = (r < 0) ? r : 0;
    return 0;
}

// The main function of the server.
int main(int argc, char *argv[]) {
    // argv[1] should contain the directory where you should store data on the
    // server. If it is not present it is an error, that we cannot recover from.
    if (argc != 2) {
        // In general, you shouldn't print to stderr or stdout, but it may be
        // helpful here for debugging. Important: Make sure you turn off logging
        // prior to submission!
        // See watdfs_client.cpp for more details
        // # ifdef PRINT_ERR
        // std::cerr << "Usage:" << argv[0] << " server_persist_dir";
        // #endif
        return -1;
    }
    // Store the directory in a global variable.
    server_persist_dir = argv[1];

    // Initialize the rpc library by calling `rpcServerInit`.
    // Important: `rpcServerInit` prints the 'export SERVER_ADDRESS' and
    // 'export SERVER_PORT' lines. Make sure you *do not* print anything
    // to *stdout* before calling `rpcServerInit`.
    int ret = rpcServerInit();
    
    // If there is an error with `rpcServerInit`, it maybe useful to have
    // debug-printing here, and then you should return.
    if (ret < 0) {
        DLOG("Failed to initialize RPC server with error: %d", ret);
        return ret;
    }

    // TODO: Register your functions with the RPC library.
    // Note: The braces are used to limit the scope of `argTypes`, so that you can
    // reuse the variable for multiple registrations. Another way could be to
    // remove the braces and use `argTypes0`, `argTypes1`, etc.
    {
        // There are 3 args for the function (see watdfs_client.cpp for more
        // detail).
        int argTypes[4];
        // First is the path.
        argTypes[0] =
            (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        // The second argument is the statbuf.
        argTypes[1] =
            (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        // The third argument is the retcode.
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        // Finally we fill in the null terminator.
        argTypes[3] = 0;

        // We need to register the function with the types and the name.
        ret = rpcRegister((char *)"getattr", argTypes, watdfs_getattr);
        if (ret < 0) {
            return ret;
        }
    }

    {
        int argTypes[5];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
        argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[4] = 0;
        ret = rpcRegister((char *)"mknod", argTypes, watdfs_mknod);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"open", argTypes, watdfs_open);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"release", argTypes, watdfs_release);
        if (ret < 0) return ret;
    }

    {
        int argTypes[7];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[6] = 0;
        ret = rpcRegister((char *)"read", argTypes, watdfs_read);
        if (ret < 0) return ret;
    }

    {
        int argTypes[7];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[6] = 0;
        ret = rpcRegister((char *)"write", argTypes, watdfs_write);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"truncate", argTypes, watdfs_truncate);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"fsync", argTypes, watdfs_fsync);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"utimensat", argTypes, watdfs_utimensat);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"lock", argTypes, watdfs_lock);
        if (ret < 0) return ret;
    }

    {
        int argTypes[4];
        argTypes[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | 1u;
        argTypes[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
        argTypes[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        argTypes[3] = 0;
        ret = rpcRegister((char *)"unlock", argTypes, watdfs_unlock);
        if (ret < 0) return ret;
    }

    // Hand over control to the RPC library by calling `rpcExecute`.
    ret = rpcExecute();

    // rpcExecute could fail, so you may want to have debug-printing here, and
    // then you should return.
    if (ret < 0) {
        DLOG("rpcExecute failed with error: %d", ret);
    }
    return ret;
}
