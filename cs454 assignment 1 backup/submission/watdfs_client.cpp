//
// Starter code for CS 454/654
// You SHOULD change this file
//

#include "watdfs_client.h"
#include "debug.h"
INIT_LOG

#include "rpc.h"

// SETUP AND TEARDOWN
void *watdfs_cli_init(struct fuse_conn_info *conn, const char *path_to_cache,
                      time_t cache_interval, int *ret_code) {
    // Set up the RPC library by calling `rpcClientInit`.
    int rpc_init_ret = rpcClientInit();

    // Check the return code of the `rpcClientInit` call
    // `rpcClientInit` may fail, for example, if an incorrect port was exported.
    if (rpc_init_ret < 0) {
        DLOG("Failed to initialize RPC Client with error: %d", rpc_init_ret);
        *ret_code = -EINVAL; // Return error code
        return nullptr;
    }

    // Initialize any global state that you require for the assignment and return it.
    // The value that you return here will be passed as userdata in other functions.
    // In A1, you might not need it, so you can return `nullptr`.
    void *userdata = nullptr;

    // TODO: save `path_to_cache` and `cache_interval` (for A3/P2).

    // Set `ret_code` to 0 if everything above succeeded else some appropriate
    // non-zero value.
    *ret_code = 0;

    // Return pointer to global state data.
    return userdata;
}

void watdfs_cli_destroy(void *userdata) {
    // Clean up your userdata state.
    // For P1, userdata is nullptr, so nothing to clean up.
    (void)userdata;

    // Tear down the RPC library by calling `rpcClientDestroy`.
    rpcClientDestroy();
}

// GET FILE ATTRIBUTES
int watdfs_cli_getattr(void *userdata, const char *path, struct stat *statbuf) {
    // SET UP THE RPC CALL
    DLOG("watdfs_cli_getattr called for '%s'", path);
    
    // getattr has 3 arguments.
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
                   (unsigned int)sizeof(struct stat);
    args[1] = (void *)statbuf;

    // The third argument is the return code, an output only argument, which is
    // an integer.
    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);

    // The return code is not an array, so we need to hand args[2] an int*.
    // The int* could be the address of an integer located on the stack, or use
    // a heap allocated integer, in which case it should be freed.
    args[2] = (void *)&retcode;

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
    (void)userdata;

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
    delete []args;
    return fxn_ret;
}
int watdfs_cli_open(void *userdata, const char *path,
                    struct fuse_file_info *fi) {
    DLOG("watdfs_cli_open called for '%s'", path);
    (void)userdata;

    int ARG_COUNT = 3;
    void **args = new void*[ARG_COUNT];
    int arg_types[ARG_COUNT + 1];

    int pathlen = strlen(path) + 1;
    arg_types[0] = (1u << ARG_INPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)pathlen;
    args[0] = (void *)path;

    // fi is both input and output (server fills fi->fh)
    arg_types[1] = (1u << ARG_INPUT) | (1u << ARG_OUTPUT) | (1u << ARG_ARRAY) | (ARG_CHAR << 16u) | (unsigned int)sizeof(struct fuse_file_info);
    args[1] = (void *)fi;

    int retcode;
    arg_types[2] = (1u << ARG_OUTPUT) | (ARG_INT << 16u);
    args[2] = (void *)&retcode;

    arg_types[3] = 0;

    int rpc_ret = rpcCall((char *)"open", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("open rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    delete []args;
    return fxn_ret;
}

int watdfs_cli_release(void *userdata, const char *path,
                       struct fuse_file_info *fi) {
    DLOG("watdfs_cli_release called for '%s'", path);
    (void)userdata;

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

    int rpc_ret = rpcCall((char *)"release", arg_types, args);
    int fxn_ret = 0;
    if (rpc_ret < 0) {
        DLOG("release rpc failed with error '%d'", rpc_ret);
        fxn_ret = -EINVAL;
    } else {
        fxn_ret = retcode;
    }
    delete []args;
    return fxn_ret;
}

// READ AND WRITE DATA
int watdfs_cli_read(void *userdata, const char *path, char *buf, size_t size,
                    off_t offset, struct fuse_file_info *fi) {
    DLOG("watdfs_cli_read called for '%s', size=%zu, offset=%ld", path, size, offset);
    (void)userdata;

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

        if (retcode < 0) {
            // Error from server
            delete []read_buf;
            delete []args;
            return retcode;
        }

        // Copy data from read_buf to buf
        memcpy(buf + total_read, read_buf, (size_t)retcode);
        total_read += retcode;
        remaining -= (size_t)retcode;
        current_offset += retcode;

        delete []read_buf;
        delete []args;

        // If we read less than requested, we hit EOF
        if ((size_t)retcode < chunk_size) {
            break;
        }
    }

    return total_read;
}
int watdfs_cli_write(void *userdata, const char *path, const char *buf,
                     size_t size, off_t offset, struct fuse_file_info *fi) {
    DLOG("watdfs_cli_write called for '%s', size=%zu, offset=%ld", path, size, offset);
    (void)userdata;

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

        if (retcode < 0) {
            // Error from server
            delete []args;
            return retcode;
        }

        total_written += retcode;
        remaining -= (size_t)retcode;
        current_offset += retcode;

        delete []args;

        // If we wrote less than requested, stop
        if ((size_t)retcode < chunk_size) {
            break;
        }
    }

    return total_written;
}
int watdfs_cli_truncate(void *userdata, const char *path, off_t newsize) {
    DLOG("watdfs_cli_truncate called for '%s', newsize=%ld", path, newsize);
    (void)userdata;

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
    (void)userdata;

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
    (void)userdata;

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
