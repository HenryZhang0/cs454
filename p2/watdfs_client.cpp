//
// Starter code for CS 454/654
// You SHOULD change this file
//

#include "watdfs_client.h"
#include "debug.h"
INIT_LOG

#include "rpc.h"
#include <cstring>
#include <new>
#include <string>
#include <map>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <ctime>

struct open_file {
    std::string path;
    int local_fd;
    int flags;
    time_t Tc;
    time_t T_client;
    time_t T_server;
    /** Local bytes not yet on server (server mtime can still match T_client). */
    bool dirty;
};

struct cli_state {
    char *path_to_cache;
    time_t cache_interval;
    std::map<std::string, open_file *> open_files;
};

static std::string norm_path(const char *path) {
    if (!path || path[0] != '/') return path ? path : "";
    return path + 1;
}

static std::string get_cache_path(cli_state *state, const char *path) {
    std::string p = norm_path(path);
    if (p.empty()) return state->path_to_cache ? state->path_to_cache : "";
    std::string base = state->path_to_cache ? state->path_to_cache : "";
    if (base.empty() || base.back() == '/') return base + p;
    return base + "/" + p;
}

static int download_from_server(const char *path, const std::string &cache_path);

static int ensure_cache_dir(cli_state *state, const std::string &cache_path) {
    if (!state->path_to_cache) return 0;
    std::string base(state->path_to_cache);
    if (base.size() >= cache_path.size()) return 0;
    std::string rel = cache_path.substr(base.size());
    if (!rel.empty() && rel[0] == '/') rel = rel.substr(1);
    if (rel.empty()) return 0;
    std::string sofar = base;
    for (size_t i = 0; i < rel.size(); ) {
        size_t j = rel.find('/', i);
        if (j == std::string::npos) break;
        sofar += "/" + rel.substr(i, j - i);
        mkdir(sofar.c_str(), 0755);
        if (errno != 0 && errno != EEXIST) return -errno;
        i = j + 1;
    }
    return 0;
}

void *watdfs_cli_init(struct fuse_conn_info *conn, const char *path_to_cache,
                      time_t cache_interval, int *ret_code) {
    (void)conn;

    int rpc_init_ret = rpcClientInit();
    if (rpc_init_ret < 0) {
        DLOG("Failed to initialize RPC Client with error: %d", rpc_init_ret);
        *ret_code = -EINVAL;
        return nullptr;
    }

    cli_state *state = new (std::nothrow) cli_state;
    if (!state) {
        rpcClientDestroy();
        *ret_code = -ENOMEM;
        return nullptr;
    }
    state->path_to_cache = path_to_cache ? strdup(path_to_cache) : nullptr;
    state->cache_interval = cache_interval;
    if (path_to_cache && !state->path_to_cache) {
        delete state;
        rpcClientDestroy();
        *ret_code = -ENOMEM;
        return nullptr;
    }

    *ret_code = 0;
    return state;
}

void watdfs_cli_destroy(void *userdata) {
    if (userdata) {
        cli_state *state = static_cast<cli_state *>(userdata);
        free(state->path_to_cache);
        delete state;
    }
    rpcClientDestroy();
}

// GET FILE ATTRIBUTES
int watdfs_cli_getattr(void *userdata, const char *path, struct stat *statbuf) {
    DLOG("watdfs_cli_getattr called for '%s'", path);
    cli_state *state = static_cast<cli_state *>(userdata);
    std::string np = norm_path(path);
    // Root and directories: use server getattr only (no file download).
    if (np == "/" || np.empty()) {
        state = nullptr;
    }
    if (state) {
        auto it = state->open_files.find(np);
        if (it != state->open_files.end()) {
            int r = fstat(it->second->local_fd, statbuf);
            if (r < 0) return -errno;
            return 0;
        }
        std::string cache_path = get_cache_path(state, path);
        if (!cache_path.empty() && np != "/") {
            ensure_cache_dir(state, cache_path);
            int dr = download_from_server(path, cache_path);
            if (dr < 0) {
                memset(statbuf, 0, sizeof(struct stat));
                return dr;
            }
            if (stat(cache_path.c_str(), statbuf) == 0) return 0;
            if (errno != ENOENT) return -errno;
        }
    }

    int ARG_COUNT = 3;

    // Allocate space for the output arguments.
    void **args = new void*[ARG_COUNT];

    // Allocate the space for arg types, and one extra space for the null
    // array element.
    int arg_types[ARG_COUNT + 1];

    // The path has string length (strlen) + 1 (for the null character).
    int pathlen = strlen(path) + 1;

    // Fill in the arguments
    // The first argument is the path, it is an input only argument, and a char
    // array. The length of the array is the length of the path.
    arg_types[0] =
        (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    // For arrays the argument is the array pointer, not a pointer to a pointer.
    args[0] = (void *)path;

    // The second argument is the stat structure. This argument is an output
    // only argument, and we treat it as a char array. The length of the array
    // is the size of the stat structure, which we can determine with sizeof.
    arg_types[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) |
                   (unsigned int)sizeof(struct stat); // statbuf
    args[1] = (void *)statbuf;

    // The third argument is the return code, an output only argument, which is
    // an integer.
    // fill in this argument type.
    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // The return code is not an array, so we need to hand args[2] an int*.
    // The int* could be the address of an integer located on the stack, or use
    // a heap allocated integer, in which case it should be freed.
    args[2] = (void *)&retcode; // fill in this argument

    // Finally, the last position of the arg types is 0. There is no
    // corresponding arg.
    arg_types[3] = 0;

    // MAKE THE RPC CALL
    int rpc_ret = rpcCall((char *)"getattr", arg_types, args);

    // HANDLE THE RETURN
    // The integer value watdfs_cli_getattr will return.
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("getattr rpc failed with error '%d'", rpc_ret);
        // Something went wrong with the rpcCall, return a sensible return
        // value. In this case lets return, -EINVAL
        fxn_ret = -EINVAL;
    } else {
        // Our RPC call succeeded. However, it's possible that the return code
        // from the server is not 0, that is it may be -errno. Therefore, we
        // should set our function return value to the retcode from the server.
        fxn_ret = retcode;
    }

    if (fxn_ret < 0) {
        // If the return code of watdfs_cli_getattr is negative (an error), then 
        // we need to make sure that the stat structure is filled with 0s. Otherwise,
        // FUSE will be confused by the contradicting return values.
        memset(statbuf, 0, sizeof(struct stat));
    }

    // Clean up the memory we have allocated.
    delete []args;

    // Finally return the value we got from the server.
    return fxn_ret;
}

// CREATE, OPEN AND CLOSE
int watdfs_cli_mknod(void *userdata, const char *path, mode_t mode, dev_t dev) {
    DLOG("watdfs_cli_mknod called for '%s'", path);
    cli_state *state = static_cast<cli_state *>(userdata);
    if (state) {
        std::string np = norm_path(path);
        if (state->open_files.count(np)) return -EEXIST;
    }

    int ARG_COUNT = 4;
    void **args = new void*[ARG_COUNT];
    int arg_types[ARG_COUNT + 1];

    int pathlen = strlen(path) + 1;
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;

    int mode_int = (int)mode;
    arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
    args[1] = (void *)&mode_int;

    long dev_long = (long)dev;
    arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
    args[2] = (void *)&dev_long;

    int retcode;
    arg_types[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[3] = (void *)&retcode;

    arg_types[4] = 0;

    int rpc_ret = rpcCall((char *)"mknod", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("mknod rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    if (fxn_ret == 0 && state && state->path_to_cache) {
        std::string cache_path = get_cache_path(state, path);
        ensure_cache_dir(state, cache_path);
        int fd = open(cache_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, mode);
        if (fd >= 0) close(fd);
    }
    delete []args;
    return fxn_ret;
}
static int rpc_lock(const char *path, int mode) {
    int pathlen = strlen(path) + 1;
    int arg_types[4];
    void *args[3];
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;
    arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
    args[1] = (void *)&mode;
    int ret;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = &ret;
    arg_types[3] = 0;
    if (rpcCall((char *)"lock", arg_types, args) < 0) return -EINVAL;
    return ret;
}

static int rpc_unlock(const char *path, int mode) {
    int pathlen = strlen(path) + 1;
    int arg_types[4];
    void *args[3];
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;
    arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
    args[1] = (void *)&mode;
    int ret;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = &ret;
    arg_types[3] = 0;
    if (rpcCall((char *)"unlock", arg_types, args) < 0) return -EINVAL;
    return ret;
}

static int upload_to_server(const char *path, int local_fd) {
    int lock_ret = rpc_lock(path, 1);
    if (lock_ret < 0) return lock_ret;

    struct fuse_file_info server_fi;
    memset(&server_fi, 0, sizeof(server_fi));
    server_fi.flags = O_WRONLY;

    int pathlen = strlen(path) + 1;
    int arg_types[4];
    void *args[3];
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;
    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    args[1] = (void *)&server_fi;
    int open_ret;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = &open_ret;
    arg_types[3] = 0;

    if (rpcCall((char *)"open", arg_types, args) < 0 || open_ret < 0) {
        rpc_unlock(path, 1);
        return open_ret < 0 ? open_ret : -EINVAL;
    }

    struct stat st;
    if (fstat(local_fd, &st) < 0) {
        int at[4];
        void *a[3];
        at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        a[0] = (void *)path;
        at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        a[1] = (void *)&server_fi;
        at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        a[2] = &open_ret;
        at[3] = 0;
        rpcCall((char *)"release", at, a);
        rpc_unlock(path, 1);
        return -errno;
    }

    off_t size = st.st_size;
    int trunc_ret;
    int at[4];
    void *a[3];
    at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    a[0] = (void *)path;
    long sz = (long)size;
    at[1] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
    a[1] = &sz;
    at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    a[2] = &trunc_ret;
    at[3] = 0;
    if (rpcCall((char *)"truncate", at, a) < 0 || trunc_ret < 0) {
        int at2[4];
        void *a2[3];
        at2[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        a2[0] = (void *)path;
        at2[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        a2[1] = (void *)&server_fi;
        at2[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        a2[2] = &open_ret;
        at2[3] = 0;
        rpcCall((char *)"release", at2, a2);
        rpc_unlock(path, 1);
        return trunc_ret < 0 ? trunc_ret : -EINVAL;
    }

    off_t off = 0;
    while (size > 0) {
        size_t chunk = size > (off_t)MAX_ARRAY_LEN ? MAX_ARRAY_LEN : (size_t)size;
        char *rbuf = new char[chunk];
        ssize_t nr = pread(local_fd, rbuf, chunk, off);
        if (nr <= 0) {
            delete[] rbuf;
            int at2[4];
            void *a2[3];
            at2[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
            a2[0] = (void *)path;
            at2[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
            a2[1] = (void *)&server_fi;
            at2[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
            a2[2] = (void *)&open_ret;
            at2[3] = 0;
            rpcCall((char *)"release", at2, a2);
            rpc_unlock(path, 1);
            return nr < 0 ? -errno : -EIO;
        }
        long cl = (long)nr;
        long ol = (long)off;
        int arg_types_w[7];
        void *args_w[6];
        arg_types_w[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        args_w[0] = (void *)path;
        arg_types_w[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)(size_t)nr;
        args_w[1] = rbuf;
        arg_types_w[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args_w[2] = &cl;
        arg_types_w[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args_w[3] = &ol;
        arg_types_w[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        args_w[4] = (void *)&server_fi;
        int nw_ret;
        arg_types_w[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        args_w[5] = &nw_ret;
        arg_types_w[6] = 0;
        if (rpcCall((char *)"write", arg_types_w, args_w) < 0 || nw_ret != (int)nr) {
            delete[] rbuf;
            int at2[4];
            void *a2[3];
            at2[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
            a2[0] = (void *)path;
            at2[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
            a2[1] = (void *)&server_fi;
            at2[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
            a2[2] = (void *)&open_ret;
            at2[3] = 0;
            rpcCall((char *)"release", at2, a2);
            rpc_unlock(path, 1);
            return nw_ret < 0 ? nw_ret : -EIO;
        }
        delete[] rbuf;
        off += nr;
        size -= nr;
    }

    int at2[4];
    void *a2[3];
    at2[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    a2[0] = (void *)path;
    at2[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    a2[1] = (void *)&server_fi;
    at2[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    a2[2] = (void *)&open_ret;
    at2[3] = 0;
    rpcCall((char *)"release", at2, a2);
    rpc_unlock(path, 1);
    return 0;
}

static int download_from_server(const char *path, const std::string &cache_path) {
    int lock_ret = rpc_lock(path, 0);
    if (lock_ret < 0) return lock_ret;

    struct fuse_file_info server_fi;
    memset(&server_fi, 0, sizeof(server_fi));
    server_fi.flags = O_RDONLY;

    int pathlen = strlen(path) + 1;
    int arg_types[4];
    void *args[3];
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;
    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    args[1] = (void *)&server_fi;
    int open_ret;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = &open_ret;
    arg_types[3] = 0;

    if (rpcCall((char *)"open", arg_types, args) < 0 || open_ret < 0) {
        rpc_unlock(path, 0);
        return open_ret < 0 ? open_ret : -EINVAL;
    }

    struct stat st;
    memset(&st, 0, sizeof(st));
    int pathlen_g = strlen(path) + 1;
    int arg_types_g[4];
    void *args_g[3];
    arg_types_g[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen_g;
    args_g[0] = (void *)path;
    arg_types_g[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct stat);
    args_g[1] = (void *)&st;
    int getattr_ret;
    arg_types_g[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args_g[2] = &getattr_ret;
    arg_types_g[3] = 0;
    if (rpcCall((char *)"getattr", arg_types_g, args_g) < 0) getattr_ret = -EINVAL;
    if (getattr_ret < 0) {
        int pathlen2 = strlen(path) + 1;
        int at[4];
        void *a[3];
        at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen2;
        a[0] = (void *)path;
        at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        a[1] = (void *)&server_fi;
        at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        a[2] = &open_ret;
        at[3] = 0;
        rpcCall((char *)"release", at, a);
        rpc_unlock(path, 0);
        return getattr_ret;
    }

    off_t size = st.st_size;
    int local_fd = open(cache_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (local_fd < 0) {
        int pathlen2 = strlen(path) + 1;
        int at[4];
        void *a[3];
        at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen2;
        a[0] = (void *)path;
        at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        a[1] = (void *)&server_fi;
        at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        a[2] = &open_ret;
        at[3] = 0;
        rpcCall((char *)"release", at, a);
        rpc_unlock(path, 0);
        return -errno;
    }

    off_t off = 0;
    while (size > 0) {
        size_t chunk = size > (off_t)MAX_ARRAY_LEN ? MAX_ARRAY_LEN : (size_t)size;
        char *rbuf = new char[chunk];
        int arg_types_r[7];
        void *args_r[6];
        arg_types_r[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        args_r[0] = (void *)path;
        arg_types_r[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)chunk;
        args_r[1] = rbuf;
        long sl = (long)chunk;
        long ol = (long)off;
        arg_types_r[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args_r[2] = &sl;
        arg_types_r[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args_r[3] = &ol;
        arg_types_r[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        args_r[4] = (void *)&server_fi;
        int nread;
        arg_types_r[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        args_r[5] = &nread;
        arg_types_r[6] = 0;
        if (rpcCall((char *)"read", arg_types_r, args_r) < 0 || nread <= 0) {
            delete[] rbuf;
            close(local_fd);
            int pathlen2 = strlen(path) + 1;
            int at[4];
            void *a[3];
            at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen2;
            a[0] = (void *)path;
            at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
            a[1] = (void *)&server_fi;
            at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
            a[2] = &open_ret;
            at[3] = 0;
            rpcCall((char *)"release", at, a);
            rpc_unlock(path, 0);
            return nread < 0 ? nread : -EIO;
        }
        ssize_t nw = write(local_fd, rbuf, (size_t)nread);
        delete[] rbuf;
        if (nw != nread) {
            close(local_fd);
            int pathlen2 = strlen(path) + 1;
            int at[4];
            void *a[3];
            at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen2;
            a[0] = (void *)path;
            at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
            a[1] = (void *)&server_fi;
            at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
            a[2] = &open_ret;
            at[3] = 0;
            rpcCall((char *)"release", at, a);
            rpc_unlock(path, 0);
            return -errno;
        }
        off += nread;
        size -= nread;
    }

    close(local_fd);

    /* Match local mtimes to server stat so read-only freshness (T_client vs server
     * getattr) does not spuriously re-download every cache_interval — mixed clocks
     * caused server mtime != local mtime even right after a fresh download. */
    struct timespec ts[2];
    ts[0].tv_sec = st.st_atime;
    ts[0].tv_nsec = 0;
    ts[1].tv_sec = st.st_mtime;
    ts[1].tv_nsec = 0;
    if (utimensat(AT_FDCWD, cache_path.c_str(), ts, 0) < 0) {
        DLOG("utimensat after download failed for %s: errno=%d", cache_path.c_str(),
             errno);
    }

    int pathlen2 = strlen(path) + 1;
    int at[4];
    void *a[3];
    at[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen2;
    a[0] = (void *)path;
    at[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    a[1] = (void *)&server_fi;
    at[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    a[2] = &open_ret;
    at[3] = 0;
    rpcCall((char *)"release", at, a);
    rpc_unlock(path, 0);
    return 0;
}

int watdfs_cli_open(void *userdata, const char *path,
                    struct fuse_file_info *fi) {
    DLOG("watdfs_cli_open called for '%s'", path);
    cli_state *state = static_cast<cli_state *>(userdata);
    if (!state || !state->path_to_cache) {
        return -EINVAL;
    }

    std::string np = norm_path(path);
    if (state->open_files.count(np)) return -EMFILE;

    std::string cache_path = get_cache_path(state, path);
    int er = ensure_cache_dir(state, cache_path);
    if (er) return er;

    struct stat st;
    int getattr_ret = watdfs_cli_getattr(userdata, path, &st);
    int want_create = (fi->flags & O_CREAT) != 0;

    if (getattr_ret == -ENOENT) {
        if (!want_create) return -ENOENT;
        int pathlen = strlen(path) + 1;
        int arg_types[5];
        void *args[4];
        arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        args[0] = (void *)path;
        mode_t mode = S_IFREG | 0644;
        dev_t dev = 0;
        int mode_i = (int)mode;
        long dev_l = (long)dev;
        arg_types[1] = (1u << ARG_INPUT) | (ARG_INT << 16u);
        args[1] = &mode_i;
        arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args[2] = &dev_l;
        int mknod_ret;
        arg_types[3] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        args[3] = &mknod_ret;
        arg_types[4] = 0;
        if (rpcCall((char *)"mknod", arg_types, args) < 0 || mknod_ret < 0)
            return mknod_ret < 0 ? mknod_ret : -EINVAL;
        int fd = open(cache_path.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (fd < 0) return -errno;
        close(fd);
    } else if (getattr_ret == 0) {
        if (S_ISDIR(st.st_mode)) return -EISDIR;
        int dr = download_from_server(path, cache_path);
        if (dr < 0) return dr;
    } else {
        return getattr_ret;
    }

    int local_fd = open(cache_path.c_str(), fi->flags);
    if (local_fd < 0) return -errno;

    open_file *of = new (std::nothrow) open_file;
    if (!of) {
        close(local_fd);
        return -ENOMEM;
    }
    of->path = np;
    of->local_fd = local_fd;
    of->flags = fi->flags;
    struct stat st0;
    fstat(local_fd, &st0);
    of->T_client = st0.st_mtime;
    of->T_server = st0.st_mtime;
    of->Tc = time(nullptr);
    of->dirty = false;
    /* O_TRUNC cleared the cache copy; server may still hold old bytes until we upload. */
    if ((fi->flags & O_TRUNC) && (fi->flags & O_ACCMODE) != O_RDONLY)
        of->dirty = true;
    state->open_files[np] = of;
    fi->fh = reinterpret_cast<uint64_t>(of);
    return 0;
}

int watdfs_cli_release(void *userdata, const char *path,
                       struct fuse_file_info *fi) {
    DLOG("watdfs_cli_release called for '%s'", path);
    cli_state *state = static_cast<cli_state *>(userdata);
    if (!fi->fh) return 0;
    open_file *of = reinterpret_cast<open_file *>(fi->fh);
    fi->fh = 0;
    int ret = 0;
    if (state && state->open_files.count(of->path)) {
        if ((of->flags & O_ACCMODE) != O_RDONLY) {
            int up = upload_to_server(path, of->local_fd);
            if (up < 0) ret = up;
        }
        close(of->local_fd);
        /* Remove from open_files only after upload/close so open() gets -EMFILE until release completes (async release). */
        state->open_files.erase(of->path);
    }
    delete of;
    return ret;
}

// READ AND WRITE DATA
int watdfs_cli_read(void *userdata, const char *path, char *buf, size_t size,
                    off_t offset, struct fuse_file_info *fi) {
    DLOG("watdfs_cli_read called for '%s', size=%zu, offset=%ld", path, size, offset);
    if (fi->fh) {
        cli_state *state = static_cast<cli_state *>(userdata);
        open_file *of = reinterpret_cast<open_file *>(fi->fh);
        if ((of->flags & O_ACCMODE) == O_RDONLY && state) {
            time_t T = time(nullptr);
            if ((time_t)(T - of->Tc) >= state->cache_interval) {
                struct stat server_st;
                memset(&server_st, 0, sizeof(server_st));
                int pathlen_g = strlen(path) + 1;
                int arg_types_g[4];
                void *args_g[3];
                arg_types_g[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen_g;
                args_g[0] = (void *)path;
                arg_types_g[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct stat);
                args_g[1] = (void *)&server_st;
                int getattr_ret;
                arg_types_g[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
                args_g[2] = &getattr_ret;
                arg_types_g[3] = 0;
                rpcCall((char *)"getattr", arg_types_g, args_g);
                if (getattr_ret == 0 && server_st.st_mtime != of->T_client) {
                    close(of->local_fd);
                    std::string cache_path = get_cache_path(state, path);
                    int dr = download_from_server(path, cache_path);
                    if (dr < 0) return dr;
                    of->local_fd = open(cache_path.c_str(), of->flags);
                    if (of->local_fd < 0) return -errno;
                    struct stat local_st;
                    fstat(of->local_fd, &local_st);
                    of->T_client = local_st.st_mtime;
                    of->T_server = server_st.st_mtime;
                    of->Tc = time(nullptr);
                } else if (getattr_ret == 0) {
                    of->Tc = T;
                }
            }
        }
        ssize_t n = pread(of->local_fd, buf, size, offset);
        return n < 0 ? -errno : (int)n;
    }

    int total_read = 0;
    size_t remaining = size;
    off_t current_offset = offset;

    while (remaining > 0) {
        size_t chunk_size = (remaining > MAX_ARRAY_LEN) ? MAX_ARRAY_LEN : remaining;

        int ARG_COUNT = 6;
        void **args = new void*[ARG_COUNT];
        int arg_types[ARG_COUNT + 1];

        int pathlen = strlen(path) + 1;
        arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        args[0] = (void *)path;

        char *read_buf = new char[chunk_size];
        arg_types[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)chunk_size;
        args[1] = (void *)read_buf;

        long size_long = (long)chunk_size;
        arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args[2] = (void *)&size_long;

        long offset_long = (long)current_offset;
        arg_types[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args[3] = (void *)&offset_long;

        arg_types[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        args[4] = (void *)fi;

        int retcode;
        arg_types[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        args[5] = (void *)&retcode;

        arg_types[6] = 0;

        int rpc_ret = rpcCall((char *)"read", arg_types, args);
        if (rpc_ret < 0) {
            DLOG("read rpc failed with error '%d'", rpc_ret);
            delete []read_buf;
            delete []args;
            return -EINVAL;
        }

        if (retcode < 0) {// server error
            delete []read_buf;
            delete []args;
            return retcode;
        }

        if (retcode == 0) {
            delete []read_buf;
            delete []args;
            break;
        }

        // copy data from read_buf to buf
        memcpy(buf + total_read, read_buf, (size_t)retcode);
        total_read += retcode;
        remaining -= (size_t)retcode;
        current_offset += retcode;

        delete []read_buf;
        delete []args;

        // hit EOF
        if ((size_t)retcode < chunk_size) {
            break;
        }
    }

    return total_read;
}
static void maybe_flush_write(cli_state *state, const char *path, open_file *of) {
    if (!state || (of->flags & O_ACCMODE) == O_RDONLY) return;
    /* Example uses is_fresh + time; we had a bug: server mtime still equals T_client
     * after a local write, so we skipped upload until async release — empty cat. */
    if (!of->dirty) return;
    if (upload_to_server(path, of->local_fd) == 0) {
        struct stat local_st;
        fstat(of->local_fd, &local_st);
        of->T_client = local_st.st_mtime;
        of->T_server = of->T_client;
        of->Tc = time(nullptr);
        of->dirty = false;
    }
}

int watdfs_cli_write(void *userdata, const char *path, const char *buf,
                     size_t size, off_t offset, struct fuse_file_info *fi) {
    DLOG("watdfs_cli_write called for '%s', size=%zu, offset=%ld", path, size, offset);
    if (fi->fh) {
        cli_state *state = static_cast<cli_state *>(userdata);
        open_file *of = reinterpret_cast<open_file *>(fi->fh);
        ssize_t n = pwrite(of->local_fd, buf, size, offset);
        if (n < 0) return -errno;
        of->dirty = true;
        maybe_flush_write(state, path, of);
        return (int)n;
    }

    int total_written = 0;
    size_t remaining = size;
    off_t current_offset = offset;

    while (remaining > 0) {
        size_t chunk_size = (remaining > MAX_ARRAY_LEN) ? MAX_ARRAY_LEN : remaining;

        int ARG_COUNT = 6;
        void **args = new void*[ARG_COUNT];
        int arg_types[ARG_COUNT + 1];

        int pathlen = strlen(path) + 1;
        arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
        args[0] = (void *)path;

        const char *write_buf = buf + total_written;
        arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)chunk_size;
        args[1] = (void *)write_buf;

        long size_long = (long)chunk_size;
        arg_types[2] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args[2] = (void *)&size_long;

        long offset_long = (long)current_offset;
        arg_types[3] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
        args[3] = (void *)&offset_long;

        arg_types[4] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
        args[4] = (void *)fi;

        int retcode;
        arg_types[5] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
        args[5] = (void *)&retcode;

        arg_types[6] = 0;

        int rpc_ret = rpcCall((char *)"write", arg_types, args);
        if (rpc_ret < 0) {
            DLOG("write rpc failed with error '%d'", rpc_ret);
            delete []args;
            return -EINVAL;
        }

        if (retcode < 0) {// server error
            delete []args;
            return retcode;
        }

        total_written += retcode;
        remaining -= (size_t)retcode;
        current_offset += retcode;

        delete []args;

        // stop
        if ((size_t)retcode < chunk_size) {
            break;
        }
    }

    return total_written;
}
int watdfs_cli_truncate(void *userdata, const char *path, off_t newsize) {
    DLOG("watdfs_cli_truncate called for '%s', newsize=%ld", path, newsize);
    cli_state *state = static_cast<cli_state *>(userdata);
    if (state) {
        std::string np = norm_path(path);
        auto it = state->open_files.find(np);
        if (it != state->open_files.end()) {
            open_file *of = it->second;
            if ((of->flags & O_ACCMODE) == O_RDONLY) return -EMFILE;
            int r = ftruncate(of->local_fd, newsize);
            if (r < 0) return -errno;
            /* Do not maybe_flush_write here: `echo > f` does truncate(0) then write.
             * Flushing the empty file to the server between those two can race with
             * async release and leave readers (cat) seeing 0 bytes. Sync on write,
             * fsync, or release instead. */
            of->dirty = true;
            return 0;
        }
        if (state->path_to_cache) {
            std::string cache_path = get_cache_path(state, path);
            ensure_cache_dir(state, cache_path);
            struct stat st;
            memset(&st, 0, sizeof(st));
            int pathlen_g = strlen(path) + 1;
            int arg_types_g[4];
            void *args_g[3];
            arg_types_g[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen_g;
            args_g[0] = (void *)path;
            arg_types_g[1] = (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct stat);
            args_g[1] = (void *)&st;
            int getattr_ret;
            arg_types_g[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
            args_g[2] = (void *)&getattr_ret;
            arg_types_g[3] = 0;
            if (rpcCall((char *)"getattr", arg_types_g, args_g) < 0) getattr_ret = -EINVAL;
            if (getattr_ret < 0) return getattr_ret;
            int dr = download_from_server(path, cache_path);
            if (dr < 0) return dr;
            int fd = open(cache_path.c_str(), O_RDWR);
            if (fd < 0) return -errno;
            int r = ftruncate(fd, newsize);
            if (r < 0) { close(fd); return -errno; }
            int up = upload_to_server(path, fd);
            close(fd);
            return up < 0 ? up : 0;
        }
    }

    int ARG_COUNT = 3;
    void **args = new void*[ARG_COUNT];
    int arg_types[ARG_COUNT + 1];

    int pathlen = strlen(path) + 1;
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;

    long newsize_long = (long)newsize;
    arg_types[1] = (1u << ARG_INPUT) | (ARG_LONG << 16u);
    args[1] = (void *)&newsize_long;

    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = (void *)&retcode;

    arg_types[3] = 0;

    int rpc_ret = rpcCall((char *)"truncate", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("truncate rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    delete []args;
    return fxn_ret;
}

int watdfs_cli_fsync(void *userdata, const char *path,
                     struct fuse_file_info *fi) {
    DLOG("watdfs_cli_fsync called for '%s'", path);
    if (fi->fh) {
        open_file *of = reinterpret_cast<open_file *>(fi->fh);
        if ((of->flags & O_ACCMODE) == O_RDONLY) return -EINVAL;
        int r = upload_to_server(path, of->local_fd);
        if (r < 0) return r;
        struct stat local_st;
        fstat(of->local_fd, &local_st);
        of->T_client = local_st.st_mtime;
        of->T_server = of->T_client;
        of->Tc = time(nullptr);
        of->dirty = false;
        return 0;
    }

    int ARG_COUNT = 3;
    void **args = new void*[ARG_COUNT];
    int arg_types[ARG_COUNT + 1];

    int pathlen = strlen(path) + 1;
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;

    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    args[1] = (void *)fi;

    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = (void *)&retcode;

    arg_types[3] = 0;

    int rpc_ret = rpcCall((char *)"fsync", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("fsync rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    delete []args;
    return fxn_ret;
}

// CHANGE METADATA
int watdfs_cli_utimensat(void *userdata, const char *path,
                       const struct timespec ts[2]) {
    DLOG("watdfs_cli_utimensat called for '%s'", path);
    cli_state *state = static_cast<cli_state *>(userdata);
    if (state) {
        std::string np = norm_path(path);
        auto it = state->open_files.find(np);
        if (it != state->open_files.end()) {
            open_file *of = it->second;
            if ((of->flags & O_ACCMODE) == O_RDONLY) return -EMFILE;
            std::string cache_path = get_cache_path(state, path);
            if (utimensat(AT_FDCWD, cache_path.c_str(), ts, 0) < 0) return -errno;
            of->dirty = true;
            maybe_flush_write(state, path, of);
            return 0;
        }
        if (state->path_to_cache) {
            std::string cache_path = get_cache_path(state, path);
            ensure_cache_dir(state, cache_path);
            int dr = download_from_server(path, cache_path);
            if (dr < 0) return dr;
            if (utimensat(AT_FDCWD, cache_path.c_str(), ts, 0) < 0) return -errno;
            int fd = open(cache_path.c_str(), O_RDONLY);
            if (fd < 0) return -errno;
            int up = upload_to_server(path, fd);
            close(fd);
            return up < 0 ? up : 0;
        }
    }

    int ARG_COUNT = 3;
    void **args = new void*[ARG_COUNT];
    int arg_types[ARG_COUNT + 1];

    int pathlen = strlen(path) + 1;
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;

    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)(sizeof(struct timespec) * 2);
    args[1] = (void *)ts;

    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = (void *)&retcode;

    arg_types[3] = 0;

    int rpc_ret = rpcCall((char *)"utimensat", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("utimensat rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    delete []args;
    return fxn_ret;
}
