#include "include/kernel.h"
#include "include/select.h"

#include <stdlib.h>
#include <string.h>
#include <limits.h>

struct posix_message {
    struct posix_message *next;
    uint32_t length;
    int32_t type;
    uint8_t data[];
};
struct posix_message_queue {
    uint32_t refs;
    int id, removed;
    posix_message_info info;
    posix_message *head, *tail;
};
struct posix_mqueue {
    uint32_t refs, uid, gid, mode, maxmsg, msgsize, count;
    char name[WASTE_MQ_NAME_MAX + 1];
    posix_message *head;
};
struct posix_mqueue_description {
    uint32_t refs;
    int flags;
    posix_mqueue *queue;
};
struct posix_message_namespace {
    uint32_t refs, next_id;
    posix_message_queue *queues[WASTE_MESSAGE_QUEUE_MAX];
    /* Includes unlinked queues until the last open description/wait closes,
     * so unlink/recreate cannot bypass the sandbox's object bound. */
    posix_mqueue *named[WASTE_MQ_MAX];
};

static posix_message_namespace *message_namespace_create(void);
static void message_namespace_release(posix_message_namespace *);
static void message_queue_release(posix_message_queue *);
static int message_wait_ready(posix_kernel *, const posix_wait_record *);
static void mqueue_description_release(posix_mqueue_description *);
static void mqueue_queue_release(posix_mqueue *);
static int mqueue_wait_ready(posix_kernel *, const posix_wait_record *);
static void aio_release(posix_aio_request *);
static int aio_wait_ready(const posix_wait_record *);

/* --- Internal helpers --- */

static void metadata_set_now(const posix_kernel *kernel,
                             posix_path_metadata *metadata) {
    uint64_t now = posix_kernel_realtime_now(kernel);
    metadata->mtime_sec = (int64_t)(now / UINT64_C(1000000000));
    metadata->mtime_nsec = (int64_t)(now % UINT64_C(1000000000));
}

static posix_ofd *ofd_alloc(posix_ofd_kind kind) {
    posix_ofd *ofd = calloc(1, sizeof(posix_ofd));
    if (!ofd) return NULL;
    ofd->status = calloc(1, sizeof(*ofd->status));
    if (!ofd->status) { free(ofd); return NULL; }
    ofd->status->refs = 1;
    ofd->kind = kind;
    ofd->ref_count = 1;
    ofd->input_handle = ofd->output_handle = -1;
    return ofd;
}

static void ofd_retain(posix_ofd *ofd) {
    if (ofd) ofd->ref_count++;
}

/* Decrement the pipe endpoint count for this OFD kind.  Called once per
   fd close (not once per OFD destruction) so that the pipe's reader/writer
   tallies track open descriptors, not OFD objects. */
static void pipe_count_dec(posix_ofd *ofd) {
    if (!ofd || (ofd->kind != POSIX_OFD_PIPE_READ &&
                 ofd->kind != POSIX_OFD_PIPE_WRITE)) return;
    if (ofd->kind == POSIX_OFD_PIPE_READ) ofd->pipe->readers--;
    else if (ofd->kind == POSIX_OFD_PIPE_WRITE) ofd->pipe->writers--;
}

static void ofd_release(posix_ofd *ofd) {
    if (!ofd || --ofd->ref_count > 0) return;
    switch (ofd->kind) {
    case POSIX_OFD_TERMINAL:
    case POSIX_OFD_STREAM:
        free(ofd->terminal.input);
        break;
    case POSIX_OFD_REGULAR:
        posix_kernel_file_release(ofd->regular.file);
        break;
    case POSIX_OFD_NULL:
        posix_kernel_file_release(ofd->null_device.file);
        break;
    case POSIX_OFD_DIRECTORY:
        break;
    case POSIX_OFD_PIPE_READ:
    case POSIX_OFD_PIPE_WRITE:
        if (ofd->pipe->readers == 0 && ofd->pipe->writers == 0) {
            free(ofd->pipe->buffer);
            free(ofd->pipe);
        }
        break;
    }
    if (--ofd->status->refs == 0) free(ofd->status);
    free(ofd);
}

static void wait_release_ofds(posix_wait_record *wait) {
    if (!wait) return;
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
        ofd_release(wait->fd_ofds[fd]);
        wait->fd_ofds[fd] = NULL;
    }
}

static int wait_fd_interested(const posix_wait_record *wait, int fd) {
    return posix_fd_isset(fd, &wait->readfds) ||
           posix_fd_isset(fd, &wait->writefds) ||
           posix_fd_isset(fd, &wait->exceptfds);
}

static int wait_snapshot_ofds(posix_kernel *kernel, posix_wait_record *wait) {
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
        if (!wait_fd_interested(wait, fd)) continue;
        posix_ofd *ofd = kernel->fds[fd].ofd;
        if (!ofd) {
            wait_release_ofds(wait);
            return -POSIX_EBADF;
        }
        if (ofd->ref_count == INT_MAX) {
            wait_release_ofds(wait);
            return -POSIX_EOVERFLOW;
        }
        ofd_retain(ofd);
        wait->fd_ofds[fd] = ofd;
    }
    return 0;
}

static int wait_fd_identity_changed(const posix_kernel *kernel,
                                    const posix_wait_record *wait) {
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
        if (wait_fd_interested(wait, fd) &&
            kernel->fds[fd].ofd != wait->fd_ofds[fd]) return 1;
    }
    return 0;
}

/* File views own stable storage independently of inode-data reallocations.
 * Shared mapped writes land there; descriptor reads publish only the requested
 * bytes into the inode, and descriptor writes refresh only their changed range.
 * Bytes after EOF are never published as file contents. */
static void file_copy_views(posix_file_object *object, uint64_t offset,
                             size_t length, int to_file) {
    if (!object || offset >= object->data_capacity || !length) return;
    size_t available = object->data_capacity - (size_t)offset;
    if (length > available) length = available;
    uint64_t end = offset + length;
    for (posix_file_view *view = object->views; view; view = view->next) {
        uint64_t first = offset > view->offset ? offset : view->offset;
        uint64_t last = end < view->offset + view->length ?
            end : view->offset + view->length;
        if (first >= last) continue;
        uint8_t *file_bytes = object->data + (size_t)first;
        uint8_t *view_bytes = view->data + (size_t)(first - view->offset);
        if (to_file) memcpy(file_bytes, view_bytes, (size_t)(last - first));
        else memcpy(view_bytes, file_bytes, (size_t)(last - first));
    }
}

void posix_kernel_file_sync_views(posix_file_object *object) {
    if (object) file_copy_views(object, 0, object->data_capacity, 1);
}

posix_file_view *posix_kernel_file_find_view(posix_file_object *object,
                                             uint64_t offset, size_t length) {
    if (!object) return NULL;
    for (posix_file_view *view = object->views; view; view = view->next)
        if (view->offset == offset && view->length == length) return view;
    return NULL;
}

int posix_kernel_file_add_view(posix_file_object *object, uint64_t offset,
                               size_t length, uint8_t *data, void *backing,
                               void (*release)(void *)) {
    if (!object || object->metadata.kind != POSIX_NODE_REGULAR ||
        !length || offset > UINT64_MAX - length || !data || !backing || !release)
        return -POSIX_EINVAL;
    for (posix_file_view *view = object->views; view; view = view->next)
        if (offset < view->offset + view->length && view->offset < offset + length)
            return -POSIX_EEXIST;
    posix_file_view *view = malloc(sizeof(*view));
    if (!view) return -POSIX_ENOMEM;
    *view = (posix_file_view){offset, length, data, backing, release, object->views};
    object->views = view;
    return 0;
}

int posix_kernel_file_remove_view(posix_file_object *object, posix_file_view *view) {
    if (!object || !view) return -POSIX_EINVAL;
    posix_file_view **link = &object->views;
    while (*link && *link != view) link = &(*link)->next;
    if (!*link) return -POSIX_EINVAL;
    file_copy_views(object, view->offset, view->length, 1);
    *link = view->next;
    view->release(view->backing);
    free(view);
    return 0;
}

void posix_kernel_file_zero_view_tails(posix_file_object *object,
                                      uint64_t offset, uint64_t length) {
    if (!object || offset > UINT64_MAX - length) return;
    uint64_t end = offset + length;
    for (posix_file_view *view = object->views; view; view = view->next) {
        uint64_t first = offset > view->offset ? offset : view->offset;
        if (first < object->data_capacity) first = object->data_capacity;
        uint64_t last = end < view->offset + view->length ? end : view->offset + view->length;
        if (first < last) memset(view->data + (size_t)(first - view->offset), 0, (size_t)(last - first));
    }
}

static int file_object_resize(posix_file_object *object, size_t size) {
    size_t extra = object->metadata.kind == POSIX_NODE_SYMLINK;
    if (size > SIZE_MAX - extra || size > WASTE_FILE_MAX_BYTES) return 0;
    size_t allocated = size + extra;
    size_t old_capacity = object->data_capacity + extra;
    uint64_t old_charge = object->resource_bytes;
    uint64_t added = allocated > old_charge ? allocated - old_charge : 0;
    if (!waste_resource_reserve(object->resources, WASTE_RESOURCE_FILESYSTEM, added)) return 0;
    posix_kernel_file_sync_views(object);
    size_t old_size = object->data_capacity;
    uint8_t *data = realloc(object->data, allocated);
    if (!data && allocated) {
        waste_resource_release(object->resources, WASTE_RESOURCE_FILESYSTEM, added);
        return 0;
    }
    if (allocated > old_capacity) memset(data + old_capacity, 0, allocated - old_capacity);
    if (extra) data[size] = 0;
    if (old_charge > allocated)
        waste_resource_release(object->resources, WASTE_RESOURCE_FILESYSTEM, old_charge - allocated);
    object->data = data;
    object->data_capacity = size;
    object->resource_bytes = allocated;
    if (size > old_size) file_copy_views(object, old_size, size - old_size, 0);
    if (size < old_size) {
        for (posix_file_view *view = object->views; view; view = view->next) {
            size_t valid = size > view->offset ? (size_t)(size - view->offset) : 0;
            if (valid < view->length) memset(view->data + valid, 0, view->length - valid);
        }
    }
    return 1;
}

static posix_file_object *file_object_create_common(const uint8_t *data,
                                                    uint8_t *adopted,
                                                    size_t length,
                                                    const posix_path_metadata *metadata,
                                                    waste_resource_budget *resources) {
    posix_file_object *object = calloc(1, sizeof(*object));
    if (!object) return NULL;
    object->refs = 1;
    object->inode = metadata->inode;
    object->metadata = *metadata;
    object->resources = resources;
    int symlink = metadata->kind == POSIX_NODE_SYMLINK;
    if (adopted && !symlink && length > 0) {
        if (length > WASTE_FILE_MAX_BYTES ||
            !waste_resource_reserve(resources, WASTE_RESOURCE_FILESYSTEM, length)) {
            free(object);
            return NULL;
        }
        object->data = adopted;
        object->data_capacity = length;
        object->resource_bytes = length;
        return object;
    }
    if (length || symlink) {
        if (!file_object_resize(object, length)) { free(object); return NULL; }
        if (length) memcpy(object->data, data, length);
        if (symlink) object->data[length] = 0;
        object->data_capacity = length;
    }
    if (adopted) free(adopted);
    return object;
}

static posix_file_object *file_object_create(const uint8_t *data,
                                             size_t length,
                                             const posix_path_metadata *metadata,
                                             waste_resource_budget *resources) {
    return file_object_create_common(data, NULL, length, metadata, resources);
}

static posix_path_metadata *node_metadata(posix_kernel_path_node *node) {
    return node->file ? &node->file->metadata : &node->metadata;
}

uint32_t posix_kernel_file_link_count(const posix_kernel *kernel,
                                      const posix_file_object *object) {
    uint32_t count = 0;
    if (!kernel || !object) return 0;
    for (int i = 0; i < kernel->path_node_count; i++)
        if (kernel->path_nodes[i].file == object) count++;
    return count;
}

uint64_t posix_kernel_allocate_inode(posix_kernel *kernel) {
    /* Fork shares this allocator, not mutable engine-global state. Deleted
     * entries and independently created child files cannot reuse an inode. */
    if (!kernel || !kernel->inode_sequence || kernel->inode_sequence->next == UINT64_MAX)
        return 0;
    return kernel->inode_sequence->next++;
}

void posix_file_object_retain(posix_file_object *object) {
    if (object && object->refs != UINT32_MAX) object->refs++;
}

void posix_kernel_file_release(posix_file_object *object) {
    if (!object || !object->refs || --object->refs > 0) return;
    while (object->views) {
        posix_file_view *view = object->views;
        object->views = view->next;
        view->release(view->backing);
        free(view);
    }
    waste_resource_release(object->resources, WASTE_RESOURCE_FILESYSTEM, object->resource_bytes);
    free(object->data);
    free(object);
}

posix_shm_namespace *posix_shm_namespace_create(void) {
    posix_shm_namespace *namespace_ = calloc(1, sizeof(*namespace_));
    if (namespace_) namespace_->refs = 1;
    return namespace_;
}

void posix_shm_namespace_retain(posix_shm_namespace *namespace_) {
    if (namespace_ && namespace_->refs != UINT32_MAX) namespace_->refs++;
}

void posix_shm_namespace_release(posix_shm_namespace *namespace_) {
    if (!namespace_ || !namespace_->refs || --namespace_->refs > 0) return;
    for (uint32_t i = 0; i < namespace_->count; i++)
        posix_kernel_file_release(namespace_->objects[i].file);
    free(namespace_);
}

posix_shm_namespace *posix_shm_namespace_clone(
        const posix_shm_namespace *source) {
    posix_shm_namespace *clone;
    if (!source) return NULL;
    clone = posix_shm_namespace_create();
    if (!clone) return NULL;
    clone->count = source->count;
    for (uint32_t i = 0; i < source->count; i++) {
        clone->objects[i] = source->objects[i];
        posix_kernel_file_sync_views(source->objects[i].file);
        clone->objects[i].file = file_object_create(
            source->objects[i].file->data,
            source->objects[i].file->data_capacity,
            &source->objects[i].file->metadata, source->objects[i].file->resources);
        if (!clone->objects[i].file) {
            posix_shm_namespace_release(clone);
            return NULL;
        }
    }
    return clone;
}

static int kernel_find_free_fd(posix_kernel *k, int from) {
    for (int i = from; i < (int)k->nofile_cur; i++)
        if (!k->fds[i].ofd) return i;
    return -POSIX_EMFILE;
}

static int fd_valid(int fd) {
    return fd >= 0 && fd < POSIX_KERNEL_FD_MAX;
}

static int kernel_wait_read(posix_kernel *kernel, int fd, int minimum);

static int terminal_wait_with_timeout(posix_kernel *kernel, int fd,
                                      uint8_t vtime, int count) {
    posix_ofd *ofd = kernel->fds[fd].ofd;
    int minimum = (ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) ?
        0 : ofd->terminal.termios.cc[POSIX_TERMIOS_VMIN];
    if (minimum > count) minimum = count;
    int result = kernel_wait_read(kernel, fd, minimum);
    if (result == -POSIX_EAGAIN && vtime > 0 && kernel->clock_now &&
        !posix_kernel_thread(kernel)->wait.has_deadline) {
        uint64_t now = kernel->clock_now(kernel->clock_data);
        uint64_t duration = (uint64_t)vtime * UINT64_C(100000000);
        posix_kernel_thread(kernel)->wait.has_deadline = 1;
        posix_kernel_thread(kernel)->wait.deadline_ns = now > UINT64_MAX - duration ?
            UINT64_MAX : now + duration;
    }
    return result;
}

/* --- Engine-owned pathname namespace --- */

static size_t bounded_length(const char *text) {
    if (!text) return 0;
    size_t length = 0;
    while (length < POSIX_PATH_NODE_NAME_MAX && text[length]) length++;
    return length;
}

static int path_normalize_from(const char *base, const uint8_t *path,
                               size_t length, char *out) {
    if (!base || !path || !out || length == 0 || length >= POSIX_PATH_MAX)
        return -POSIX_EINVAL;
    size_t cwd_length = bounded_length(base);
    if (cwd_length == 0 || cwd_length >= POSIX_PATH_MAX) return -POSIX_EINVAL;
    char combined[POSIX_PATH_MAX * 2];
    size_t combined_length = 0;
    if (path[0] != '/') {
        if (cwd_length + 1 + length >= sizeof(combined)) return -POSIX_EINVAL;
        memcpy(combined, base, cwd_length);
        combined[cwd_length] = '/';
        combined_length = cwd_length + 1;
    }
    if (combined_length + length >= sizeof(combined)) return -POSIX_EINVAL;
    for (size_t i = 0; i < length; i++) {
        if (path[i] == 0) return -POSIX_EINVAL;
        combined[combined_length++] = (char)path[i];
    }
    size_t segment_start[POSIX_PATH_MAX / 2];
    size_t segment_length[POSIX_PATH_MAX / 2];
    size_t segments = 0;
    size_t at = 0;
    while (at < combined_length) {
        while (at < combined_length && combined[at] == '/') at++;
        size_t start = at;
        while (at < combined_length && combined[at] != '/') at++;
        size_t part_length = at - start;
        if (part_length == 0 || (part_length == 1 && combined[start] == '.')) continue;
        if (part_length == 2 && combined[start] == '.' && combined[start + 1] == '.') {
            if (segments > 0) segments--;
            continue;
        }
        if (segments >= sizeof(segment_start) / sizeof(segment_start[0]) ||
            part_length >= POSIX_PATH_NODE_NAME_MAX) return -POSIX_EINVAL;
        segment_start[segments] = start;
        segment_length[segments] = part_length;
        segments++;
    }
    size_t out_length = 1;
    out[0] = '/';
    for (size_t i = 0; i < segments; i++) {
        if (out_length > 1) out[out_length++] = '/';
        if (out_length + segment_length[i] >= POSIX_PATH_NODE_NAME_MAX)
            return -POSIX_EINVAL;
        memcpy(out + out_length, combined + segment_start[i], segment_length[i]);
        out_length += segment_length[i];
    }
    out[out_length] = 0;
    return 0;
}

static int path_normalize(const posix_kernel *kernel, const uint8_t *path,
                          size_t length, char *out) {
    return kernel ? path_normalize_from(kernel->cwd, path, length, out) :
        -POSIX_EINVAL;
}

static posix_kernel_path_node *path_find(posix_kernel *kernel,
                                         const char *normalized) {
    for (int i = 0; i < kernel->path_node_count; i++)
        if (strcmp(kernel->path_nodes[i].path, normalized) == 0)
            return &kernel->path_nodes[i];
    return NULL;
}

static int kernel_group_member(const posix_kernel *kernel, uint32_t gid) {
    if (kernel->gid == gid) return 1;
    for (uint32_t i = 0; i < kernel->supplementary_count; i++)
        if (kernel->supplementary_groups[i] == gid) return 1;
    return 0;
}

static int path_search_directory(posix_kernel *kernel, const char *path) {
    posix_kernel_path_node *node = path_find(kernel, path);
    if (!node) return -POSIX_ENOENT;
    if (node->metadata.kind != POSIX_NODE_DIRECTORY) return -POSIX_ENOTDIR;
    const posix_path_metadata *metadata = node_metadata(node);
    if (kernel->uid != 0) {
        uint32_t permissions = metadata->uid == kernel->uid ?
            metadata->mode >> 6 : (kernel_group_member(kernel, metadata->gid) ?
                                   metadata->mode >> 3 : metadata->mode);
        if (!(permissions & 1u)) return -POSIX_EACCES;
    }
    return 0;
}

/* Walk components before consuming ..; relative links start at their parent.
 * missing_final is reserved for namespace creation. Input is never retained. */
static int path_resolve_at(posix_kernel *kernel, int directory,
                           const uint8_t *path, size_t length, int follow,
                           int missing_final, char *out) {
    if (!kernel || !path || !out) return -POSIX_EFAULT;
    if (!length || length >= POSIX_PATH_MAX) return -POSIX_EINVAL;
    const char *base = kernel->cwd;
    if (path[0] != '/' && directory != POSIX_AT_FDCWD) {
        if (!fd_valid(directory) || !kernel->fds[directory].ofd)
            return -POSIX_EBADF;
        const posix_ofd *ofd = kernel->fds[directory].ofd;
        if (ofd->kind != POSIX_OFD_DIRECTORY || !ofd->directory.node)
            return -POSIX_ENOTDIR;
        base = ofd->directory.node->path;
    }
    char pending[POSIX_PATH_MAX];
    for (size_t i = 0; i < length; i++) {
        if (!path[i]) return -POSIX_EINVAL;
        pending[i] = (char)path[i];
    }
    pending[length] = 0;
    memcpy(out, path[0] == '/' ? "/" : base,
           path[0] == '/' ? 2 : strlen(base) + 1);
    size_t at = 0;
    unsigned links = 0;
    while (pending[at]) {
        while (pending[at] == '/') at++;
        if (!pending[at]) {
            if (strcmp(out, "/") != 0) {
                int search = path_search_directory(kernel, out);
                if (search < 0) return search;
            }
            break;
        }
        int search = path_search_directory(kernel, out);
        if (search < 0) return search;
        size_t start = at;
        while (pending[at] && pending[at] != '/') at++;
        size_t part = at - start;
        size_t next = at;
        while (pending[next] == '/') next++;
        int last = !pending[next];
        if (part == 1 && pending[start] == '.') continue;
        if (part == 2 && pending[start] == '.' && pending[start + 1] == '.') {
            char *separator = out + strlen(out);
            while (separator > out && *separator != '/') separator--;
            if (separator == out) out[1] = 0;
            else if (separator) *separator = 0;
            continue;
        }
        char candidate[POSIX_PATH_NODE_NAME_MAX];
        size_t base_length = strlen(out);
        size_t prefix = base_length + (base_length > 1);
        if (prefix + part >= sizeof(candidate)) return -POSIX_ENAMETOOLONG;
        memcpy(candidate, out, base_length);
        if (base_length > 1) candidate[base_length] = '/';
        memcpy(candidate + prefix, pending + start, part);
        candidate[prefix + part] = 0;
        posix_kernel_path_node *node = path_find(kernel, candidate);
        if (!node) {
            if (!last || !missing_final) return -POSIX_ENOENT;
            memcpy(out, candidate, prefix + part + 1);
            return 0;
        }
        if (node->metadata.kind == POSIX_NODE_SYMLINK && (!last || follow)) {
            if (++links > 8) return -POSIX_ELOOP;
            if (!node->file || !node->file->data || !node->file->data[0])
                return -POSIX_ENOENT;
            const char *link_target = (const char *)node->file->data;
            size_t target = node->file->data_capacity;
            size_t rest = strlen(pending + at);
            if (target + rest >= sizeof(pending)) return -POSIX_ENAMETOOLONG;
            memmove(pending + target, pending + at, rest + 1);
            memcpy(pending, link_target, target);
            if (pending[0] == '/') memcpy(out, "/", 2);
            at = 0;
            continue;
        }
        if (pending[at] && node->metadata.kind != POSIX_NODE_DIRECTORY)
            return -POSIX_ENOTDIR;
        memcpy(out, candidate, prefix + part + 1);
    }
    return 0;
}

static int path_prefix_is_file(const posix_kernel *kernel, const char *path) {
    char prefix[POSIX_PATH_NODE_NAME_MAX];
    size_t length = strlen(path);
    for (size_t at = 1; at < length; at++) {
        if (path[at] != '/') continue;
        if (at >= sizeof(prefix)) return 0;
        memcpy(prefix, path, at);
        prefix[at] = 0;
        for (int i = 0; i < kernel->path_node_count; i++) {
            const posix_kernel_path_node *node = &kernel->path_nodes[i];
            if (strcmp(node->path, prefix) == 0 &&
                node->metadata.kind != POSIX_NODE_DIRECTORY)
                return 1;
        }
    }
    return 0;
}

int posix_kernel_path_add(posix_kernel *kernel, const char *path,
                          const posix_path_metadata *metadata) {
    return posix_kernel_path_add_data(kernel, path, metadata, NULL, 0);
}

static int path_install_object_common(posix_kernel *kernel, const char *path,
                                      const posix_path_metadata *metadata,
                                      const uint8_t *data, uint8_t *adopted,
                                      size_t data_length) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    int result = path_normalize(kernel, (const uint8_t *)path,
                                bounded_length(path), normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node && kernel->path_node_count >= POSIX_PATH_NODE_MAX)
        return -POSIX_ENOMEM;
    posix_file_object *file = metadata->kind != POSIX_NODE_DIRECTORY ?
        file_object_create_common(data, adopted, data_length, metadata, kernel->resources) : NULL;
    if (metadata->kind != POSIX_NODE_DIRECTORY && !file) return -POSIX_ENOMEM;
    if (metadata->kind == POSIX_NODE_DIRECTORY && adopted) free(adopted);
    if (!node) {
        node = &kernel->path_nodes[kernel->path_node_count++];
        memset(node, 0, sizeof(*node));
        memcpy(node->path, normalized, strlen(normalized) + 1);
    }
    posix_kernel_file_release(node->file);
    node->file = file;
    node->metadata = *metadata;
    if (file) file->metadata.size = (int64_t)data_length;
    if (kernel->inode_sequence && metadata->inode >= kernel->inode_sequence->next)
        kernel->inode_sequence->next = metadata->inode == UINT64_MAX ?
            UINT64_MAX : metadata->inode + 1;
    return 0;
}

static int path_install_object(posix_kernel *kernel, const char *path,
                               const posix_path_metadata *metadata,
                               const uint8_t *data, size_t data_length) {
    return path_install_object_common(kernel, path, metadata, data, NULL, data_length);
}

int posix_kernel_path_add_data(posix_kernel *kernel, const char *path,
                               const posix_path_metadata *metadata,
                               const uint8_t *data, size_t data_length) {
    if (!kernel || !path || !metadata ||
        posix_path_metadata_validate(metadata) < 0) return -POSIX_EINVAL;
    if (metadata->kind != POSIX_NODE_REGULAR && data_length != 0)
        return -POSIX_EINVAL;
    if (data_length > 0 && !data) return -POSIX_EFAULT;
    size_t length = bounded_length(path);
    if (length == 0 || length >= POSIX_PATH_MAX) return -POSIX_EINVAL;
    return path_install_object(kernel, path, metadata, data, data_length);
}

int posix_kernel_path_take_data(posix_kernel *kernel, const char *path,
                                const posix_path_metadata *metadata,
                                uint8_t *data, size_t data_length) {
    if (!kernel || !path || !metadata ||
        posix_path_metadata_validate(metadata) < 0) return -POSIX_EINVAL;
    if (metadata->kind != POSIX_NODE_REGULAR && data_length != 0)
        return -POSIX_EINVAL;
    if (data_length > 0 && !data) return -POSIX_EFAULT;
    size_t length = bounded_length(path);
    if (length == 0 || length >= POSIX_PATH_MAX) return -POSIX_EINVAL;
    return path_install_object_common(kernel, path, metadata, data, data, data_length);
}

int posix_kernel_path_add_symlink(posix_kernel *kernel, const char *path,
                                  const posix_path_metadata *metadata,
                                  const char *target) {
    if (!kernel || !path || !target || !metadata ||
        metadata->kind != POSIX_NODE_SYMLINK ||
        posix_path_metadata_validate(metadata) < 0) return -POSIX_EINVAL;
    size_t target_length = 0;
    while (target_length < POSIX_PATH_MAX && target[target_length]) target_length++;
    if (!target_length) return -POSIX_ENOENT;
    if (target_length == POSIX_PATH_MAX) return -POSIX_ENAMETOOLONG;
    return path_install_object(kernel, path, metadata,
                                (const uint8_t *)target, target_length);
}

int posix_kernel_linkat(posix_kernel *kernel,
                        int old_directory, const uint8_t *old_path, size_t old_length,
                        int new_directory, const uint8_t *new_path, size_t new_length,
                        int flags) {
    if (!kernel || !old_path || !new_path) return -POSIX_EFAULT;
    if (flags & ~POSIX_AT_SYMLINK_FOLLOW) return -POSIX_EINVAL;
    if (!old_length || !new_length) return -POSIX_ENOENT;
    char source[POSIX_PATH_NODE_NAME_MAX], destination[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, old_directory, old_path, old_length,
                                  !!(flags & POSIX_AT_SYMLINK_FOLLOW), 0, source);
    if (result < 0) return result;
    posix_kernel_path_node *from = path_find(kernel, source);
    if (!from) return -POSIX_ENOENT;
    if (from->metadata.kind == POSIX_NODE_DIRECTORY) return -POSIX_EPERM;
    result = path_resolve_at(kernel, new_directory, new_path, new_length,
                             0, 1, destination);
    if (result < 0) return result;
    if (path_find(kernel, destination)) return -POSIX_EEXIST;
    if (new_path[new_length - 1] == '/') return -POSIX_ENOENT;
    if (!from->file) return -POSIX_EINVAL;
    if (kernel->path_node_count >= POSIX_PATH_NODE_MAX) return -POSIX_ENOMEM;
    posix_kernel_path_node *to = &kernel->path_nodes[kernel->path_node_count++];
    memset(to, 0, sizeof(*to));
    memcpy(to->path, destination, strlen(destination) + 1);
    to->metadata = *node_metadata(from);
    to->file = from->file;
    posix_file_object_retain(to->file);
    return 0;
}

int posix_kernel_symlinkat(posix_kernel *kernel,
                           const uint8_t *target, size_t target_length,
                           int directory, const uint8_t *path, size_t length) {
    if (!kernel || !target || !path) return -POSIX_EFAULT;
    if (!target_length || !length) return -POSIX_ENOENT;
    if (target_length >= POSIX_PATH_MAX) return -POSIX_ENAMETOOLONG;
    for (size_t i = 0; i < target_length; i++)
        if (!target[i]) return -POSIX_EINVAL;
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, directory, path, length, 0, 1, normalized);
    if (result < 0) return result;
    if (path_find(kernel, normalized)) return -POSIX_EEXIST;
    if (path[length - 1] == '/') return -POSIX_ENOENT;
    char copy[POSIX_PATH_MAX];
    memcpy(copy, target, target_length);
    copy[target_length] = 0;
    posix_path_metadata metadata = { POSIX_NODE_SYMLINK, 0777, 0, 0,
        (int64_t)target_length, posix_kernel_allocate_inode(kernel), 0, 0 };
    metadata_set_now(kernel, &metadata);
    return posix_kernel_path_add_symlink(kernel, normalized, &metadata, copy);
}

int posix_kernel_getcwd(const posix_kernel *kernel, char *buffer, size_t capacity) {
    if (!kernel || !buffer || capacity == 0) return -POSIX_EINVAL;
    size_t length = strlen(kernel->cwd) + 1;
    if (length > capacity) return -POSIX_ERANGE;
    memcpy(buffer, kernel->cwd, length);
    return 0;
}

int posix_kernel_path_mkdir(posix_kernel *kernel, const uint8_t *path,
                            size_t length, int mode) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length, 0, 1, normalized);
    if (result < 0) return result;
    if (path_find(kernel, normalized)) return -POSIX_EEXIST;
    if (path_prefix_is_file(kernel, normalized)) return -POSIX_ENOTDIR;
    posix_path_metadata metadata = { POSIX_NODE_DIRECTORY,
        (uint32_t)(mode ? mode : 0777), 0, 0, 0,
        posix_kernel_allocate_inode(kernel), 0, 0 };
    metadata_set_now(kernel, &metadata);
    return posix_kernel_path_add_data(kernel, normalized, &metadata, NULL, 0);
}

int posix_kernel_path_unlink(posix_kernel *kernel, const uint8_t *path,
                             size_t length, int directory) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length, 0, 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return path_prefix_is_file(kernel, normalized) ?
        -POSIX_ENOTDIR : -POSIX_ENOENT;
    if (directory != (node->metadata.kind == POSIX_NODE_DIRECTORY))
        return directory ? -POSIX_ENOTDIR : -POSIX_EISDIR;
    if (directory) {
        size_t prefix = strlen(normalized);
        for (int i = 0; i < kernel->path_node_count; i++) {
            if (kernel->path_nodes[i].path[0] &&
                strncmp(kernel->path_nodes[i].path, normalized, prefix) == 0 &&
                kernel->path_nodes[i].path[prefix] == '/')
                return -POSIX_ENOTEMPTY;
        }
    }
    int index = (int)(node - kernel->path_nodes);
    /* Compaction moves namespace entries, but open descriptions keep their
     * file objects. Rebase surviving entries once in ascending order (also
     * safe for dup aliases); a removed entry no longer supplies metadata. */
    for (int i = index; i < kernel->path_node_count; i++) {
        for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
            posix_ofd *ofd = kernel->fds[fd].ofd;
            if (!ofd) continue;
            posix_kernel_path_node **entry = NULL;
            if (ofd->kind == POSIX_OFD_REGULAR) entry = &ofd->regular.node;
            else if (ofd->kind == POSIX_OFD_DIRECTORY) entry = &ofd->directory.node;
            if (entry && *entry == &kernel->path_nodes[i])
                *entry = i == index ? NULL : &kernel->path_nodes[i - 1];
        }
    }
    posix_kernel_file_release(node->file);
    for (int i = index; i + 1 < kernel->path_node_count; i++)
        kernel->path_nodes[i] = kernel->path_nodes[i + 1];
    memset(&kernel->path_nodes[--kernel->path_node_count], 0,
           sizeof(kernel->path_nodes[0]));
    return 0;
}

int posix_kernel_path_rename(posix_kernel *kernel,
                             const uint8_t *source, size_t source_length,
                             const uint8_t *destination, size_t destination_length) {
    char source_name[POSIX_PATH_NODE_NAME_MAX];
    char destination_name[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, source, source_length,
                                  0, 0, source_name);
    if (result < 0) return result;
    result = path_resolve_at(kernel, POSIX_AT_FDCWD, destination, destination_length,
                             0, 1, destination_name);
    if (result < 0) return result;
    posix_kernel_path_node *from = path_find(kernel, source_name);
    posix_kernel_path_node *to = path_find(kernel, destination_name);
    if (!from) return path_prefix_is_file(kernel, source_name) ?
        -POSIX_ENOTDIR : -POSIX_ENOENT;
    if (from == to || (to && from->file && from->file == to->file)) return 0;
    if (to) {
        if (to->metadata.kind == POSIX_NODE_DIRECTORY) return -POSIX_EISDIR;
        if (from->metadata.kind == POSIX_NODE_DIRECTORY) return -POSIX_ENOTDIR;
        result = posix_kernel_path_unlink(kernel, (const uint8_t *)destination_name,
                                          strlen(destination_name), 0);
        if (result < 0) return result;
        /* Unlink compacts entries and preserves existing open descriptions. */
        from = path_find(kernel, source_name);
        if (!from) return -POSIX_ENOENT;
    }
    if (path_prefix_is_file(kernel, destination_name)) return -POSIX_ENOTDIR;
    size_t length = strlen(destination_name);
    memcpy(from->path, destination_name, length + 1);
    return 0;
}

int posix_kernel_path_readlink(posix_kernel *kernel, const uint8_t *path,
                               size_t length, char *buffer, size_t capacity) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    if (!buffer || capacity == 0) return -POSIX_EINVAL;
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length, 0, 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return path_prefix_is_file(kernel, normalized) ?
        -POSIX_ENOTDIR : -POSIX_ENOENT;
    if (node->metadata.kind != POSIX_NODE_SYMLINK || !node->file)
        return -POSIX_EINVAL;
    size_t target_length = node->file->data_capacity;
    if (target_length > capacity) target_length = capacity;
    memcpy(buffer, node->file->data, target_length);
    return (int)target_length;
}

int posix_kernel_realpath(posix_kernel *kernel, const uint8_t *path,
                          size_t length, char *buffer, size_t capacity) {
    char resolved[POSIX_PATH_NODE_NAME_MAX];
    if (!kernel || !path || !buffer) return -POSIX_EFAULT;
    if (!length) return -POSIX_ENOENT;
    if (length >= POSIX_PATH_MAX) return -POSIX_ENAMETOOLONG;
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length,
                                 1, 0, resolved);
    if (result < 0) return result;
    if (!path_find(kernel, resolved)) return -POSIX_ENOENT;
    size_t resolved_length = strlen(resolved);
    if (capacity <= resolved_length) return -POSIX_ERANGE;
    memcpy(buffer, resolved, resolved_length + 1);
    return (int)resolved_length;
}

int posix_kernel_path_set_cwd(posix_kernel *kernel, const char *path) {
    if (!kernel || !path) return -POSIX_EINVAL;
    size_t length = bounded_length(path);
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, (const uint8_t *)path,
                                 length, 1, 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return path_prefix_is_file(kernel, normalized) ? -POSIX_ENOTDIR : -POSIX_ENOENT;
    if (node->metadata.kind != POSIX_NODE_DIRECTORY) return -POSIX_ENOTDIR;
    memcpy(kernel->cwd, normalized, strlen(normalized) + 1);
    return 0;
}

int posix_kernel_path_set_mtime(posix_kernel *kernel, const uint8_t *path,
                                size_t length, int64_t seconds,
                                int64_t nanoseconds) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    if (!kernel || !path || length == 0 || nanoseconds < 0 ||
        nanoseconds >= 1000000000)
        return -POSIX_EINVAL;
    int result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length, 1, 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return path_prefix_is_file(kernel, normalized) ?
        -POSIX_ENOTDIR : -POSIX_ENOENT;
    node_metadata(node)->mtime_sec = seconds;
    node_metadata(node)->mtime_nsec = nanoseconds;
    return 0;
}

int posix_kernel_path_chmod(posix_kernel *kernel, const uint8_t *path,
                            size_t length, uint32_t mode) {
    return posix_kernel_fchmodat(kernel, POSIX_AT_FDCWD, path, length, mode, 0);
}

int posix_kernel_fchmodat(posix_kernel *kernel, int directory,
                          const uint8_t *path, size_t length,
                          uint32_t mode, int flags) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    if (!kernel) return -POSIX_EINVAL;
    if (flags & ~POSIX_AT_SYMLINK_NOFOLLOW) return -POSIX_EINVAL;
    if (!length) return -POSIX_ENOENT;
    int result = path_resolve_at(kernel, directory, path, length,
        !(flags & POSIX_AT_SYMLINK_NOFOLLOW), 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return -POSIX_ENOENT;
    if (node->metadata.kind == POSIX_NODE_SYMLINK) return -POSIX_EOPNOTSUPP;
    node_metadata(node)->mode = mode & 07777u;
    return 0;
}

static int path_stat_at(posix_kernel *kernel, int directory,
                         const uint8_t *path, size_t length, int follow,
                         posix_path_metadata *metadata, uint32_t *links) {
    if (!kernel || !metadata) return -POSIX_EFAULT;
    if (length >= POSIX_PATH_MAX) return -POSIX_EINVAL;
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    /* A trailing slash requests a directory, even for lstat. */
    int result = path_resolve_at(kernel, directory, path, length,
        follow || (length && path && path[length - 1] == '/'), 0, normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (!node) return -POSIX_ENOENT;
    *metadata = *node_metadata(node);
    if (links) *links = node->file ? posix_kernel_file_link_count(kernel, node->file) : 2;
    if (node->metadata.kind == POSIX_NODE_REGULAR && node->file)
        metadata->size = (int64_t)node->file->data_capacity;
    return 0;
}

int posix_kernel_path_stat(posix_kernel *kernel, const uint8_t *path,
                           size_t length, int follow,
                           posix_path_metadata *metadata) {
    return path_stat_at(kernel, POSIX_AT_FDCWD, path, length, follow, metadata, NULL);
}

int posix_kernel_fstatat_nlink(posix_kernel *kernel, int directory,
                               const uint8_t *path, size_t length, int flags,
                               posix_path_metadata *metadata, uint32_t *links) {
    if (flags & ~POSIX_AT_SYMLINK_NOFOLLOW) return -POSIX_EINVAL;
    if (!length) return -POSIX_ENOENT;
    return path_stat_at(kernel, directory, path, length,
                        !(flags & POSIX_AT_SYMLINK_NOFOLLOW), metadata, links);
}

int posix_kernel_fstatat(posix_kernel *kernel, int directory,
                         const uint8_t *path, size_t length, int flags,
                         posix_path_metadata *metadata) {
    return posix_kernel_fstatat_nlink(kernel, directory, path, length,
                                     flags, metadata, NULL);
}

int posix_kernel_path_access(posix_kernel *kernel, const uint8_t *path,
                             size_t length, int mode, int flags) {
    if (flags != 0 || (mode & ~(POSIX_F_OK | POSIX_X_OK | POSIX_W_OK | POSIX_R_OK)))
        return -POSIX_EINVAL;
    posix_path_metadata metadata;
    int result = posix_kernel_path_stat(kernel, path, length, 1, &metadata);
    if (result < 0 || mode == POSIX_F_OK) return result;
    int permissions = 0;
    if (metadata.mode & 0444) permissions |= POSIX_R_OK;
    if (metadata.mode & 0222) permissions |= POSIX_W_OK;
    if (metadata.mode & 0111) permissions |= POSIX_X_OK;
    return (permissions & mode) == mode ? 0 : -POSIX_EACCES;
}

static int path_snapshot(posix_kernel *kernel, const uint8_t *path,
                         size_t length, size_t maximum_size,
                         uint32_t required_mode, uint8_t **data_out,
                         size_t *length_out,
                         posix_path_metadata *metadata_out,
                         char *resolved_path, size_t path_capacity) {
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    posix_kernel_path_node *node;
    uint8_t *copy = NULL;
    int result;
    if (!kernel || !path || !data_out || !length_out || !metadata_out)
        return -POSIX_EFAULT;
    *data_out = NULL;
    *length_out = 0;
    result = path_resolve_at(kernel, POSIX_AT_FDCWD, path, length, 1, 0, normalized);
    if (result < 0) return result;
    node = path_find(kernel, normalized);
    if (!node) return -POSIX_ENOENT;
    if (node->metadata.kind == POSIX_NODE_DIRECTORY)
        return -POSIX_EISDIR;
    if (node->metadata.kind != POSIX_NODE_REGULAR)
        return -POSIX_ENOENT;
    if (required_mode && !(node_metadata(node)->mode & required_mode))
        return -POSIX_EACCES;
    if (maximum_size != 0 && node->file->data_capacity > maximum_size)
        return -POSIX_E2BIG;
    size_t resolved_length = strlen(node->path);
    if (resolved_path && path_capacity <= resolved_length)
        return -POSIX_ERANGE;
    if (node->file->data_capacity > 0) {
        copy = (uint8_t *)malloc(node->file->data_capacity);
        if (!copy) return -POSIX_ENOMEM;
        posix_kernel_file_sync_views(node->file);
        memcpy(copy, node->file->data, node->file->data_capacity);
    }
    *data_out = copy;
    *length_out = node->file->data_capacity;
    *metadata_out = *node_metadata(node);
    metadata_out->size = (int64_t)node->file->data_capacity;
    if (resolved_path)
        memcpy(resolved_path, node->path, resolved_length + 1);
    return 0;
}

int posix_kernel_path_snapshot(posix_kernel *kernel, const uint8_t *path,
                               size_t length, size_t maximum_size,
                               uint8_t **data_out, size_t *length_out,
                               posix_path_metadata *metadata_out) {
    return path_snapshot(kernel, path, length, maximum_size, 0111u,
                         data_out, length_out, metadata_out, NULL, 0);
}

int posix_kernel_path_read_snapshot(posix_kernel *kernel,
                                    const uint8_t *path, size_t length,
                                    size_t maximum_size, uint8_t **data_out,
                                    size_t *length_out,
                                    posix_path_metadata *metadata_out) {
    return path_snapshot(kernel, path, length, maximum_size, 0444u,
                         data_out, length_out, metadata_out, NULL, 0);
}

int posix_kernel_path_image_snapshot(posix_kernel *kernel,
                                     const uint8_t *path, size_t length,
                                     size_t maximum_size, int executable,
                                     uint8_t **data_out, size_t *length_out,
                                     posix_path_metadata *metadata_out,
                                     char *resolved_path, size_t path_capacity) {
    if (!resolved_path) return -POSIX_EFAULT;
    return path_snapshot(kernel, path, length, maximum_size,
                         executable ? 0111u : 0444u, data_out, length_out,
                         metadata_out, resolved_path, path_capacity);
}

/* --- Lifecycle --- */

/* Attach stdio without replacing the kernel or its mounted filesystem. */
int posix_kernel_attach_terminal(posix_kernel *k) {
    if (!k) return -POSIX_EINVAL;
    if (k->fds[0].ofd || k->fds[1].ofd || k->fds[2].ofd) return -POSIX_EBUSY;
    posix_ofd *tty = ofd_alloc(POSIX_OFD_TERMINAL);
    if (!tty) return -POSIX_ENOMEM;
    tty->terminal.input = malloc(POSIX_TERMINAL_INPUT_CAPACITY);
    if (!tty->terminal.input) { ofd_release(tty); return -POSIX_ENOMEM; }
    tty->terminal.input_length = 0;
    tty->terminal.input_capacity = POSIX_TERMINAL_INPUT_CAPACITY;
    tty->terminal.eof = 0;
    /* Preserve the byte-queue contract used by existing native probes.
     * Interactive libc will select canonical/echo mode through
     * tcsetattr; keeping creation raw makes the kernel useful before a
     * process has installed its terminal policy. */
    tty->terminal.termios.iflag = 0;
    tty->terminal.termios.lflag = 0;
    tty->terminal.termios.cc[POSIX_TERMIOS_VINTR] = 3;
    tty->terminal.termios.cc[POSIX_TERMIOS_VEOF] = 4;
    tty->terminal.termios.cc[POSIX_TERMIOS_VERASE] = 127;
    tty->terminal.termios.cc[POSIX_TERMIOS_VKILL] = 21;
    tty->terminal.termios.cc[POSIX_TERMIOS_VMIN] = 1;
    tty->terminal.termios.cc[POSIX_TERMIOS_VTIME] = 0;
    tty->terminal.winsize.rows = 24;
    tty->terminal.winsize.columns = 80;
    tty->terminal.foreground_pgid = k->process_group_id;
    tty->status->flags = POSIX_O_RDWR;
    tty->terminal.controlling_session_id = k->session_id;
    k->has_controlling_terminal = 1;
    /* fds 0, 1, 2 share the same terminal OFD */
    tty->ref_count = 3;
    k->fds[0].ofd = tty;
    k->fds[1].ofd = tty;
    k->fds[2].ofd = tty;
    return 0;
}

int posix_kernel_attach_stream(posix_kernel *k, int fd, int terminal,
                                int input_handle, int output_handle,
                                uint32_t mode) {
    if (!k || !fd_valid(fd) || (input_handle < 0 && output_handle < 0))
        return -POSIX_EINVAL;
    if (k->fds[fd].ofd) return -POSIX_EBUSY;
    posix_ofd *ofd = ofd_alloc(terminal ? POSIX_OFD_TERMINAL : POSIX_OFD_STREAM);
    if (!ofd) return -POSIX_ENOMEM;
    ofd->input_handle = input_handle;
    ofd->output_handle = output_handle;
    ofd->stream_mode = mode;
    ofd->status->flags = input_handle < 0 ? POSIX_O_WRONLY :
        output_handle < 0 ? 0 : POSIX_O_RDWR;
    if (input_handle >= 0) {
        ofd->terminal.input = malloc(POSIX_TERMINAL_INPUT_CAPACITY);
        if (!ofd->terminal.input) { ofd_release(ofd); return -POSIX_ENOMEM; }
        ofd->terminal.input_capacity = POSIX_TERMINAL_INPUT_CAPACITY;
    }
    ofd->terminal.termios.cc[POSIX_TERMIOS_VINTR] = 3;
    ofd->terminal.termios.cc[POSIX_TERMIOS_VEOF] = 4;
    ofd->terminal.termios.cc[POSIX_TERMIOS_VERASE] = 127;
    ofd->terminal.termios.cc[POSIX_TERMIOS_VKILL] = 21;
    ofd->terminal.termios.cc[POSIX_TERMIOS_VMIN] = 1;
    ofd->terminal.winsize.rows = 24;
    ofd->terminal.winsize.columns = 80;
    ofd->terminal.foreground_pgid = k->process_group_id;
    if (terminal) {
        ofd->terminal.controlling_session_id = k->session_id;
        k->has_controlling_terminal = 1;
    }
    k->fds[fd].ofd = ofd;
    return 0;
}

/* Process-associated advisory locks live on retained inodes. Owner references
 * belong to kernels, not records: records retain the inode and are removed
 * when the last transactional kernel view of their owner is destroyed. */
struct posix_record_lock {
    posix_file_object *file;
    posix_lock_owner *owner;
    uint64_t start, end; /* inclusive; UINT64_MAX means all future bytes */
    int type;
    posix_record_lock *file_next, *owner_next;
};

struct posix_lock_owner {
    uint32_t refs;
    int pid;
    posix_record_lock *records;
    posix_kernel *waiting_kernel; /* borrowed while that kernel retains owner */
};

static posix_lock_owner *lock_owner_create(int pid) {
    posix_lock_owner *owner = calloc(1, sizeof(*owner));
    if (owner) { owner->refs = 1; owner->pid = pid; }
    return owner;
}

static void record_remove(posix_record_lock *record) {
    posix_file_object *file = record->file;
    posix_record_lock **at = &file->locks;
    while (*at != record) at = &(*at)->file_next;
    *at = record->file_next;
    at = &record->owner->records;
    while (*at != record) at = &(*at)->owner_next;
    *at = record->owner_next;
    file->lock_count--;
    free(record);
    posix_kernel_file_release(file);
}

static void lock_owner_release(posix_lock_owner *owner) {
    if (!owner || --owner->refs) return;
    while (owner->records) record_remove(owner->records);
    free(owner);
}

static void record_release_file(posix_lock_owner *owner, posix_file_object *file) {
    posix_record_lock *record = file->locks;
    while (record) {
        posix_record_lock *next = record->file_next;
        if (record->owner == owner) record_remove(record);
        record = next;
    }
}

int posix_kernel_set_lock_pid(posix_kernel *kernel, int pid) {
    if (!kernel || pid <= 0) return -POSIX_EINVAL;
    if (kernel->lock_owner && kernel->lock_owner->pid == pid) return 0;
    posix_lock_owner *owner = lock_owner_create(pid);
    if (!owner) return -POSIX_ENOMEM;
    posix_kernel_cancel_wait(kernel);
    lock_owner_release(kernel->lock_owner);
    kernel->lock_owner = owner;
    return 0;
}

static int record_overlap(uint64_t start, uint64_t end,
                           const posix_record_lock *record) {
    return start <= record->end && record->start <= end;
}

static posix_record_lock *record_conflict(posix_file_object *file,
        posix_lock_owner *owner, int type, uint64_t start, uint64_t end) {
    for (posix_record_lock *record = file->locks; record; record = record->file_next)
        if (record->owner != owner && record_overlap(start, end, record) &&
            (type == POSIX_F_WRLCK || record->type == POSIX_F_WRLCK)) return record;
    return NULL;
}

static void record_pending_free(posix_record_lock *pending) {
    while (pending) {
        posix_record_lock *next = pending->file_next;
        free(pending);
        pending = next;
    }
}

static int record_pending_add(posix_record_lock **pending, int type,
                               uint64_t start, uint64_t end) {
    posix_record_lock *record = calloc(1, sizeof(*record));
    if (!record) return -POSIX_ENOLCK;
    record->type = type;
    record->start = start;
    record->end = end;
    record->file_next = *pending;
    *pending = record;
    return 0;
}

static int record_replace(posix_file_object *file, posix_lock_owner *owner,
                            int type, uint64_t start, uint64_t end) {
    posix_record_lock *pending = NULL;
    uint32_t others = 0;
    for (posix_record_lock *old = file->locks; old; old = old->file_next) {
        if (old->owner != owner) { others++; continue; }
        if (!record_overlap(start, end, old)) {
            if (record_pending_add(&pending, old->type, old->start, old->end) < 0)
                goto no_resources;
        } else {
            if (old->start < start &&
                record_pending_add(&pending, old->type, old->start, start - 1) < 0)
                goto no_resources;
            if (old->end > end &&
                record_pending_add(&pending, old->type, end + 1, old->end) < 0)
                goto no_resources;
        }
    }
    if (type != POSIX_F_UNLCK && record_pending_add(&pending, type, start, end) < 0)
        goto no_resources;
    /* Coalesce adjacent or overlapping records of the same owner/type before
     * admission. Preparation is private until all allocations/limits pass. */
    for (posix_record_lock *one = pending; one; one = one->file_next) {
        posix_record_lock **at = &one->file_next;
        while (*at) {
            posix_record_lock *two = *at;
            if (one->type == two->type &&
                (one->end == UINT64_MAX || two->start <= one->end + 1) &&
                (two->end == UINT64_MAX || one->start <= two->end + 1)) {
                if (two->start < one->start) one->start = two->start;
                if (two->end > one->end) one->end = two->end;
                *at = two->file_next;
                free(two);
                at = &one->file_next;
            } else at = &two->file_next;
        }
    }
    uint32_t count = 0;
    for (posix_record_lock *record = pending; record; record = record->file_next) count++;
    if (count > POSIX_RECORD_LOCK_MAX || others > POSIX_RECORD_LOCK_MAX - count ||
        file->refs > UINT32_MAX - count) goto no_resources;
    record_release_file(owner, file);
    while (pending) {
        posix_record_lock *record = pending;
        pending = record->file_next;
        record->owner = owner;
        record->file = file;
        posix_file_object_retain(file);
        record->file_next = file->locks;
        file->locks = record;
        record->owner_next = owner->records;
        owner->records = record;
        file->lock_count++;
    }
    return 0;
no_resources:
    record_pending_free(pending);
    return -POSIX_ENOLCK;
}

static void cancel_thread_wait(posix_kernel *kernel, posix_thread_context *thread);
static void route_terminal_signals(posix_kernel *kernel);

static int record_wait_cycle(posix_lock_owner *owner, posix_lock_owner *target,
                              posix_lock_owner **visited, unsigned *count) {
    if (owner == target) return 1;
    for (unsigned i = 0; i < *count; i++) if (visited[i] == owner) return 0;
    if (*count == POSIX_RECORD_LOCK_MAX) return -POSIX_ENOLCK;
    visited[(*count)++] = owner;
    posix_kernel *kernel = owner->waiting_kernel;
    if (!kernel) return 0;
    for (posix_thread_context *thread = &kernel->initial_thread;
         thread; thread = thread->next) {
        posix_wait_record *wait = &thread->wait;
        if (!wait->active || !wait->lock_file) continue;
        for (posix_record_lock *record = wait->lock_file->locks; record;
             record = record->file_next) {
            if (record->owner == owner ||
                !record_overlap(wait->lock_start, wait->lock_end, record) ||
                (wait->lock_type != POSIX_F_WRLCK && record->type != POSIX_F_WRLCK))
                continue;
            int result = record_wait_cycle(record->owner, target, visited, count);
            if (result) return result;
        }
    }
    return 0;
}

posix_kernel *posix_kernel_create(int interactive) {
    posix_kernel *k = calloc(1, sizeof(posix_kernel));
    if (!k) return NULL;
    k->initial_thread.tid = 1;
    k->current_thread = &k->initial_thread;
    k->next_tid = 2;
    k->thread_count = 1;
    k->nofile_cur = k->nofile_max = POSIX_KERNEL_FD_MAX;
    k->nproc_cur = k->nproc_max = UINT64_MAX;
    k->stack_cur = k->stack_max = UINT64_MAX;
    k->fsize_cur = k->fsize_max = UINT64_MAX;
    k->data_cur = k->data_max = UINT64_MAX;
    k->as_cur = k->as_max = UINT64_MAX;
    k->rss_cur = k->rss_max = UINT64_MAX;
    k->core_cur = k->core_max = 0;
    k->lock_owner = lock_owner_create(1);
    if (!k->lock_owner) { free(k); return NULL; }
    k->shm_namespace = posix_shm_namespace_create();
    if (!k->shm_namespace) { lock_owner_release(k->lock_owner); free(k); return NULL; }
    k->inode_sequence = calloc(1, sizeof(*k->inode_sequence));
    if (!k->inode_sequence) {
        posix_shm_namespace_release(k->shm_namespace);
        lock_owner_release(k->lock_owner);
        free(k);
        return NULL;
    }
    k->inode_sequence->refs = 1;
    k->messages = message_namespace_create();
    if (!k->messages) { posix_kernel_destroy(k); return NULL; }
    /* Transport catalogues number their bounded entries from one. Keep
     * synthesized devices and later guest-created inodes outside that range. */
    k->inode_sequence->next = (uint64_t)VFS_MAX_ENTRIES + 1;

    memcpy(k->cwd, "/", 2);
    k->process_group_id = 1;
    k->session_id = 1;
    k->creation_mask = 0022;
    const posix_path_metadata root = {
        POSIX_NODE_DIRECTORY, 0755, 0, 0, 0, 1, 0, 0
    };
    const posix_path_metadata directory = {
        POSIX_NODE_DIRECTORY, 0755, 0, 0, 0, 2, 0, 0
    };
    const posix_path_metadata devices = {
        POSIX_NODE_DIRECTORY, 0755, 0, 0, 0, posix_kernel_allocate_inode(k), 0, 0
    };
    const posix_path_metadata null_device = {
        POSIX_NODE_NULL, 0666, 0, 0, 0, posix_kernel_allocate_inode(k), 0, 0
    };
    if (posix_kernel_path_add(k, "/", &root) < 0 ||
        posix_kernel_path_add(k, "/bin", &directory) < 0 ||
        posix_kernel_path_add(k, "/usr", &directory) < 0 ||
        posix_kernel_path_add(k, "/usr/bin", &directory) < 0 ||
        posix_kernel_path_add(k, "/tmp", &directory) < 0 ||
        posix_kernel_path_add(k, "/dev", &devices) < 0 ||
        posix_kernel_path_add(k, "/dev/null", &null_device) < 0) {
        posix_kernel_destroy(k);
        return NULL;
    }

    if (interactive && posix_kernel_attach_terminal(k)) {
        posix_kernel_destroy(k);
        return NULL;
    }
    return k;
}

int posix_kernel_thread_create(posix_kernel *kernel, uint64_t *tid_out) {
    if (!kernel || !kernel->current_thread || !tid_out) return -POSIX_EINVAL;
    if (!kernel->next_tid || kernel->thread_count >= POSIX_KERNEL_THREAD_MAX)
        return -POSIX_EAGAIN;
    posix_thread_context *thread = calloc(1, sizeof(*thread));
    if (!thread) return -POSIX_ENOMEM;
    thread->tid = kernel->next_tid;
    thread->signal_mask = kernel->current_thread->signal_mask;
    thread->next = kernel->initial_thread.next;
    kernel->initial_thread.next = thread;
    kernel->next_tid++;
    kernel->thread_count++;
    *tid_out = thread->tid;
    return 0;
}

int posix_kernel_thread_select(posix_kernel *kernel, uint64_t tid) {
    if (!kernel || !tid) return -POSIX_EINVAL;
    for (posix_thread_context *thread = &kernel->initial_thread;
         thread; thread = thread->next) {
        if (thread->tid != tid) continue;
        kernel->current_thread = thread;
        return 0;
    }
    return -POSIX_ESRCH;
}

int posix_kernel_thread_remove(posix_kernel *kernel, uint64_t tid) {
    if (!kernel || !tid) return -POSIX_EINVAL;
    if (kernel->initial_thread.tid == tid ||
        (kernel->current_thread && kernel->current_thread->tid == tid))
        return -POSIX_EBUSY;
    posix_thread_context **at = &kernel->initial_thread.next;
    while (*at) {
        posix_thread_context *thread = *at;
        if (thread->tid != tid) { at = &thread->next; continue; }
        cancel_thread_wait(kernel, thread);
        *at = thread->next;
        free(thread);
        kernel->thread_count--;
        return 0;
    }
    return -POSIX_ESRCH;
}

posix_kernel *posix_kernel_clone(const posix_kernel *source) {
    if (!source || !source->lock_owner || source->lock_owner->refs == UINT32_MAX ||
        !source->messages || source->messages->refs == UINT32_MAX)
        return NULL;
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++)
        if (source->mqueue_descriptors[i] && source->mqueue_descriptors[i]->refs == UINT32_MAX)
            return NULL;
    posix_kernel *clone = calloc(1, sizeof(*clone));
    if (!clone) return NULL;
    memcpy(clone, source, sizeof(*clone));
    /* POSIX asynchronous requests do not survive fork. The copied address
     * space may contain control blocks, but none becomes a child request. */
    memset(clone->aio_requests, 0, sizeof(clone->aio_requests));
    clone->aio_sequence = 0;
    /* Fork/exec preflight retains only the calling thread. Never leave the
     * cloned selection or list linked into the source kernel. */
    clone->initial_thread = *posix_kernel_thread(source);
    clone->initial_thread.next = NULL;
    clone->current_thread = &clone->initial_thread;
    clone->thread_count = 1;
    uint64_t wait_generation = clone->initial_thread.wait.generation;
    memset(&clone->initial_thread.wait, 0, sizeof(clone->initial_thread.wait));
    clone->initial_thread.wait.generation = wait_generation;
    clone->lock_owner->refs++;
    posix_shm_namespace_retain(clone->shm_namespace);
    /* Fork shares the IPC namespace; its caller's blocked operation does not
     * survive as a second wait/payload reference in the child. */
    clone->messages->refs++;
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++)
        if (clone->mqueue_descriptors[i]) clone->mqueue_descriptors[i]->refs++;
    clone->inode_sequence->refs++;
    for (int i = 0; i < clone->path_node_count; i++)
        posix_file_object_retain(clone->path_nodes[i].file);
    memset(clone->fds, 0, sizeof(clone->fds));
    /* Dispositions and masks are inherited; neither pending queue is. */
    memset(&clone->pending_signals, 0, sizeof(clone->pending_signals));
    memset(&clone->initial_thread.pending_signals, 0,
           sizeof(clone->initial_thread.pending_signals));
    memset(clone->pending_signal_info, 0, sizeof(clone->pending_signal_info));
    memset(clone->initial_thread.pending_signal_info, 0,
           sizeof(clone->initial_thread.pending_signal_info));
    posix_kernel_thread(clone)->delivered_signal = 0;
    const posix_ofd *regular_sources[POSIX_KERNEL_FD_MAX] = {0};
    posix_ofd *regular_clones[POSIX_KERNEL_FD_MAX] = {0};
    int regular_count = 0;
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
        const posix_ofd *source_ofd = source->fds[fd].ofd;
        if (!source_ofd) continue;
        clone->fds[fd].cloexec = source->fds[fd].cloexec;
        posix_ofd *shared = (posix_ofd *)source_ofd;
        if (shared->kind == POSIX_OFD_REGULAR || shared->kind == POSIX_OFD_DIRECTORY) {
            posix_kernel_path_node *entry = shared->kind == POSIX_OFD_REGULAR ?
                shared->regular.node : shared->directory.node;
            ptrdiff_t index = entry ?
                entry - source->path_nodes : -1;
            if (entry &&
                (index < 0 || index >= source->path_node_count)) {
                posix_kernel_destroy(clone);
                return NULL;
            }
            /* Descriptor aliases within the clone share one description.
             * Rebase pathname pointers into its namespace and retain the inode.
             * Sharing fork offsets across these descriptions remains separate. */
            posix_ofd *copy = NULL;
            for (int i = 0; i < regular_count; i++)
                if (regular_sources[i] == source_ofd) copy = regular_clones[i];
            if (!copy) {
                if (regular_count >= POSIX_KERNEL_FD_MAX ||
                    shared->status->refs == UINT32_MAX) {
                    posix_kernel_destroy(clone); return NULL;
                }
                copy = malloc(sizeof(*copy));
                if (!copy) { posix_kernel_destroy(clone); return NULL; }
                *copy = *shared;
                copy->ref_count = 1;
                copy->status->refs++;
                if (shared->kind == POSIX_OFD_REGULAR) {
                    copy->regular.node = index >= 0 ? &clone->path_nodes[index] : NULL;
                    posix_file_object_retain(copy->regular.file);
                } else {
                    copy->directory.node = index >= 0 ? &clone->path_nodes[index] : NULL;
                }
                regular_sources[regular_count] = source_ofd;
                regular_clones[regular_count++] = copy;
            } else {
                copy->ref_count++;
            }
            clone->fds[fd].ofd = copy;
        } else {
            clone->fds[fd].ofd = shared;
            shared->ref_count++;
            if (shared->kind == POSIX_OFD_PIPE_READ) shared->pipe->readers++;
            if (shared->kind == POSIX_OFD_PIPE_WRITE) shared->pipe->writers++;
        }
    }
    return clone;
}

int posix_kernel_merge_paths(posix_kernel *target,
                             const posix_kernel *source) {
    if (!target || !source) return -POSIX_EINVAL;
    for (int i = 0; i < source->path_node_count; i++) {
        const posix_kernel_path_node *from = &source->path_nodes[i];
        posix_kernel_path_node *to = path_find(target, from->path);
        if (!to) {
            if (target->path_node_count >= POSIX_PATH_NODE_MAX)
                return -POSIX_ENOMEM;
            to = &target->path_nodes[target->path_node_count++];
            memset(to, 0, sizeof(*to));
            memcpy(to->path, from->path, sizeof(to->path));
            to->file = from->file;
            posix_file_object_retain(to->file);
        } else if (to->file != from->file) {
            posix_kernel_file_release(to->file);
            to->file = from->file;
            posix_file_object_retain(to->file);
        }
        to->metadata = from->metadata;
        if (target->inode_sequence && from->metadata.inode >= target->inode_sequence->next)
            target->inode_sequence->next = from->metadata.inode == UINT64_MAX ?
                UINT64_MAX : from->metadata.inode + 1;
    }
    return 0;
}

/* Close all file descriptors without destroying the kernel.  Called when a
 * process exits to release pipe endpoints so that readers see EOF.  The
 * kernel remains alive for path-node merging at waitpid time. */
void posix_kernel_close_all_fds(posix_kernel *kernel) {
    if (!kernel) return;
    posix_kernel_cancel_all_waits(kernel);
    posix_kernel_aio_clear(kernel);
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) (void)posix_kernel_mq_close(kernel, (int)i);
    for (int i = 0; i < POSIX_KERNEL_FD_MAX; i++) {
        if (kernel->fds[i].ofd) (void)posix_kernel_close(kernel, i);
    }
}

void posix_kernel_destroy(posix_kernel *kernel) {
    if (!kernel) return;
    posix_kernel_cancel_all_waits(kernel);
    posix_kernel_aio_clear(kernel);
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) (void)posix_kernel_mq_close(kernel, (int)i);
    kernel->current_thread = &kernel->initial_thread;
    while (kernel->initial_thread.next) {
        posix_thread_context *thread = kernel->initial_thread.next;
        kernel->initial_thread.next = thread->next;
        free(thread);
    }
    for (int i = 0; i < POSIX_KERNEL_FD_MAX; i++) {
        posix_ofd *ofd = kernel->fds[i].ofd;
        if (ofd) {
            kernel->fds[i].ofd = NULL;
            pipe_count_dec(ofd);
            ofd_release(ofd);
        }
    }
    for (int i = 0; i < kernel->path_node_count; i++)
        posix_kernel_file_release(kernel->path_nodes[i].file);
    if (kernel->inode_sequence && --kernel->inode_sequence->refs == 0)
        free(kernel->inode_sequence);
    posix_shm_namespace_release(kernel->shm_namespace);
    message_namespace_release(kernel->messages);
    lock_owner_release(kernel->lock_owner);
    free(kernel);
}

int posix_kernel_set_shm_namespace(posix_kernel *kernel,
                                    posix_shm_namespace *namespace_) {
    if (!kernel || !namespace_) return -POSIX_EINVAL;
    posix_shm_namespace_retain(namespace_);
    posix_shm_namespace_release(kernel->shm_namespace);
    kernel->shm_namespace = namespace_;
    return 0;
}

static int kernel_rlimit_selector(int resource) {
    switch (resource) {
    case WASTE_RLIMIT_FSIZE: case WASTE_RLIMIT_DATA:
    case WASTE_RLIMIT_STACK: case WASTE_RLIMIT_CORE:
    case WASTE_RLIMIT_RSS: case WASTE_RLIMIT_NPROC:
    case WASTE_RLIMIT_NOFILE: case WASTE_RLIMIT_AS: return 0;
    case WASTE_RLIMIT_CPU: return -POSIX_ENOSYS;
    default: return -POSIX_EINVAL;
    }
}

static void kernel_rlimit_slots(posix_kernel *kernel, int resource,
                                uint64_t **soft, uint64_t **hard,
                                uint64_t *ceiling) {
    *ceiling = UINT64_MAX;
    switch (resource) {
    case WASTE_RLIMIT_NOFILE:
        *soft = &kernel->nofile_cur; *hard = &kernel->nofile_max;
        *ceiling = POSIX_KERNEL_FD_MAX; break;
    case WASTE_RLIMIT_NPROC:
        *soft = &kernel->nproc_cur; *hard = &kernel->nproc_max; break;
    case WASTE_RLIMIT_STACK:
        *soft = &kernel->stack_cur; *hard = &kernel->stack_max; break;
    case WASTE_RLIMIT_FSIZE:
        *soft = &kernel->fsize_cur; *hard = &kernel->fsize_max; break;
    case WASTE_RLIMIT_DATA:
        *soft = &kernel->data_cur; *hard = &kernel->data_max; break;
    case WASTE_RLIMIT_AS:
        *soft = &kernel->as_cur; *hard = &kernel->as_max; break;
    case WASTE_RLIMIT_RSS:
        *soft = &kernel->rss_cur; *hard = &kernel->rss_max; break;
    case WASTE_RLIMIT_CORE:
    default:
        *soft = &kernel->core_cur; *hard = &kernel->core_max;
        *ceiling = 0; break;
    }
}

int posix_kernel_getrlimit(const posix_kernel *kernel, int resource,
                            uint64_t *current, uint64_t *maximum) {
    if (!kernel) return -POSIX_EINVAL;
    int status = kernel_rlimit_selector(resource);
    if (status) return status;
    if (!current || !maximum) return -POSIX_EFAULT;
    uint64_t *soft, *hard, ceiling;
    kernel_rlimit_slots((posix_kernel *)kernel, resource, &soft, &hard, &ceiling);
    (void)ceiling;
    *current = *soft;
    *maximum = *hard;
    return 0;
}

int posix_kernel_setrlimit(posix_kernel *kernel, int resource,
                            uint64_t current, uint64_t maximum) {
    if (!kernel) return -POSIX_EINVAL;
    int status = kernel_rlimit_selector(resource);
    if (status) return status;
    if (current > maximum) return -POSIX_EINVAL;
    uint64_t *soft, *hard, ceiling;
    kernel_rlimit_slots(kernel, resource, &soft, &hard, &ceiling);
    uint64_t old_maximum = *hard;
    /* Root may raise a hard limit up to the runtime capability ceiling.
     * Descriptor/core limits cannot exceed physical/supported caps. */
    if (maximum > ceiling || (kernel->uid && maximum > old_maximum))
        return -POSIX_EPERM;
    *soft = current;
    *hard = maximum;
    return 0;
}

int posix_kernel_set_credentials(posix_kernel *kernel, uint32_t uid,
                                 uint32_t gid) {
    if (!kernel) return -POSIX_EINVAL;
    kernel->uid = uid;
    kernel->gid = gid;
    kernel->real_uid = kernel->saved_uid = uid;
    kernel->real_gid = kernel->saved_gid = gid;
    return 0;
}

int64_t posix_kernel_credentials(posix_kernel *kernel, uint32_t operation,
                                  uint32_t value) {
    if (!kernel) return -POSIX_EINVAL;
    switch (operation) {
    case WASTE_CREDENTIAL_REAL_UID: return kernel->real_uid;
    case WASTE_CREDENTIAL_EFFECTIVE_UID: return kernel->uid;
    case WASTE_CREDENTIAL_REAL_GID: return kernel->real_gid;
    case WASTE_CREDENTIAL_EFFECTIVE_GID: return kernel->gid;
    case WASTE_CREDENTIAL_SET_UID:
        if (value == UINT32_MAX) return -POSIX_EINVAL;
        if (kernel->uid == 0) kernel->real_uid = kernel->saved_uid = value;
        else if (value != kernel->real_uid && value != kernel->saved_uid) return -POSIX_EPERM;
        kernel->uid = value;
        return 0;
    case WASTE_CREDENTIAL_SET_GID:
        if (value == UINT32_MAX) return -POSIX_EINVAL;
        if (kernel->uid == 0) kernel->real_gid = kernel->saved_gid = value;
        else if (value != kernel->real_gid && value != kernel->saved_gid) return -POSIX_EPERM;
        kernel->gid = value;
        return 0;
    default: return -POSIX_EINVAL;
    }
}

void posix_kernel_exec_credentials(posix_kernel *kernel) {
    if (!kernel) return;
    kernel->saved_uid = kernel->uid;
    kernel->saved_gid = kernel->gid;
}

int posix_kernel_set_groups(posix_kernel *kernel, uint32_t count,
                             const uint32_t *groups) {
    if (!kernel) return -POSIX_EINVAL;
    if (kernel->uid != 0) return -POSIX_EPERM;
    if (count > WASTE_SUPPLEMENTARY_GROUP_MAX) return -POSIX_EINVAL;
    if (count && !groups) return -POSIX_EFAULT;
    for (uint32_t i = 0; i < count; i++) if (groups[i] == UINT32_MAX) return -POSIX_EINVAL;
    if (count) memcpy(kernel->supplementary_groups, groups, count * sizeof(*groups));
    kernel->supplementary_count = count;
    return 0;
}

int posix_kernel_umask(posix_kernel *kernel, int mask) {
    if (!kernel) return -POSIX_EINVAL;
    int previous = (int)kernel->creation_mask;
    kernel->creation_mask = (uint32_t)mask & 0777u;
    return previous;
}

void posix_kernel_set_clock(posix_kernel *kernel, posix_clock_now_fn clock_now,
                            void *clock_data) {
    if (!kernel) return;
    kernel->clock_now = clock_now;
    kernel->clock_data = clock_data;
}

void posix_kernel_set_realtime_clock(posix_kernel *kernel,
                                     posix_clock_now_fn realtime_now,
                                     void *realtime_data) {
    if (!kernel) return;
    kernel->realtime_now = realtime_now;
    kernel->realtime_data = realtime_data;
}

uint64_t posix_kernel_realtime_now(const posix_kernel *kernel) {
    return kernel && kernel->realtime_now ?
        kernel->realtime_now(kernel->realtime_data) : 0;
}

int posix_kernel_clock_now(const posix_kernel *kernel, int clock_id,
                           uint64_t *nanoseconds) {
    posix_clock_now_fn read_clock;
    void *clock_data;
    if (clock_id != POSIX_CLOCK_REALTIME && clock_id != POSIX_CLOCK_MONOTONIC)
        return -POSIX_EINVAL;
    if (!nanoseconds) return -POSIX_EFAULT;
    if (!kernel) return -POSIX_ENOSYS;
    read_clock = clock_id == POSIX_CLOCK_REALTIME ?
        kernel->realtime_now : kernel->clock_now;
    clock_data = clock_id == POSIX_CLOCK_REALTIME ?
        kernel->realtime_data : kernel->clock_data;
    if (!read_clock) return -POSIX_ENOSYS;
    *nanoseconds = read_clock(clock_data);
    return 0;
}

static int signal_valid(int signal) {
    return signal >= 1 && signal <= POSIX_SIGNAL_MAX;
}

void posix_kernel_alarm_poll(posix_kernel *kernel) {
    if (!kernel || !kernel->alarm_active || !kernel->clock_now) return;
    if (kernel->clock_now(kernel->clock_data) < kernel->alarm_deadline_ns) return;
    kernel->alarm_active = 0;
    (void)posix_kernel_signal_raise(kernel, POSIX_SIGALRM);
}

int64_t posix_kernel_alarm(posix_kernel *kernel, uint32_t seconds) {
    if (!kernel || !kernel->clock_now) return -POSIX_ENOSYS;
    uint64_t now = kernel->clock_now(kernel->clock_data);
    uint64_t remaining = 0;
    if (kernel->alarm_active) {
        if (now >= kernel->alarm_deadline_ns) {
            kernel->alarm_active = 0;
            (void)posix_kernel_signal_raise(kernel, POSIX_SIGALRM);
        } else {
            uint64_t ns = kernel->alarm_deadline_ns - now;
            remaining = ns / UINT64_C(1000000000) +
                        (ns % UINT64_C(1000000000) != 0);
        }
    }
    uint64_t duration = (uint64_t)seconds * UINT64_C(1000000000);
    kernel->alarm_active = seconds != 0;
    kernel->alarm_deadline_ns = now > UINT64_MAX - duration ?
        UINT64_MAX : now + duration;
    return (int64_t)remaining;
}

static void signal_bit_set(posix_sigset *set, int signal) {
    uint32_t bit = (uint32_t)(signal - 1);
    set->words[bit / 32] |= UINT32_C(1) << (bit % 32);
}

static void signal_bit_clear(posix_sigset *set, int signal) {
    uint32_t bit = (uint32_t)(signal - 1);
    set->words[bit / 32] &= ~(UINT32_C(1) << (bit % 32));
}

static int signal_bit_test(const posix_sigset *set, int signal) {
    uint32_t bit = (uint32_t)(signal - 1);
    return (set->words[bit / 32] >> (bit % 32)) & 1;
}

static inline int signal_set_empty(const posix_sigset *set) {
    return !(set->words[0] | set->words[1] | set->words[2] | set->words[3]);
}

static int first_unmasked_pending(const posix_kernel *kernel) {
    for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++)
        if (posix_kernel_signal_pending(kernel, signal) &&
            (signal == POSIX_SIGKILL || signal == POSIX_SIGSTOP ||
             !signal_bit_test(&posix_kernel_thread(kernel)->signal_mask, signal)))
            return signal;
    return 0;
}

int posix_kernel_signal_unmasked_pending(const posix_kernel *kernel) {
    return kernel && posix_kernel_thread(kernel) ? first_unmasked_pending(kernel) : 0;
}

/* Two occurrences of one standard signal can exist, one for this thread and
 * one for the process. Consume only one; never steal a peer's notification. */
static void clear_pending_signal(posix_sigset *pending, posix_signal_info *info, int signal) {
    signal_bit_clear(pending, signal);
    info[signal] = (posix_signal_info){0};
}

static void consume_selected_signal(posix_kernel *kernel, int signal, posix_signal_info *info) {
    posix_thread_context *thread = posix_kernel_thread(kernel);
    int directed = signal_bit_test(&thread->pending_signals, signal);
    posix_signal_info *source = directed ? thread->pending_signal_info : kernel->pending_signal_info;
    if (info) *info = source[signal];
    clear_pending_signal(directed ? &thread->pending_signals : &kernel->pending_signals, source, signal);
}

static void discard_ready_default_notifications(posix_kernel *kernel) {
    static const int notifications[] = {17, 18, 23, POSIX_SIGWINCH};
    posix_thread_context *thread = posix_kernel_thread(kernel);
    for (size_t i = 0; i < sizeof(notifications) / sizeof(notifications[0]); i++) {
        int signal = notifications[i];
        if (kernel->signal_disposition[signal] != POSIX_SIGNAL_DEFAULT ||
            signal_bit_test(&thread->signal_mask, signal)) continue;
        clear_pending_signal(&thread->pending_signals, thread->pending_signal_info, signal);
        clear_pending_signal(&kernel->pending_signals, kernel->pending_signal_info, signal);
    }
}

static void normalize_signal_mask(posix_sigset *mask) {
    signal_bit_clear(mask, POSIX_SIGKILL);
    signal_bit_clear(mask, POSIX_SIGSTOP);
}

static int first_waited_signal(const posix_kernel *kernel, const posix_sigset *set) {
    for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++)
        if (signal != POSIX_SIGKILL && signal != POSIX_SIGSTOP &&
            signal_bit_test(set, signal) && posix_kernel_signal_pending(kernel, signal)) return signal;
    return 0;
}

static int signal_wait(posix_kernel *kernel, const posix_sigset *set,
                       int has_deadline, uint64_t deadline_ns, posix_signal_info *info) {
    if (!kernel || !set) return -POSIX_EINVAL;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_sigset copied = wait->active && wait->signal_wait ? wait->signal_wait_set : *set;
    if (wait->active && wait->signal_wait) {
        has_deadline = wait->has_deadline;
        deadline_ns = wait->deadline_ns;
    }
    posix_kernel_alarm_poll(kernel);
    route_terminal_signals(kernel);
    int signal = first_waited_signal(kernel, &copied);
    if (signal) {
        consume_selected_signal(kernel, signal, info);
        posix_kernel_cancel_wait(kernel);
        return signal;
    }
    if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
    if (has_deadline && (!kernel->clock_now ||
            kernel->clock_now(kernel->clock_data) >= deadline_ns)) {
        posix_kernel_cancel_wait(kernel);
        return -POSIX_EAGAIN;
    }
    if (wait->active && wait->signal_wait) return -POSIX_EAGAIN;
    posix_kernel_cancel_wait(kernel);
    posix_fd_zero(&wait->readfds);
    posix_fd_zero(&wait->writefds);
    posix_fd_zero(&wait->exceptfds);
    wait->nfds = 0;
    wait->has_deadline = has_deadline;
    wait->deadline_ns = deadline_ns;
    wait->signal_wait_set = copied;
    wait->signal_wait = 1;
    if (!++wait->generation) wait->generation = 1;
    wait->active = 1;
    return -POSIX_EAGAIN;
}

int posix_kernel_signal_wait(posix_kernel *kernel, const posix_sigset *set) {
    return signal_wait(kernel, set, 0, 0, NULL);
}

int posix_kernel_signal_timedwait(posix_kernel *kernel, const posix_sigset *set,
                                  uint64_t deadline_ns) {
    if (!kernel || !kernel->clock_now) return -POSIX_ENOSYS;
    return signal_wait(kernel, set, 1, deadline_ns, NULL);
}

int posix_kernel_signal_wait_info(posix_kernel *kernel, const posix_sigset *set,
                                   const uint64_t *deadline_ns, posix_signal_info *info) {
    if (deadline_ns && (!kernel || !kernel->clock_now)) return -POSIX_ENOSYS;
    return signal_wait(kernel, set, deadline_ns != NULL, deadline_ns ? *deadline_ns : 0, info);
}

void posix_kernel_set_signal_mask(posix_kernel *kernel,
                                  const posix_sigset *mask) {
    if (!kernel || !mask) return;
    if (!posix_kernel_thread(kernel)->wait.has_signal_mask) {
        posix_kernel_thread(kernel)->signal_mask = *mask;
        normalize_signal_mask(&posix_kernel_thread(kernel)->signal_mask);
        discard_ready_default_notifications(kernel);
    }
}

void posix_kernel_get_signal_mask(const posix_kernel *kernel,
                                  posix_sigset *mask) {
    if (!kernel || !mask) return;
    *mask = posix_kernel_thread(kernel)->signal_mask;
}

int posix_kernel_signal_raise_info(posix_kernel *kernel, int signal, const posix_signal_info *info) {
    if (!kernel || !signal_valid(signal)) return -POSIX_EINVAL;
    if (kernel->signal_disposition[signal] == POSIX_SIGNAL_IGNORE)
        return 0;
    /* Default notifications do not interrupt a syscall or terminate a process.
     * Stop/continue scheduling is not implemented. */
    if (kernel->signal_disposition[signal] == POSIX_SIGNAL_DEFAULT) {
        if (signal >= 19 && signal <= 22) return -POSIX_ENOSYS;
    }
    if (!signal_bit_test(&kernel->pending_signals, signal)) {
        kernel->pending_signal_info[signal] = info ? *info : (posix_signal_info){.code = POSIX_SI_KERNEL};
        signal_bit_set(&kernel->pending_signals, signal);
    }
    return 0;
}

int posix_kernel_signal_raise(posix_kernel *kernel, int signal) {
    return posix_kernel_signal_raise_info(kernel, signal, NULL);
}

int posix_kernel_thread_signal_raise_info(posix_kernel *kernel, uint64_t tid,
                                          int signal, const posix_signal_info *info) {
    if (!kernel || signal < 0 || signal > POSIX_SIGNAL_MAX) return -POSIX_EINVAL;
    posix_thread_context *thread = &kernel->initial_thread;
    while (thread && thread->tid != tid) thread = thread->next;
    if (!thread) return -POSIX_ESRCH;
    if (signal == POSIX_SIGKILL) return posix_kernel_signal_raise_info(kernel, signal, info);
    if (!signal || kernel->signal_disposition[signal] == POSIX_SIGNAL_IGNORE) return 0;
    if (kernel->signal_disposition[signal] == POSIX_SIGNAL_DEFAULT) {
        if (signal >= 19 && signal <= 22) return -POSIX_ENOSYS;
    }
    if (!signal_bit_test(&thread->pending_signals, signal)) {
        thread->pending_signal_info[signal] = info ? *info : (posix_signal_info){.code = POSIX_SI_KERNEL};
        signal_bit_set(&thread->pending_signals, signal);
    }
    return 0;
}

int posix_kernel_thread_signal_raise(posix_kernel *kernel, uint64_t tid, int signal) {
    return posix_kernel_thread_signal_raise_info(kernel, tid, signal, NULL);
}

int posix_kernel_signal_clear(posix_kernel *kernel, int signal) {
    if (!kernel || !signal_valid(signal)) return -POSIX_EINVAL;
    clear_pending_signal(&kernel->pending_signals, kernel->pending_signal_info, signal);
    return 0;
}

int posix_kernel_signal_pending(const posix_kernel *kernel, int signal) {
    if (!kernel || !signal_valid(signal)) return 0;
    return signal_bit_test(&kernel->pending_signals, signal) ||
           signal_bit_test(&posix_kernel_thread(kernel)->pending_signals, signal);
}

int posix_kernel_signal_last_delivered(posix_kernel *kernel) {
    return posix_kernel_signal_take_delivery(kernel, NULL);
}

int posix_kernel_signal_take_delivery(posix_kernel *kernel, posix_sigset *mask) {
    int signal;
    if (!kernel) return -POSIX_EINVAL;
    signal = posix_kernel_thread(kernel)->delivered_signal;
    if (signal && mask) *mask = posix_kernel_thread(kernel)->delivered_mask;
    posix_kernel_thread(kernel)->delivered_signal = 0;
    return signal;
}

int posix_kernel_signal_set_disposition(posix_kernel *kernel, int signal,
                                        posix_signal_disposition disposition) {
    if (!kernel || !signal_valid(signal) ||
        disposition < POSIX_SIGNAL_DEFAULT ||
        disposition > POSIX_SIGNAL_HANDLER)
        return -POSIX_EINVAL;
    if ((signal == POSIX_SIGKILL || signal == POSIX_SIGSTOP) &&
        disposition != POSIX_SIGNAL_DEFAULT)
        return -POSIX_EINVAL;
    kernel->signal_disposition[signal] = (uint8_t)disposition;
    if (disposition == POSIX_SIGNAL_IGNORE) {
        clear_pending_signal(&kernel->pending_signals, kernel->pending_signal_info, signal);
        for (posix_thread_context *thread = &kernel->initial_thread; thread; thread = thread->next)
            clear_pending_signal(&thread->pending_signals, thread->pending_signal_info, signal);
    }
    return 0;
}

int posix_kernel_signal_get_disposition(const posix_kernel *kernel, int signal,
                                        posix_signal_disposition *disposition) {
    if (!kernel || !signal_valid(signal) || !disposition)
        return -POSIX_EINVAL;
    *disposition = (posix_signal_disposition)kernel->signal_disposition[signal];
    return 0;
}

int posix_kernel_signal_set_handler(posix_kernel *kernel, int signal,
                                    uint32_t handler) {
    if (!kernel || !signal_valid(signal)) return -POSIX_EINVAL;
    kernel->signal_handlers[signal] = handler;
    return 0;
}

int posix_kernel_signal_get_handler(const posix_kernel *kernel, int signal,
                                    uint32_t *handler) {
    if (!kernel || !signal_valid(signal) || !handler) return -POSIX_EINVAL;
    *handler = kernel->signal_handlers[signal];
    return 0;
}

int posix_kernel_signal_set_action_mask(posix_kernel *kernel, int signal,
                                        const posix_sigset *mask) {
    if (!kernel || !signal_valid(signal) || !mask) return -POSIX_EINVAL;
    kernel->signal_action_masks[signal] = *mask;
    return 0;
}

int posix_kernel_signal_get_action_mask(const posix_kernel *kernel, int signal,
                                        posix_sigset *mask) {
    if (!kernel || !signal_valid(signal) || !mask) return -POSIX_EINVAL;
    *mask = kernel->signal_action_masks[signal];
    return 0;
}

int posix_kernel_signal_enter_handler(posix_kernel *kernel, int signal,
                                      const posix_sigset *entry_mask,
                                      posix_sigset *saved_mask) {
    posix_sigset action_mask;
    if (!kernel || !signal_valid(signal) || !saved_mask) return -POSIX_EINVAL;
    *saved_mask = posix_kernel_thread(kernel)->signal_mask;
    if (posix_kernel_signal_get_action_mask(kernel, signal, &action_mask) < 0)
        return -POSIX_EINVAL;
    if (entry_mask) posix_kernel_thread(kernel)->signal_mask = *entry_mask;
    for (size_t i = 0; i < POSIX_SIGSET_BYTES / sizeof(uint32_t); i++)
        posix_kernel_thread(kernel)->signal_mask.words[i] |= action_mask.words[i];
    signal_bit_set(&posix_kernel_thread(kernel)->signal_mask, signal);
    normalize_signal_mask(&posix_kernel_thread(kernel)->signal_mask);
    return 0;
}

void posix_kernel_signal_leave_handler(posix_kernel *kernel,
                                       const posix_sigset *saved_mask) {
    if (kernel && saved_mask) posix_kernel_thread(kernel)->signal_mask = *saved_mask;
}

int posix_kernel_getpgid(const posix_kernel *kernel) {
    return kernel ? kernel->process_group_id : -POSIX_EINVAL;
}

int posix_kernel_setpgid(posix_kernel *kernel, int pgid) {
    if (!kernel || pgid <= 0) return -POSIX_EINVAL;
    kernel->process_group_id = pgid;
    return pgid;
}

int posix_kernel_create_session(posix_kernel *kernel, int pid) {
    if (!kernel || pid <= 0) return -POSIX_EINVAL;
    kernel->session_id = pid;
    kernel->process_group_id = pid;
    kernel->has_controlling_terminal = 0;
    /* Retain all descriptors and the old terminal's shared session/foreground
     * identity. Detachment changes process ownership, not the device. */
    return pid;
}

int posix_kernel_terminal_session(const posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    const posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind != POSIX_OFD_TERMINAL || !kernel->has_controlling_terminal ||
        ofd->terminal.controlling_session_id != kernel->session_id)
        return -POSIX_ENOTTY;
    return ofd->terminal.controlling_session_id;
}

int posix_kernel_terminal_get_foreground_pgid(const posix_kernel *kernel,
                                              int fd) {
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    int session = posix_kernel_terminal_session(kernel, fd);
    if (session < 0) return session;
    return kernel->fds[fd].ofd->terminal.foreground_pgid;
}

int posix_kernel_terminal_set_foreground_pgid(posix_kernel *kernel, int fd,
                                              int pgid) {
    if (!posix_kernel_isatty(kernel, fd) || pgid <= 0) return -POSIX_EINVAL;
    int session = posix_kernel_terminal_session(kernel, fd);
    if (session < 0) return session;
    kernel->fds[fd].ofd->terminal.foreground_pgid = pgid;
    return 0;
}

static void route_terminal_signals(posix_kernel *kernel) {
    if (!kernel || kernel->process_group_id <= 0 ||
        !kernel->has_controlling_terminal) return;
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
        posix_ofd *ofd = kernel->fds[fd].ofd;
        if (!ofd || ofd->kind != POSIX_OFD_TERMINAL ||
            ofd->terminal.controlling_session_id != kernel->session_id ||
            ofd->terminal.foreground_pgid != kernel->process_group_id)
            continue;
        if (signal_set_empty(&ofd->terminal.pending_signals)) return;
        for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++) {
            if (signal_bit_test(&ofd->terminal.pending_signals, signal)) {
                signal_bit_clear(&ofd->terminal.pending_signals, signal);
                (void)posix_kernel_signal_raise(kernel, signal);
            }
        }
        return;
    }
}

static void claim_interrupted_signal(posix_kernel *kernel, int signal) {
    posix_thread_context *thread = posix_kernel_thread(kernel);
    consume_selected_signal(kernel, signal, NULL);
    thread->delivered_signal = signal;
    thread->delivered_mask = thread->signal_mask;
    posix_kernel_cancel_wait(kernel);
}

int posix_kernel_signal_interrupt(posix_kernel *kernel) {
    if (!kernel) return 0;
    posix_kernel_alarm_poll(kernel);
    route_terminal_signals(kernel);
    posix_thread_context *thread = posix_kernel_thread(kernel);
    if (signal_set_empty(&kernel->pending_signals) &&
        (!thread || signal_set_empty(&thread->pending_signals)))
        return 0;
    discard_ready_default_notifications(kernel);
    int signal = first_unmasked_pending(kernel);
    if (!signal) return 0;
    claim_interrupted_signal(kernel, signal);
    return -POSIX_EINTR;
}

int posix_kernel_signal_default_pending(posix_kernel *kernel) {
    if (!kernel) return 0;
    posix_kernel_alarm_poll(kernel);
    route_terminal_signals(kernel);
    posix_thread_context *thread = posix_kernel_thread(kernel);
    if (signal_set_empty(&kernel->pending_signals) &&
        (!thread || signal_set_empty(&thread->pending_signals)))
        return 0;
    for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++)
        if (posix_kernel_signal_pending(kernel, signal) &&
            (signal == POSIX_SIGKILL || signal == POSIX_SIGSTOP ||
             !signal_bit_test(&thread->signal_mask, signal)) &&
            kernel->signal_disposition[signal] == POSIX_SIGNAL_DEFAULT &&
            signal != 17 && signal != 18 && signal != 23 && signal != POSIX_SIGWINCH)
            return signal;
    return 0;
}

void posix_kernel_signal_exec(posix_kernel *kernel) {
    posix_kernel_thread(kernel)->aborting = 0;
    for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++) {
        if (kernel->signal_disposition[signal] != POSIX_SIGNAL_HANDLER) continue;
        kernel->signal_disposition[signal] = POSIX_SIGNAL_DEFAULT;
        kernel->signal_handlers[signal] = POSIX_SIG_DFL;
        memset(&kernel->signal_action_masks[signal], 0, sizeof(posix_sigset));
        kernel->signal_action_flags[signal] = 0;
    }
    posix_kernel_thread(kernel)->delivered_signal = 0;
}

static void cancel_thread_wait(posix_kernel *kernel, posix_thread_context *thread) {
    wait_release_ofds(&thread->wait);
    posix_kernel_file_release(thread->wait.lock_file);
    thread->wait.lock_file = NULL;
    message_queue_release(thread->wait.message_queue);
    thread->wait.message_queue = NULL;
    free(thread->wait.message_pending);
    thread->wait.message_pending = NULL;
    thread->wait.message_operation = 0;
    mqueue_description_release(thread->wait.mqueue_description);
    thread->wait.mqueue_description = NULL;
    free(thread->wait.mqueue_pending);
    thread->wait.mqueue_pending = NULL;
    thread->wait.mqueue_operation = 0;
    for (uint32_t i = 0; i < thread->wait.aio_count; i++) {
        aio_release(thread->wait.aio_requests[i]);
        thread->wait.aio_requests[i] = NULL;
    }
    thread->wait.aio_count = 0;
    thread->wait.aio_all = 0;
    if (thread->wait.has_signal_mask) thread->signal_mask = thread->wait.saved_mask;
    thread->wait.active = 0;
    thread->wait.read_minimum = 0;
    thread->wait.has_signal_mask = 0;
    thread->wait.signal_wait = 0;
    if (kernel->lock_owner && kernel->lock_owner->waiting_kernel == kernel) {
        for (posix_thread_context *other = &kernel->initial_thread;
             other; other = other->next)
            if (other->wait.active && other->wait.lock_file) return;
        kernel->lock_owner->waiting_kernel = NULL;
    }
}

void posix_kernel_cancel_wait(posix_kernel *kernel) {
    if (kernel) cancel_thread_wait(kernel, posix_kernel_thread(kernel));
}

void posix_kernel_cancel_all_waits(posix_kernel *kernel) {
    if (!kernel) return;
    for (posix_thread_context *thread = &kernel->initial_thread;
         thread; thread = thread->next)
        cancel_thread_wait(kernel, thread);
}

void posix_kernel_thread_exec(posix_kernel *kernel) {
    if (!kernel || !kernel->current_thread) return;
    posix_kernel_cancel_all_waits(kernel);
    posix_thread_context caller = *kernel->current_thread;
    posix_thread_context *thread = kernel->initial_thread.next;
    while (thread) {
        posix_thread_context *next = thread->next;
        free(thread);
        thread = next;
    }
    kernel->initial_thread = caller;
    kernel->initial_thread.next = NULL;
    kernel->current_thread = &kernel->initial_thread;
    kernel->thread_count = 1;
}

int posix_kernel_wait_active(const posix_kernel *kernel) {
    return kernel && posix_kernel_thread(kernel)->wait.active;
}

uint64_t posix_kernel_wait_generation(const posix_kernel *kernel) {
    return kernel ? posix_kernel_thread(kernel)->wait.generation : 0;
}

static int wait_sets_ready(posix_kernel *kernel,
                           const posix_wait_record *wait) {
    int limit = wait->nfds < POSIX_KERNEL_FD_MAX ?
                wait->nfds : POSIX_KERNEL_FD_MAX;
    for (int fd = 0; fd < limit; fd++) {
        int interested = posix_fd_isset(fd, &wait->readfds) ||
                         posix_fd_isset(fd, &wait->writefds) ||
                         posix_fd_isset(fd, &wait->exceptfds);
        if (!interested) continue;
        /* Wake the suspended syscall so it can reject a replaced descriptor;
         * never let readiness from the replacement satisfy the old wait. */
        if (kernel->fds[fd].ofd != wait->fd_ofds[fd]) return 1;
        int readiness = posix_kernel_query_readiness(kernel, fd);
        if (readiness < 0) continue;
        const posix_ofd *ofd = kernel->fds[fd].ofd;
        if (wait->read_minimum && ofd->kind == POSIX_OFD_TERMINAL &&
            !ofd->terminal.eof && ofd->terminal.input_length < wait->read_minimum)
            readiness &= ~POSIX_POLL_IN;
        if (posix_fd_isset(fd, &wait->readfds) &&
            (readiness & (POSIX_POLL_IN | POSIX_POLL_HUP))) return 1;
        if (posix_fd_isset(fd, &wait->writefds) &&
            (readiness & POSIX_POLL_OUT)) return 1;
        if (posix_fd_isset(fd, &wait->exceptfds) &&
            (readiness & POSIX_POLL_ERR)) return 1;
    }
    return 0;
}

int posix_kernel_wait_poll(posix_kernel *kernel) {
    if (!kernel || !posix_kernel_thread(kernel)->wait.active) return POSIX_WAIT_BLOCKED;
    posix_kernel_alarm_poll(kernel);
    route_terminal_signals(kernel);
    if (posix_kernel_thread(kernel)->wait.signal_wait &&
        first_waited_signal(kernel, &posix_kernel_thread(kernel)->wait.signal_wait_set)) return POSIX_WAIT_READY;
    if (first_unmasked_pending(kernel)) return POSIX_WAIT_SIGNAL;
    if (posix_kernel_thread(kernel)->wait.aio_count) {
        posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
        if (aio_wait_ready(wait)) return POSIX_WAIT_READY;
        if (wait->has_deadline && kernel->clock_now &&
            kernel->clock_now(kernel->clock_data) >= wait->deadline_ns) return POSIX_WAIT_TIMEOUT;
        return POSIX_WAIT_BLOCKED;
    }
    if (posix_kernel_thread(kernel)->wait.mqueue_description) {
        posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
        if (mqueue_wait_ready(kernel, wait)) return POSIX_WAIT_READY;
        if (wait->has_deadline && kernel->clock_now &&
            kernel->clock_now(kernel->clock_data) >= wait->deadline_ns) return POSIX_WAIT_TIMEOUT;
        return POSIX_WAIT_BLOCKED;
    }
    if (posix_kernel_thread(kernel)->wait.message_queue)
        return message_wait_ready(kernel, &posix_kernel_thread(kernel)->wait) ?
            POSIX_WAIT_READY : POSIX_WAIT_BLOCKED;
    if (posix_kernel_thread(kernel)->wait.lock_file) {
        int fd = posix_kernel_thread(kernel)->wait.lock_fd;
        posix_ofd *ofd = fd_valid(fd) ? kernel->fds[fd].ofd : NULL;
        if (!ofd || ofd->kind != POSIX_OFD_REGULAR ||
            ofd->regular.file != posix_kernel_thread(kernel)->wait.lock_file) return POSIX_WAIT_READY;
        return record_conflict(posix_kernel_thread(kernel)->wait.lock_file, kernel->lock_owner,
            posix_kernel_thread(kernel)->wait.lock_type, posix_kernel_thread(kernel)->wait.lock_start, posix_kernel_thread(kernel)->wait.lock_end) ?
            POSIX_WAIT_BLOCKED : POSIX_WAIT_READY;
    }
    if (wait_sets_ready(kernel, &posix_kernel_thread(kernel)->wait)) return POSIX_WAIT_READY;
    if (posix_kernel_thread(kernel)->wait.has_deadline && kernel->clock_now) {
        uint64_t now = kernel->clock_now(kernel->clock_data);
        if (now >= posix_kernel_thread(kernel)->wait.deadline_ns) return POSIX_WAIT_TIMEOUT;
    }
    return POSIX_WAIT_BLOCKED;
}

int posix_kernel_wait_until(posix_kernel *kernel, uint64_t deadline_ns) {
    if (!kernel || !kernel->clock_now) return -POSIX_ENOSYS;
    if (kernel->clock_now(kernel->clock_data) >= deadline_ns) {
        posix_kernel_cancel_wait(kernel);
        return 0;
    }
    if (posix_kernel_thread(kernel)->wait.active && posix_kernel_thread(kernel)->wait.has_deadline &&
        posix_kernel_thread(kernel)->wait.deadline_ns == deadline_ns) return -POSIX_EAGAIN;
    posix_kernel_cancel_wait(kernel);
    posix_fd_zero(&posix_kernel_thread(kernel)->wait.readfds);
    posix_fd_zero(&posix_kernel_thread(kernel)->wait.writefds);
    posix_fd_zero(&posix_kernel_thread(kernel)->wait.exceptfds);
    posix_kernel_thread(kernel)->wait.nfds = 0;
    posix_kernel_thread(kernel)->wait.has_deadline = 1;
    posix_kernel_thread(kernel)->wait.deadline_ns = deadline_ns;
    posix_kernel_thread(kernel)->wait.generation++;
    if (posix_kernel_thread(kernel)->wait.generation == 0) posix_kernel_thread(kernel)->wait.generation = 1;
    posix_kernel_thread(kernel)->wait.active = 1;
    return -POSIX_EAGAIN;
}

static int kernel_wait_read(posix_kernel *kernel, int fd, int minimum) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (wait->active) {
        if (wait_fd_interested(wait, fd) &&
            kernel->fds[fd].ofd != wait->fd_ofds[fd]) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EBADF;
        }
        return -POSIX_EAGAIN;
    }
    int readiness = posix_kernel_query_readiness(kernel, fd);
    if (readiness < 0) return readiness;
    const posix_ofd *ofd = kernel->fds[fd].ofd;
    if (minimum && ofd->kind == POSIX_OFD_TERMINAL &&
        !ofd->terminal.eof && ofd->terminal.input_length < minimum)
        readiness &= ~POSIX_POLL_IN;
    if (readiness & (POSIX_POLL_IN | POSIX_POLL_HUP)) {
        posix_kernel_cancel_wait(kernel);
        return 0;
    }
    posix_fd_zero(&wait->readfds);
    posix_fd_set_bit(fd, &wait->readfds);
    posix_fd_zero(&wait->writefds);
    posix_fd_zero(&wait->exceptfds);
    wait->nfds = fd + 1;
    wait->read_minimum = minimum;
    wait->has_deadline = 0;
    wait->has_signal_mask = 0;
    wait->generation++;
    if (wait->generation == 0) wait->generation = 1;
    int snapshot = wait_snapshot_ofds(kernel, wait);
    if (snapshot) return snapshot;
    wait->active = 1;
    return -POSIX_EAGAIN;
}

int posix_kernel_wait_read(posix_kernel *kernel, int fd) {
    return kernel_wait_read(kernel, fd, 0);
}

/* --- Readiness --- */

int posix_kernel_query_readiness(posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;

    int mask = 0;
    switch (ofd->kind) {
    case POSIX_OFD_STREAM:
        if (ofd->input_handle >= 0 &&
            (ofd->terminal.input_length || ofd->terminal.eof)) mask |= POSIX_POLL_IN;
        if (ofd->terminal.eof) mask |= POSIX_POLL_HUP;
        if (ofd->output_handle >= 0) mask |= POSIX_POLL_OUT;
        break;
    case POSIX_OFD_TERMINAL:
        if (ofd->terminal.eof || ofd->terminal.input_length > 0) {
            int readable = !(ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON);
            if (ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) {
                for (int i = 0; i < ofd->terminal.input_length; i++) {
                    if (ofd->terminal.input[i] == '\n') { readable = 1; break; }
                }
            }
            if (readable) mask |= POSIX_POLL_IN;
        }
        if (ofd->terminal.eof)
            mask |= POSIX_POLL_HUP;
        if (!ofd->stream_mode || ofd->output_handle >= 0)
            mask |= POSIX_POLL_OUT; /* terminal output is always ready */
        break;
    case POSIX_OFD_PIPE_READ:
        if (ofd->pipe->length > 0)
            mask |= POSIX_POLL_IN;
        if (ofd->pipe->writers == 0) {
            mask |= POSIX_POLL_IN | POSIX_POLL_HUP;
        }
        break;
    case POSIX_OFD_PIPE_WRITE:
        if (ofd->pipe->readers == 0)
            mask |= POSIX_POLL_ERR;
        else if (ofd->pipe->length < ofd->pipe->capacity)
            mask |= POSIX_POLL_OUT;
        break;
    case POSIX_OFD_REGULAR:
        if (ofd->regular.readable &&
            ofd->regular.offset < ofd->regular.file->data_capacity)
            mask |= POSIX_POLL_IN;
        if (ofd->regular.writable) mask |= POSIX_POLL_OUT;
        break;
    case POSIX_OFD_DIRECTORY:
        mask |= POSIX_POLL_IN;
        break;
    case POSIX_OFD_NULL:
        if (ofd->null_device.readable) mask |= POSIX_POLL_IN;
        if (ofd->null_device.writable) mask |= POSIX_POLL_OUT;
        break;
    }
    return mask;
}

/* --- Terminal operations --- */

int posix_kernel_terminal_enqueue(posix_kernel *kernel, int fd,
                                  const uint8_t *data, int length) {
    return posix_kernel_terminal_enqueue_echo(kernel, fd, data, length, NULL, NULL);
}

int posix_kernel_terminal_enqueue_echo(posix_kernel *kernel, int fd,
    const uint8_t *data, int length, posix_terminal_echo_fn echo, void *context) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    if (!data || length < 0) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_TERMINAL && ofd->kind != POSIX_OFD_STREAM)
        return -POSIX_EINVAL;
    if (ofd->stream_mode && ofd->input_handle < 0) return -POSIX_EBADF;

    int avail = ofd->terminal.input_capacity - ofd->terminal.input_length;
    int echoing = echo && (ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ECHO);
    for (int i = 0; i < length && avail > 0; i++) {
        uint8_t byte = data[i];
        if ((ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ISIG) &&
            byte == ofd->terminal.termios.cc[POSIX_TERMIOS_VINTR]) {
            ofd->terminal.input_length = 0;
            if (kernel->has_controlling_terminal &&
                ofd->terminal.controlling_session_id == kernel->session_id &&
                ofd->terminal.foreground_pgid == kernel->process_group_id)
                posix_kernel_signal_raise(kernel, 2);
            else
                signal_bit_set(&ofd->terminal.pending_signals, 2);
            avail = ofd->terminal.input_capacity;
            if (echoing) echo(context, fd, (const uint8_t *)"^C\n", 3);
            continue;
        }
        if (ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) {
            if (byte == '\r' && (ofd->terminal.termios.iflag & POSIX_TERMIOS_IFLAG_ICRNL))
                byte = '\n';
            if (byte == ofd->terminal.termios.cc[POSIX_TERMIOS_VERASE] || byte == 8) {
                if (ofd->terminal.input_length > 0 &&
                    ofd->terminal.input[ofd->terminal.input_length - 1] != '\n') {
                    ofd->terminal.input_length--;
                    if (echoing) echo(context, fd, (const uint8_t *)"\b \b", 3);
                }
                avail = ofd->terminal.input_capacity - ofd->terminal.input_length;
                continue;
            }
            if (byte == ofd->terminal.termios.cc[POSIX_TERMIOS_VKILL]) {
                while (ofd->terminal.input_length > 0 &&
                       ofd->terminal.input[ofd->terminal.input_length - 1] != '\n') {
                    ofd->terminal.input_length--;
                    if (echoing) echo(context, fd, (const uint8_t *)"\b \b", 3);
                }
                avail = ofd->terminal.input_capacity - ofd->terminal.input_length;
                continue;
            }
            if (byte == ofd->terminal.termios.cc[POSIX_TERMIOS_VEOF]) {
                /* VEOF terminates pending canonical input without adding a
                 * byte, and produces immediate EOF on an empty line. */
                ofd->terminal.eof = 1;
                continue;
            }
        }
        ofd->terminal.input[ofd->terminal.input_length++] = byte;
        if (echoing) echo(context, fd, &byte, 1);
        avail--;
    }
    return 0;
}

int posix_kernel_terminal_signal_eof(posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_TERMINAL && ofd->kind != POSIX_OFD_STREAM)
        return -POSIX_EINVAL;
    ofd->terminal.eof = 1;
    return 0;
}

int posix_kernel_terminal_process_output(const posix_kernel *kernel, int fd,
                                         const uint8_t *input, int length,
                                         uint8_t *output, int capacity) {
    if (!kernel || !fd_valid(fd) || !input || length < 0 || !output || capacity < 0)
        return -POSIX_EINVAL;
    const posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_TERMINAL) return -POSIX_EINVAL;
    int post = (ofd->terminal.termios.oflag & POSIX_TERMIOS_OFLAG_OPOST) != 0;
    int onlcr = (ofd->terminal.termios.oflag & POSIX_TERMIOS_OFLAG_ONLCR) != 0;
    if (!post || !onlcr) {
        if (length > capacity) return -POSIX_E2BIG;
        if (length > 0) memcpy(output, input, (size_t)length);
        return length;
    }
    int written = 0;
    for (int i = 0; i < length; i++) {
        int extra = input[i] == '\n' ? 2 : 1;
        if (written > capacity - extra) return -POSIX_E2BIG;
        if (extra == 2) output[written++] = '\r';
        output[written++] = input[i];
    }
    return written;
}

int posix_kernel_isatty(const posix_kernel *kernel, int fd) {
    return kernel && fd_valid(fd) && kernel->fds[fd].ofd &&
           kernel->fds[fd].ofd->kind == POSIX_OFD_TERMINAL;
}

int posix_kernel_tcgetattr(posix_kernel *kernel, int fd,
                           posix_termios *termios) {
    if (!termios) return -POSIX_EFAULT;
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    *termios = kernel->fds[fd].ofd->terminal.termios;
    return 0;
}

int posix_kernel_tcsetattr(posix_kernel *kernel, int fd,
                           const posix_termios *termios) {
    if (!termios) return -POSIX_EFAULT;
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    kernel->fds[fd].ofd->terminal.termios = *termios;
    return 0;
}

int posix_kernel_tcflow(posix_kernel *kernel, int fd, int action) {
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    /* The browser terminal has no hardware flow-control queue. Validate the
     * action while keeping its input/output streams continuously enabled. */
    if (action < POSIX_TCOOFF || action > POSIX_TCION)
        return -POSIX_EINVAL;
    return 0;
}

int posix_kernel_terminal_get_winsize(const posix_kernel *kernel, int fd,
                                      posix_winsize *winsize) {
    if (!winsize) return -POSIX_EFAULT;
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    *winsize = kernel->fds[fd].ofd->terminal.winsize;
    return 0;
}

int posix_kernel_terminal_set_winsize(posix_kernel *kernel, int fd,
                                      const posix_winsize *winsize) {
    if (!winsize) return -POSIX_EFAULT;
    if (!posix_kernel_isatty(kernel, fd)) return -POSIX_EBADF;
    posix_winsize *current = &kernel->fds[fd].ofd->terminal.winsize;
    if (current->rows == winsize->rows &&
        current->columns == winsize->columns &&
        current->xpixels == winsize->xpixels &&
        current->ypixels == winsize->ypixels)
        return 0;
    *current = *winsize;
    (void)posix_kernel_signal_raise(kernel, POSIX_SIGWINCH);
    return 0;
}

/* --- Pipe --- */

int posix_kernel_pipe(posix_kernel *kernel, int fds[2]) {
    if (!kernel || !fds) return -POSIX_EINVAL;

    int rfd = kernel_find_free_fd(kernel, 0);
    if (rfd < 0) return rfd;
    int wfd = kernel_find_free_fd(kernel, rfd + 1);
    if (wfd < 0) return wfd;

    posix_pipe *p = calloc(1, sizeof(posix_pipe));
    if (!p) return -POSIX_ENOMEM;
    p->buffer = malloc(POSIX_PIPE_CAPACITY);
    if (!p->buffer) { free(p); return -POSIX_ENOMEM; }
    p->length = 0;
    p->capacity = POSIX_PIPE_CAPACITY;
    p->readers = 1;
    p->writers = 1;

    posix_ofd *rofd = ofd_alloc(POSIX_OFD_PIPE_READ);
    if (!rofd) { free(p->buffer); free(p); return -POSIX_ENOMEM; }
    rofd->pipe = p;

    posix_ofd *wofd = ofd_alloc(POSIX_OFD_PIPE_WRITE);
    if (!wofd) {
        p->readers = p->writers = 0;
        ofd_release(rofd);
        return -POSIX_ENOMEM;
    }
    wofd->pipe = p;
    wofd->status->flags = POSIX_O_WRONLY;

    kernel->fds[rfd].ofd = rofd;
    kernel->fds[rfd].cloexec = 0;
    kernel->fds[wfd].ofd = wofd;
    kernel->fds[wfd].cloexec = 0;
    fds[0] = rfd;
    fds[1] = wfd;
    return 0;
}

int posix_kernel_fionread(const posix_kernel *kernel, int fd, int *available) {
    if (!kernel || !available || !fd_valid(fd)) return -POSIX_EINVAL;
    const posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind == POSIX_OFD_PIPE_READ) {
        *available = ofd->pipe->length;
        return 0;
    }
    if (ofd->kind == POSIX_OFD_TERMINAL || ofd->kind == POSIX_OFD_STREAM) {
        *available = ofd->terminal.input_length;
        return 0;
    }
    return -POSIX_EINVAL;
}

/* --- Descriptor operations --- */

int posix_kernel_close(posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind == POSIX_OFD_REGULAR)
        record_release_file(kernel->lock_owner, ofd->regular.file);
    kernel->fds[fd].ofd = NULL;
    pipe_count_dec(ofd);
    ofd_release(ofd);
    return 0;
}

static int kernel_open_validate_flags(int flags) {
    if (flags & ~(POSIX_O_WRONLY | POSIX_O_RDWR | POSIX_O_CREAT | POSIX_O_EXCL |
                  POSIX_O_TRUNC | POSIX_O_APPEND | POSIX_O_NONBLOCK |
                  POSIX_O_DIRECTORY | POSIX_O_NOCTTY | POSIX_O_NOFOLLOW |
                  POSIX_O_CLOEXEC)) return -POSIX_EINVAL;
    if ((flags & POSIX_O_WRONLY) && (flags & POSIX_O_RDWR))
        return -POSIX_EINVAL;
    return 0;
}

/* Backing objects such as shared memory already own a namespace node;
 * reuse descriptor ownership without treating their private names as paths. */
static int kernel_open_node(posix_kernel *kernel, posix_kernel_path_node *node,
                             int flags) {
    int result = kernel_open_validate_flags(flags);
    if (result < 0) return result;
    if (!node) return -POSIX_ENOENT;
    if ((flags & POSIX_O_DIRECTORY) && node->metadata.kind != POSIX_NODE_DIRECTORY)
        return -POSIX_ENOTDIR;
    if (node->metadata.kind == POSIX_NODE_DIRECTORY) {
        if (flags & (POSIX_O_WRONLY | POSIX_O_RDWR | POSIX_O_CREAT |
                     POSIX_O_TRUNC | POSIX_O_APPEND)) return -POSIX_EISDIR;
        int directory_fd = kernel_find_free_fd(kernel, 0);
        if (directory_fd < 0) return directory_fd;
        posix_ofd *directory = ofd_alloc(POSIX_OFD_DIRECTORY);
        if (!directory) return -POSIX_ENOMEM;
        directory->directory.node = node;
        directory->directory.index = 0;
        directory->status->flags = flags & (POSIX_O_DIRECTORY | POSIX_O_NONBLOCK);
        kernel->fds[directory_fd].ofd = directory;
        kernel->fds[directory_fd].cloexec = !!(flags & POSIX_O_CLOEXEC);
        return directory_fd;
    }
    if (node->metadata.kind == POSIX_NODE_NULL) {
        int fd = kernel_find_free_fd(kernel, 0);
        if (fd < 0) return fd;
        posix_ofd *ofd = ofd_alloc(POSIX_OFD_NULL);
        if (!ofd) return -POSIX_ENOMEM;
        ofd->null_device.file = node->file;
        posix_file_object_retain(node->file);
        ofd->null_device.readable = !(flags & POSIX_O_WRONLY);
        ofd->null_device.writable = !!(flags & (POSIX_O_WRONLY | POSIX_O_RDWR));
        ofd->status->flags = flags & (POSIX_O_WRONLY | POSIX_O_RDWR |
                                    POSIX_O_APPEND | POSIX_O_NONBLOCK);
        kernel->fds[fd].ofd = ofd;
        kernel->fds[fd].cloexec = !!(flags & POSIX_O_CLOEXEC);
        return fd;
    }
    if (node->metadata.kind != POSIX_NODE_REGULAR) return -POSIX_ENOENT;
    int fd = kernel_find_free_fd(kernel, 0);
    if (fd < 0) return fd;
    posix_ofd *ofd = ofd_alloc(POSIX_OFD_REGULAR);
    if (!ofd) return -POSIX_ENOMEM;
    ofd->regular.node = node;
    ofd->regular.file = node->file;
    posix_file_object_retain(ofd->regular.file);
    ofd->regular.offset = (flags & POSIX_O_APPEND) ?
        ofd->regular.file->data_capacity : 0;
    ofd->regular.readable = !(flags & POSIX_O_WRONLY);
    ofd->regular.writable = (flags & (POSIX_O_WRONLY | POSIX_O_RDWR)) != 0;
    ofd->status->flags = flags & (POSIX_O_WRONLY | POSIX_O_RDWR |
                                POSIX_O_APPEND | POSIX_O_NONBLOCK);
    if ((flags & POSIX_O_TRUNC) && ofd->regular.writable) {
        (void)file_object_resize(ofd->regular.file, 0);
        node->file->metadata.size = 0;
        metadata_set_now(kernel, &node->file->metadata);
    }
    kernel->fds[fd].ofd = ofd;
    kernel->fds[fd].cloexec = !!(flags & POSIX_O_CLOEXEC);
    return fd;
}

static int kernel_open_at(posix_kernel *kernel, int directory, const uint8_t *path,
                           size_t length, int flags, int mode) {
    if (!kernel || !path || length == 0 || length >= POSIX_PATH_MAX)
        return -POSIX_EINVAL;
    int result = kernel_open_validate_flags(flags);
    if (result < 0) return result;
    char normalized[POSIX_PATH_NODE_NAME_MAX];
    result = path_resolve_at(kernel, directory, path, length, path[length - 1] == '/',
                             !!(flags & POSIX_O_CREAT), normalized);
    if (result < 0) return result;
    posix_kernel_path_node *node = path_find(kernel, normalized);
    if (node && (flags & POSIX_O_CREAT) && (flags & POSIX_O_EXCL))
        return -POSIX_EEXIST;
    if (node && node->metadata.kind == POSIX_NODE_SYMLINK &&
        (flags & POSIX_O_NOFOLLOW)) return -POSIX_ELOOP;
    if (node && node->metadata.kind == POSIX_NODE_SYMLINK) {
        result = path_resolve_at(kernel, directory, path, length, 1,
                                  !!(flags & POSIX_O_CREAT), normalized);
        if (result < 0) return result;
        node = path_find(kernel, normalized);
    }
    if (!node && path[length - 1] == '/') return -POSIX_EISDIR;
    if ((flags & POSIX_O_DIRECTORY) &&
        (!node || node->metadata.kind != POSIX_NODE_DIRECTORY))
        return node ? -POSIX_ENOTDIR : -POSIX_ENOENT;
    if (!node) {
        if (path_prefix_is_file(kernel, normalized)) return -POSIX_ENOTDIR;
        if (!(flags & POSIX_O_CREAT)) return -POSIX_ENOENT;
        if (kernel_find_free_fd(kernel, 0) < 0) return -POSIX_EMFILE;
        posix_path_metadata metadata = { POSIX_NODE_REGULAR,
            ((uint32_t)mode & 07777u) & ~kernel->creation_mask, 0, 0, 0,
            posix_kernel_allocate_inode(kernel), 0, 0 };
        metadata_set_now(kernel, &metadata);
        result = posix_kernel_path_add_data(kernel, normalized, &metadata, NULL, 0);
        if (result < 0) return result;
        node = path_find(kernel, normalized);
    }
    return kernel_open_node(kernel, node, flags);
}

int posix_kernel_open(posix_kernel *kernel, const uint8_t *path,
                       size_t length, int flags, int mode) {
    return kernel_open_at(kernel, POSIX_AT_FDCWD, path, length, flags, mode);
}

int posix_kernel_openat(posix_kernel *kernel, int directory,
                        const uint8_t *path, size_t length, int flags, int mode) {
    if (!length) return -POSIX_ENOENT;
    return kernel_open_at(kernel, directory, path, length, flags, mode);
}

static int shm_internal_name(const uint8_t *name, size_t length,
                             char *path, size_t capacity) {
    static const char prefix[] = "/__waste_shm__";
    size_t prefix_length = sizeof(prefix) - 1;
    if (!name || !path || length < 2 || name[0] != '/' ||
        length >= POSIX_PATH_MAX || prefix_length + length >= capacity)
        return -POSIX_EINVAL;
    for (size_t i = 1; i < length; i++)
        if (name[i] == '/') return -POSIX_EINVAL;
    memcpy(path, prefix, prefix_length);
    memcpy(path + prefix_length, name, length);
    path[prefix_length + length] = 0;
    return 0;
}

int posix_kernel_shm_open(posix_kernel *kernel, const uint8_t *name,
                          size_t length, int flags, int mode) {
    posix_shm_object *object = NULL;
    posix_kernel_path_node *node;
    char path[POSIX_PATH_NODE_NAME_MAX];
    int created = 0;
    int status = shm_internal_name(name, length, path, sizeof(path));
    if (status < 0) return status;
    if (!kernel->shm_namespace) return -POSIX_ENOSYS;
    for (uint32_t i = 0; i < kernel->shm_namespace->count; i++)
        if (strlen(kernel->shm_namespace->objects[i].name) == length &&
            memcmp(kernel->shm_namespace->objects[i].name, name, length) == 0) {
            if ((flags & (POSIX_O_CREAT | POSIX_O_EXCL)) ==
                (POSIX_O_CREAT | POSIX_O_EXCL))
                return -POSIX_EEXIST;
            object = &kernel->shm_namespace->objects[i];
            break;
        }
    if (kernel_find_free_fd(kernel, 0) < 0) return -POSIX_EMFILE;
    if (!object) {
        if (!(flags & POSIX_O_CREAT)) return -POSIX_ENOENT;
        if (kernel->shm_namespace->count >= POSIX_SHM_OBJECT_MAX)
            return -POSIX_ENOMEM;
        object = &kernel->shm_namespace->objects[kernel->shm_namespace->count++];
        memcpy(object->name, name, length);
        object->name[length] = 0;
        posix_path_metadata metadata = { POSIX_NODE_REGULAR,
            ((uint32_t)(mode ? mode : 0666) & 0777u) & ~kernel->creation_mask,
            kernel->uid, kernel->gid,
            0, posix_kernel_allocate_inode(kernel), 0, 0 };
        metadata_set_now(kernel, &metadata);
        object->file = file_object_create(NULL, 0, &metadata, kernel->resources);
        if (!object->file) {
            kernel->shm_namespace->count--;
            return -POSIX_ENOMEM;
        }
        object->mode = (uint32_t)(mode ? mode : 0666) & 0777u;
        object->uid = kernel->uid;
        object->gid = kernel->gid;
        created = 1;
    }
    if (kernel->uid != 0) {
        uint32_t permissions = object->uid == kernel->uid ?
            (object->mode >> 6) & 7u :
            (kernel_group_member(kernel, object->gid) ? (object->mode >> 3) & 7u :
                                          object->mode & 7u);
        uint32_t required = (flags & (POSIX_O_WRONLY | POSIX_O_RDWR)) ? 2u : 4u;
        if ((permissions & required) != required) {
            if (created) {
                posix_kernel_file_release(object->file);
                memset(object, 0, sizeof(*object));
                kernel->shm_namespace->count--;
            }
            return -POSIX_EACCES;
        }
    }
    node = path_find(kernel, path);
    if (!node) {
        posix_path_metadata metadata = object->file->metadata;
        status = posix_kernel_path_add_data(kernel, path, &metadata, NULL, 0);
        if (status < 0) return status;
        node = path_find(kernel, path);
    }
    if (!node) return -POSIX_ENOENT;
    if (node->file != object->file) {
        posix_file_object_retain(object->file);
        posix_kernel_file_release(node->file);
        node->file = object->file;
    }
    node->metadata.size = (int64_t)object->file->data_capacity;
    /* Exclusivity was checked against the shared-memory namespace above;
     * the backing path has already been materialized for this object. */
    return kernel_open_node(kernel, node, flags & ~POSIX_O_EXCL);
}

int posix_kernel_shm_unlink(posix_kernel *kernel, const uint8_t *name,
                            size_t length) {
    char path[POSIX_PATH_NODE_NAME_MAX];
    int status = shm_internal_name(name, length, path, sizeof(path));
    if (status < 0) return status;
    if (!kernel->shm_namespace) return -POSIX_ENOSYS;
    for (uint32_t i = 0; i < kernel->shm_namespace->count; i++)
        if (strlen(kernel->shm_namespace->objects[i].name) == length &&
            memcmp(kernel->shm_namespace->objects[i].name, name, length) == 0) {
            posix_kernel_file_release(kernel->shm_namespace->objects[i].file);
            for (; i + 1 < kernel->shm_namespace->count; i++)
                kernel->shm_namespace->objects[i] =
                    kernel->shm_namespace->objects[i + 1];
            memset(&kernel->shm_namespace->objects[
                       --kernel->shm_namespace->count], 0,
                   sizeof(kernel->shm_namespace->objects[0]));
            return 0;
        }
    (void)path;
    return -POSIX_ENOENT;
}

int posix_kernel_readdir(posix_kernel *kernel, int fd, char *name,
                         size_t capacity, posix_path_metadata *metadata) {
    if (!kernel || !fd_valid(fd) || !name || capacity == 0 || !metadata)
        return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_DIRECTORY) return -POSIX_ENOTDIR;
    if (!ofd->directory.node) return -POSIX_ENOENT;
    const char *parent = ofd->directory.node->path;
    size_t parent_length = strlen(parent);
    if (ofd->directory.index < 2) {
        const char *synthetic_name = ofd->directory.index == 0 ? "." : "..";
        posix_kernel_path_node *synthetic_node = ofd->directory.node;
        if (ofd->directory.index == 1 && parent_length > 1) {
            char parent_path[POSIX_PATH_NODE_NAME_MAX];
            memcpy(parent_path, parent, parent_length + 1);
            char *separator = parent_path + parent_length;
            while (separator > parent_path && *separator != '/') separator--;
            if (separator == parent_path) parent_path[1] = '\0';
            else *separator = '\0';
            synthetic_node = path_find(kernel, parent_path);
            if (!synthetic_node) return -POSIX_ENOENT;
        }
        if (capacity < strlen(synthetic_name) + 1) return -POSIX_ERANGE;
        memcpy(name, synthetic_name, strlen(synthetic_name) + 1);
        *metadata = synthetic_node->metadata;
        ofd->directory.index++;
        return 1;
    }
    for (int i = ofd->directory.index - 2;
         i < kernel->path_node_count; i++) {
        const char *candidate = kernel->path_nodes[i].path;
        size_t length = strlen(candidate);
        size_t start = parent_length == 1 ? 1 : parent_length + 1;
        if (length <= start || strncmp(candidate, parent, parent_length) != 0 ||
            (parent_length > 1 && candidate[parent_length] != '/')) continue;
        int nested = 0;
        for (size_t at = start; at < length; at++)
            if (candidate[at] == '/') { nested = 1; break; }
        if (nested) continue;
        size_t name_length = length - start;
        if (name_length + 1 > capacity) return -POSIX_ERANGE;
        memcpy(name, candidate + start, name_length + 1);
        *metadata = *node_metadata(&kernel->path_nodes[i]);
        ofd->directory.index = i + 3;
        return 1;
    }
    ofd->directory.index = kernel->path_node_count + 2;
    return 0;
}

int posix_kernel_lseek(posix_kernel *kernel, int fd, int64_t offset,
                       int whence, int64_t *result) {
    return posix_kernel_seek(kernel, fd, offset, whence, INT64_MAX, result);
}

int posix_kernel_seek(posix_kernel *kernel, int fd, int64_t offset,
                      int whence, int64_t maximum, int64_t *result) {
    if (!kernel || !result || maximum < 0) return -POSIX_EINVAL;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd && ofd->kind == POSIX_OFD_NULL) {
        if (whence < 0 || whence > 2) return -POSIX_EINVAL;
        *result = 0;
        return 0;
    }
    if (ofd->kind != POSIX_OFD_REGULAR) return -POSIX_ESPIPE;
    int64_t base = whence == 0 ? 0 : whence == 1 ? (int64_t)ofd->regular.offset :
        whence == 2 ? (int64_t)ofd->regular.file->data_capacity : INT64_MIN;
    if (base == INT64_MIN || offset < -base) return -POSIX_EINVAL;
    if (offset > INT64_MAX - base || base + offset > maximum) return -POSIX_EOVERFLOW;
    ofd->regular.offset = (uint64_t)(base + offset);
    *result = (int64_t)ofd->regular.offset;
    return 0;
}

int posix_kernel_dup(posix_kernel *kernel, int oldfd) {
    if (!kernel || !fd_valid(oldfd)) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[oldfd].ofd;
    if (!ofd) return -POSIX_EBADF;

    int newfd = kernel_find_free_fd(kernel, 0);
    if (newfd < 0) return newfd;

    ofd->ref_count++;
    if (ofd->kind == POSIX_OFD_PIPE_READ) ofd->pipe->readers++;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) ofd->pipe->writers++;
    kernel->fds[newfd].ofd = ofd;
    kernel->fds[newfd].cloexec = 0;
    return newfd;
}

int posix_kernel_dupfd(posix_kernel *kernel, int oldfd, int minfd,
                       int cloexec) {
    if (!kernel || !fd_valid(oldfd) || minfd < 0) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[oldfd].ofd;
    if (!ofd) return -POSIX_EBADF;

    if ((uint64_t)minfd >= kernel->nofile_cur) return -POSIX_EINVAL;
    int newfd = kernel_find_free_fd(kernel, minfd);
    if (newfd < 0) return newfd;

    ofd->ref_count++;
    if (ofd->kind == POSIX_OFD_PIPE_READ) ofd->pipe->readers++;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) ofd->pipe->writers++;
    kernel->fds[newfd].ofd = ofd;
    kernel->fds[newfd].cloexec = cloexec ? 1 : 0;
    return newfd;
}

int posix_kernel_fchdir(posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_DIRECTORY) return -POSIX_ENOTDIR;
    if (!ofd->directory.node) return -POSIX_ENOENT;
    return posix_kernel_path_set_cwd(kernel, ofd->directory.node->path);
}

int posix_kernel_dup2(posix_kernel *kernel, int oldfd, int newfd) {
    if (!kernel) return -POSIX_EINVAL;
    if (!fd_valid(oldfd) || !fd_valid(newfd)) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[oldfd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (oldfd == newfd) return newfd;
    if ((uint64_t)newfd >= kernel->nofile_cur) return -POSIX_EBADF;

    /* Close newfd if open */
    if (kernel->fds[newfd].ofd)
        posix_kernel_close(kernel, newfd);

    ofd->ref_count++;
    if (ofd->kind == POSIX_OFD_PIPE_READ) ofd->pipe->readers++;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) ofd->pipe->writers++;
    kernel->fds[newfd].ofd = ofd;
    kernel->fds[newfd].cloexec = 0;
    return newfd;
}

static int record_lock(posix_kernel *kernel, int fd, int command,
                        posix_flock *lock, int64_t maximum) {
    if (!kernel || !lock) {
        if (kernel && command == POSIX_F_SETLKW) posix_kernel_cancel_wait(kernel);
        return -POSIX_EFAULT;
    }
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) {
        if (command == POSIX_F_SETLKW) posix_kernel_cancel_wait(kernel);
        return -POSIX_EBADF;
    }
    if (command != POSIX_F_GETLK && command != POSIX_F_SETLK &&
        command != POSIX_F_SETLKW) return -POSIX_EINVAL;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind != POSIX_OFD_REGULAR) {
        if (command == POSIX_F_SETLKW) posix_kernel_cancel_wait(kernel);
        return -POSIX_EINVAL;
    }
    posix_lock_owner *owner = kernel->lock_owner;
    if (!owner) return -POSIX_ENOSYS;
    posix_file_object *file = ofd->regular.file;
    int type = lock->type;
    uint64_t start, end;
    if (command == POSIX_F_SETLKW && posix_kernel_thread(kernel)->wait.active && posix_kernel_thread(kernel)->wait.lock_file) {
        if (posix_kernel_thread(kernel)->wait.lock_fd != fd || posix_kernel_thread(kernel)->wait.lock_file != file) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EBADF;
        }
        type = posix_kernel_thread(kernel)->wait.lock_type;
        start = posix_kernel_thread(kernel)->wait.lock_start;
        end = posix_kernel_thread(kernel)->wait.lock_end;
    } else {
        if (type != POSIX_F_RDLCK && type != POSIX_F_WRLCK && type != POSIX_F_UNLCK)
            return -POSIX_EINVAL;
        if (command == POSIX_F_GETLK && type == POSIX_F_UNLCK) return -POSIX_EINVAL;
        if (lock->whence < 0 || lock->whence > 2) return -POSIX_EINVAL;
        if (maximum == INT32_MAX && (lock->start < INT32_MIN || lock->start > INT32_MAX ||
            lock->length < INT32_MIN || lock->length > INT32_MAX)) return -POSIX_EOVERFLOW;
        uint64_t base = lock->whence == 0 ? 0 : lock->whence == 1 ?
            ofd->regular.offset : file->data_capacity;
        if (base > INT64_MAX || (lock->start > 0 && base > (uint64_t)(INT64_MAX - lock->start)))
            return -POSIX_EOVERFLOW;
        int64_t position = (int64_t)base + lock->start;
        if (position < 0) return -POSIX_EINVAL;
        if (position > maximum) return -POSIX_EOVERFLOW;
        if (lock->length < 0) {
            if (position + lock->length < 0) return -POSIX_EINVAL;
            start = (uint64_t)(position + lock->length);
            end = (uint64_t)position - 1;
        } else {
            start = (uint64_t)position;
            end = lock->length ? start + (uint64_t)lock->length - 1 : UINT64_MAX;
            if (lock->length && end > (uint64_t)maximum) return -POSIX_EOVERFLOW;
        }
    }
    if (command != POSIX_F_GETLK &&
        ((type == POSIX_F_RDLCK && !ofd->regular.readable) ||
         (type == POSIX_F_WRLCK && !ofd->regular.writable))) return -POSIX_EBADF;
    if (command == POSIX_F_SETLKW && posix_kernel_signal_interrupt(kernel)) {
        /* The guest adapter can restart after a handler changes the fd offset.
         * Preserve the already resolved range in its private retry operand;
         * SETLKW never copies this operand back into the guest struct flock. */
        lock->type = type;
        lock->whence = 0;
        lock->start = (int64_t)start;
        lock->length = end == UINT64_MAX ? 0 : (int64_t)(end - start + 1);
        return -POSIX_EINTR;
    }
    posix_record_lock *conflict = type == POSIX_F_UNLCK ? NULL :
        record_conflict(file, owner, type, start, end);
    if (command == POSIX_F_GETLK) {
        if (!conflict) { lock->type = POSIX_F_UNLCK; return 0; }
        uint64_t length = conflict->end == UINT64_MAX ? 0 : conflict->end - conflict->start + 1;
        if (conflict->start > (uint64_t)maximum || length > (uint64_t)maximum) return -POSIX_EOVERFLOW;
        lock->type = conflict->type;
        lock->whence = 0;
        lock->start = (int64_t)conflict->start;
        lock->length = (int64_t)length;
        lock->pid = conflict->owner->pid;
        return 0;
    }
    if (!conflict) {
        if (command == POSIX_F_SETLKW) posix_kernel_cancel_wait(kernel);
        return record_replace(file, owner, type, start, end);
    }
    if (command == POSIX_F_SETLK) return -POSIX_EAGAIN;
    posix_lock_owner *visited[POSIX_RECORD_LOCK_MAX];
    unsigned count = 0;
    for (posix_record_lock *record = file->locks; record; record = record->file_next) {
        if (record->owner == owner || !record_overlap(start, end, record) ||
            (type != POSIX_F_WRLCK && record->type != POSIX_F_WRLCK)) continue;
        int cycle = record_wait_cycle(record->owner, owner, visited, &count);
        if (cycle) {
            posix_kernel_cancel_wait(kernel);
            return cycle < 0 ? cycle : -POSIX_EDEADLK;
        }
    }
    if (!posix_kernel_thread(kernel)->wait.active) {
        if (file->refs == UINT32_MAX) return -POSIX_ENOLCK;
        posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
        posix_fd_zero(&wait->readfds);
        posix_fd_zero(&wait->writefds);
        posix_fd_zero(&wait->exceptfds);
        wait->nfds = wait->has_deadline = wait->has_signal_mask = 0;
        wait->lock_file = file;
        posix_file_object_retain(file);
        wait->lock_fd = fd;
        wait->lock_type = type;
        wait->lock_start = start;
        wait->lock_end = end;
        if (++wait->generation == 0) wait->generation = 1;
        wait->active = 1;
        owner->waiting_kernel = kernel;
    } else if (!posix_kernel_thread(kernel)->wait.lock_file) return -POSIX_EBUSY;
    return -POSIX_EAGAIN;
}

int posix_kernel_record_lock(posix_kernel *kernel, int fd, int command, posix_flock *lock) {
    return record_lock(kernel, fd, command, lock, INT32_MAX);
}

int posix_kernel_record_lock64(posix_kernel *kernel, int fd, int command, posix_flock *lock) {
    return record_lock(kernel, fd, command, lock, INT64_MAX);
}

int posix_kernel_get_cloexec(const posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    return kernel->fds[fd].cloexec ? POSIX_FD_CLOEXEC : 0;
}

int posix_kernel_set_cloexec(posix_kernel *kernel, int fd, int enabled) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd)
        return -POSIX_EBADF;
    if (enabled != 0 && enabled != POSIX_FD_CLOEXEC) return -POSIX_EINVAL;
    kernel->fds[fd].cloexec = enabled ? 1 : 0;
    return 0;
}

int posix_kernel_get_status_flags(const posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    return kernel->fds[fd].ofd->status->flags;
}

int posix_kernel_set_status_flags(posix_kernel *kernel, int fd, int flags) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    /* Access mode, creation flags and descriptor flags cannot be changed by
     * F_SETFL. dup/fork share these mutable flags through the same OFD. */
    const int mutable = POSIX_O_APPEND | POSIX_O_NONBLOCK;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    ofd->status->flags = (ofd->status->flags & ~mutable) | (flags & mutable);
    return 0;
}

void posix_kernel_close_on_exec(posix_kernel *kernel) {
    if (!kernel) return;
    posix_kernel_aio_clear(kernel);
    /* POSIX queue descriptors always close across successful exec. */
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) (void)posix_kernel_mq_close(kernel, (int)i);
    for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++)
        if (kernel->fds[fd].ofd && kernel->fds[fd].cloexec)
            (void)posix_kernel_close(kernel, fd);
}

/* --- I/O --- */

int posix_kernel_read(posix_kernel *kernel, int fd, void *buf, int count) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    if (!buf || count < 0) return -POSIX_EINVAL;
    if (count == 0) return 0;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (wait->active && wait_fd_interested(wait, fd) &&
        kernel->fds[fd].ofd != wait->fd_ofds[fd]) {
        posix_kernel_cancel_wait(kernel);
        return -POSIX_EBADF;
    }
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;

    switch (ofd->kind) {
    case POSIX_OFD_STREAM: {
        if (ofd->input_handle < 0) return -POSIX_EBADF;
        int n = ofd->terminal.input_length;
        if (!n) {
            if (ofd->terminal.eof) return 0;
            if (ofd->status->flags & POSIX_O_NONBLOCK) {
                posix_kernel_cancel_wait(kernel);
                return -POSIX_EAGAIN;
            }
            if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
            int wait_status = posix_kernel_wait_read(kernel, fd);
            return wait_status == -POSIX_EAGAIN ? -POSIX_EAGAIN : wait_status;
        }
        if (n > count) n = count;
        memcpy(buf, ofd->terminal.input, (size_t)n);
        ofd->terminal.input_length -= n;
        memmove(ofd->terminal.input, ofd->terminal.input + n,
                (size_t)ofd->terminal.input_length);
        posix_kernel_cancel_wait(kernel);
        return n;
    }
    case POSIX_OFD_TERMINAL: {
        if (ofd->stream_mode && ofd->input_handle < 0) return -POSIX_EBADF;
        if (ofd->terminal.input_length == 0) {
            if (ofd->terminal.eof) return 0;
            if (ofd->status->flags & POSIX_O_NONBLOCK) {
                posix_kernel_cancel_wait(kernel);
                return -POSIX_EAGAIN;
            }
            if (!(ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) &&
                ofd->terminal.termios.cc[POSIX_TERMIOS_VMIN] == 0 &&
                ofd->terminal.termios.cc[POSIX_TERMIOS_VTIME] == 0)
                return 0;
            if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
            int wait_status = terminal_wait_with_timeout(kernel, fd,
                ofd->terminal.termios.cc[POSIX_TERMIOS_VTIME], count);
            if (wait_status != -POSIX_EAGAIN) return wait_status;
            if (!(ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) &&
                posix_kernel_thread(kernel)->wait.has_deadline && kernel->clock_now &&
                kernel->clock_now(kernel->clock_data) >= posix_kernel_thread(kernel)->wait.deadline_ns) {
                posix_kernel_cancel_wait(kernel);
                return 0;
            }
            return -POSIX_EAGAIN;
        }
        int available = ofd->terminal.input_length;
        if (ofd->terminal.termios.lflag & POSIX_TERMIOS_LFLAG_ICANON) {
            available = 0;
            while (available < ofd->terminal.input_length &&
                   ofd->terminal.input[available] != '\n') available++;
            if (available < ofd->terminal.input_length) available++;
            else if (!ofd->terminal.eof) {
                if (ofd->status->flags & POSIX_O_NONBLOCK) {
                    posix_kernel_cancel_wait(kernel);
                    return -POSIX_EAGAIN;
                }
                if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
                int wait_status = posix_kernel_wait_read(kernel, fd);
                return wait_status == -POSIX_EAGAIN ? -POSIX_EAGAIN : wait_status;
            }
        } else {
            uint8_t vmin = ofd->terminal.termios.cc[POSIX_TERMIOS_VMIN];
            uint8_t vtime = ofd->terminal.termios.cc[POSIX_TERMIOS_VTIME];
            int minimum = vmin < count ? vmin : count;
            if (minimum > 0 && available < minimum && !ofd->terminal.eof &&
                !(ofd->status->flags & POSIX_O_NONBLOCK)) {
                if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
                int wait_status = terminal_wait_with_timeout(kernel, fd, vtime, count);
                if (wait_status != -POSIX_EAGAIN) return wait_status;
                if (posix_kernel_thread(kernel)->wait.has_deadline && kernel->clock_now &&
                    kernel->clock_now(kernel->clock_data) >= posix_kernel_thread(kernel)->wait.deadline_ns) {
                    posix_kernel_cancel_wait(kernel);
                    /* A VMIN/VTIME read returns bytes received before the
                     * timer expired, even when fewer than VMIN arrived. */
                } else {
                    return -POSIX_EAGAIN;
                }
            }
        }
        int n = count < available ? count : available;
        memcpy(buf, ofd->terminal.input, n);
        ofd->terminal.input_length -= n;
        if (ofd->terminal.input_length > 0)
            memmove(ofd->terminal.input, ofd->terminal.input + n,
                    ofd->terminal.input_length);
        posix_kernel_cancel_wait(kernel);
        return n;
    }
    case POSIX_OFD_PIPE_READ: {
        posix_pipe *p = ofd->pipe;
        if (p->length == 0) {
            if (p->writers == 0) return 0;
            if (ofd->status->flags & POSIX_O_NONBLOCK) {
                posix_kernel_cancel_wait(kernel);
                return -POSIX_EAGAIN;
            }
            if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
            int wait_status = posix_kernel_wait_read(kernel, fd);
            return wait_status == -POSIX_EAGAIN ? -POSIX_EAGAIN : wait_status;
        }
        int n = count < p->length ? count : p->length;
        memcpy(buf, p->buffer, n);
        p->length -= n;
        if (p->length > 0)
            memmove(p->buffer, p->buffer + n, p->length);
        posix_kernel_cancel_wait(kernel);
        return n;
    }
    case POSIX_OFD_REGULAR: {
        if (!ofd->regular.readable) return -POSIX_EBADF;
        if (ofd->regular.offset >= ofd->regular.file->data_capacity) return 0;
        size_t available = ofd->regular.file->data_capacity - (size_t)ofd->regular.offset;
        int n = available < (size_t)count ? (int)available : count;
        file_copy_views(ofd->regular.file, ofd->regular.offset, (size_t)n, 1);
        memcpy(buf, ofd->regular.file->data + (size_t)ofd->regular.offset, (size_t)n);
        ofd->regular.offset += (size_t)n;
        return n;
    }
    case POSIX_OFD_PIPE_WRITE:
        return -POSIX_EBADF;
    case POSIX_OFD_NULL:
        return ofd->null_device.readable ? 0 : -POSIX_EBADF;
    case POSIX_OFD_DIRECTORY:
        return -POSIX_EISDIR;
    }
    return -POSIX_EINVAL;
}

int posix_kernel_file_read_at(posix_kernel *kernel, int fd, uint64_t offset,
                              void *buf, size_t count) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || (!buf && count != 0))
        return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.readable)
        return -POSIX_EBADF;
    if (count > INT_MAX) return -POSIX_EINVAL;
    if (offset > ofd->regular.file->data_capacity ||
        count > ofd->regular.file->data_capacity - offset)
        return -POSIX_EINVAL;
    file_copy_views(ofd->regular.file, offset, count, 1);
    if (count) memcpy(buf, ofd->regular.file->data + (size_t)offset, count);
    return (int)count;
}

int posix_kernel_pread(posix_kernel *kernel, int fd, void *buffer,
                       size_t count, int64_t offset) {
    if (!kernel || (!buffer && count) || count > INT_MAX || offset < 0)
        return -POSIX_EINVAL;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind == POSIX_OFD_DIRECTORY) return -POSIX_EISDIR;
    if (ofd->kind != POSIX_OFD_REGULAR) return -POSIX_ESPIPE;
    if (!ofd->regular.readable) return -POSIX_EBADF;
    if ((uint64_t)offset >= ofd->regular.file->data_capacity) return 0;
    size_t available = ofd->regular.file->data_capacity - (size_t)offset;
    if (count > available) count = available;
    file_copy_views(ofd->regular.file, (uint64_t)offset, count, 1);
    if (count) memcpy(buffer, ofd->regular.file->data + (size_t)offset, count);
    return (int)count;
}

int posix_kernel_pwrite(posix_kernel *kernel, int fd, const void *buffer,
                        size_t count, int64_t offset) {
    if (!kernel || (!buffer && count) || count > INT_MAX || offset < 0)
        return -POSIX_EINVAL;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind != POSIX_OFD_REGULAR) return -POSIX_ESPIPE;
    if (!ofd->regular.writable) return -POSIX_EBADF;
    if (!count) return 0;
    if ((uint64_t)offset > INT64_MAX - count || count > WASTE_FILE_MAX_BYTES ||
        (uint64_t)offset > WASTE_FILE_MAX_BYTES - count)
        return -POSIX_EFBIG;
    /* The explicit position is independent of both the shared cursor and
     * O_APPEND. The kernel owns publication, including zero-filled gaps. */
    return posix_kernel_file_write_object(kernel, ofd->regular.file,
                                         (uint64_t)offset, buffer, count);
}

int posix_kernel_file_size(posix_kernel *kernel, int fd, uint64_t *size_out) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || !size_out) return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.readable)
        return -POSIX_EBADF;
    *size_out = ofd->regular.file->data_capacity;
    return 0;
}

int posix_kernel_file_identity(posix_kernel *kernel, int fd,
                               uint64_t *object_id_out,
                               int *writable_out) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || !object_id_out || !writable_out)
        return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd || ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.readable)
        return -POSIX_EBADF;
    *object_id_out = ofd->regular.file->inode;
    *writable_out = ofd->regular.writable != 0;
    return 0;
}

int posix_kernel_fsync(posix_kernel *kernel, int fd) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd)
        return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind != POSIX_OFD_REGULAR && ofd->kind != POSIX_OFD_DIRECTORY)
        return -POSIX_EINVAL;
    /* Writes and namespace updates commit synchronously to this in-memory
     * mount. A future persistent mount must provide its own flush operation. */
    return 0;
}

int posix_kernel_ftruncate(posix_kernel *kernel, int fd, uint64_t size) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || size > INT64_MAX)
        return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.writable)
        return -POSIX_EBADF;
    uint64_t old_size = ofd->regular.file->data_capacity;
    uint64_t limit = kernel->fsize_cur > old_size ? kernel->fsize_cur : old_size;
    if (size > limit) {
        (void)posix_kernel_signal_raise(kernel, POSIX_SIGXFSZ);
        return -POSIX_EFBIG;
    }
    if (size > WASTE_FILE_MAX_BYTES) return -POSIX_EFBIG;
    if ((size_t)size == ofd->regular.file->data_capacity) return 0;
    if (!file_object_resize(ofd->regular.file, (size_t)size)) return -POSIX_ENOMEM;
    ofd->regular.file->metadata.size = (int64_t)size;
    metadata_set_now(kernel, &ofd->regular.file->metadata);
    return 0;
}

int posix_kernel_fallocate(posix_kernel *kernel, int fd, int64_t offset, int64_t length) {
    if (!kernel || offset < 0 || length <= 0) return -POSIX_EINVAL;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind != POSIX_OFD_REGULAR) return -POSIX_ESPIPE;
    if (!ofd->regular.writable) return -POSIX_EBADF;
    if (offset > INT64_MAX - length) return -POSIX_EFBIG;
    uint64_t end = (uint64_t)offset + (uint64_t)length;
    uint64_t old_size = ofd->regular.file->data_capacity;
    uint64_t limit = kernel->fsize_cur > old_size ? kernel->fsize_cur : old_size;
    if (end > limit) {
        (void)posix_kernel_signal_raise(kernel, POSIX_SIGXFSZ);
        return -POSIX_EFBIG;
    }
    if (end > WASTE_FILE_MAX_BYTES) return -POSIX_EFBIG;
    if (end <= ofd->regular.file->data_capacity) return 0;
    if (!file_object_resize(ofd->regular.file, (size_t)end)) return -POSIX_ENOSPC;
    ofd->regular.file->metadata.size = (int64_t)end;
    metadata_set_now(kernel, &ofd->regular.file->metadata);
    return 0;
}

int posix_kernel_fadvise(posix_kernel *kernel, int fd, int64_t offset, int64_t length, int advice) {
    if (!kernel || offset < 0 || length < 0 || advice < 0 || advice > 5) return -POSIX_EINVAL;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    if (kernel->fds[fd].ofd->kind != POSIX_OFD_REGULAR) return -POSIX_ESPIPE;
    /* The mount is entirely resident and has no read-ahead or eviction policy.
     * POSIX advice may be ignored; validation still uses the real descriptor. */
    return 0;
}

int posix_kernel_file_retain(posix_kernel *kernel, int fd,
                             posix_file_object **object_out,
                             int *writable_out) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || !object_out || !writable_out)
        return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd || ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.readable)
        return -POSIX_EBADF;
    posix_file_object_retain(ofd->regular.file);
    *object_out = ofd->regular.file;
    *writable_out = ofd->regular.writable != 0;
    return 0;
}

int posix_kernel_file_write_object(posix_kernel *kernel,
                                   posix_file_object *object,
                                   uint64_t offset, const void *buf,
                                   size_t count) {
    uint64_t end;
    if (!kernel || !object || (!buf && count != 0) || count > INT_MAX)
        return -POSIX_EINVAL;
    if (!count) return 0;
    if (offset > UINT64_MAX - count) return -POSIX_EINVAL;
    end = offset + count;
    uint64_t old_size = object->data_capacity;
    uint64_t limit = kernel->fsize_cur > old_size ? kernel->fsize_cur : old_size;
    if (end > limit) {
        (void)posix_kernel_signal_raise(kernel, POSIX_SIGXFSZ);
        if (offset >= limit) return -POSIX_EFBIG;
        count = (size_t)(limit - offset);
        end = offset + count;
    }
    if (end > WASTE_FILE_MAX_BYTES) return -POSIX_EFBIG;
    if (end > object->data_capacity) {
        if (!file_object_resize(object, (size_t)end)) return -POSIX_ENOMEM;
    }
    object->metadata.size = (int64_t)object->data_capacity;
    if (count) {
        memcpy(object->data + (size_t)offset, buf, count);
        file_copy_views(object, offset, count, 0);
        metadata_set_now(kernel, &object->metadata);
    }
    return (int)count;
}

int posix_kernel_file_write_at(posix_kernel *kernel, int fd, uint64_t offset,
                               const void *buf, size_t count) {
    posix_ofd *ofd;
    if (!kernel || !fd_valid(fd) || (!buf && count != 0) || count > INT_MAX)
        return -POSIX_EINVAL;
    ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;
    if (ofd->kind != POSIX_OFD_REGULAR || !ofd->regular.writable)
        return -POSIX_EBADF;
    int result = posix_kernel_file_write_object(
        kernel, ofd->regular.file, offset, buf, count);
    return result;
}

int posix_kernel_write(posix_kernel *kernel, int fd,
                       const void *buf, int count) {
    if (!kernel || !fd_valid(fd)) return -POSIX_EINVAL;
    if (!buf || count < 0) return -POSIX_EINVAL;
    if (count == 0) return 0;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (!ofd) return -POSIX_EBADF;

    switch (ofd->kind) {
    case POSIX_OFD_STREAM:
        return ofd->output_handle >= 0 ? count : -POSIX_EBADF;
    case POSIX_OFD_NULL:
        return ofd->null_device.writable ? count : -POSIX_EBADF;
    case POSIX_OFD_TERMINAL:
        if (ofd->stream_mode && ofd->output_handle < 0) return -POSIX_EBADF;
        /* Terminal output always succeeds (browser consumes it). */
        return count;
    case POSIX_OFD_PIPE_WRITE: {
        posix_pipe *p = ofd->pipe;
        if (p->readers == 0) return -POSIX_EPIPE;
        int avail = p->capacity - p->length;
        /* A nonblocking write that fits in one pipe buffer must either fit
         * completely or leave the buffer untouched. Larger writes may be short. */
        if (avail == 0 || ((ofd->status->flags & POSIX_O_NONBLOCK) &&
                          count <= p->capacity && count > avail)) {
            if (ofd->status->flags & POSIX_O_NONBLOCK) {
                posix_kernel_cancel_wait(kernel);
                return -POSIX_EAGAIN;
            }
            if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
            posix_fd_set writers, errors;
            posix_fd_zero(&writers);
            posix_fd_zero(&errors);
            posix_fd_set_bit(fd, &writers);
            posix_fd_set_bit(fd, &errors);
            (void)posix_kernel_select(kernel, fd + 1, NULL, &writers, &errors, NULL);
            return -POSIX_EAGAIN;
        }
        int n = count < avail ? count : avail;
        memcpy(p->buffer + p->length, buf, n);
        p->length += n;
        posix_kernel_cancel_wait(kernel);
        return n;
    }
    case POSIX_OFD_PIPE_READ:
        return -POSIX_EBADF;
    case POSIX_OFD_DIRECTORY:
        return -POSIX_EISDIR;
    case POSIX_OFD_REGULAR: {
        if (!ofd->regular.writable) return -POSIX_EBADF;
        uint64_t offset = (ofd->status->flags & POSIX_O_APPEND) ? ofd->regular.file->data_capacity :
            ofd->regular.offset;
        if (offset > INT64_MAX - (uint64_t)count ||
            (uint64_t)count > WASTE_FILE_MAX_BYTES || offset > WASTE_FILE_MAX_BYTES - (uint64_t)count)
            return -POSIX_EFBIG;
        int written = posix_kernel_file_write_object(kernel, ofd->regular.file,
                                                       offset, buf, (size_t)count);
        if (written > 0) ofd->regular.offset = offset + (uint64_t)written;
        return written;
    }
    }
    return -POSIX_EINVAL;
}

/* --- Select/pselect --- */

static int kernel_select_core(posix_kernel *kernel, int nfds,
                              posix_fd_set *readfds, posix_fd_set *writefds,
                              posix_fd_set *exceptfds, int is_zero_timeout,
                              int has_deadline, uint64_t deadline_ns,
                              const posix_sigset *temporary_mask) {
    if (!kernel) return -POSIX_EINVAL;
    route_terminal_signals(kernel);
    if (posix_nfds_validate(nfds) != 0) {
        posix_kernel_cancel_wait(kernel);
        return -POSIX_EINVAL;
    }
    int had_wait = posix_kernel_thread(kernel)->wait.active;

    if (had_wait && wait_fd_identity_changed(kernel,
                                             &posix_kernel_thread(kernel)->wait)) {
        posix_kernel_cancel_wait(kernel);
        if (readfds) posix_fd_zero(readfds);
        if (writefds) posix_fd_zero(writefds);
        if (exceptfds) posix_fd_zero(exceptfds);
        return -POSIX_EBADF;
    }

    /* pselect installs its mask before the readiness/pending-signal check. */
    if (!had_wait && temporary_mask) {
        posix_kernel_thread(kernel)->wait.saved_mask = posix_kernel_thread(kernel)->signal_mask;
        posix_kernel_thread(kernel)->wait.temporary_mask = *temporary_mask;
        normalize_signal_mask(&posix_kernel_thread(kernel)->wait.temporary_mask);
        posix_kernel_thread(kernel)->wait.has_signal_mask = 1;
        posix_kernel_thread(kernel)->signal_mask = posix_kernel_thread(kernel)->wait.temporary_mask;
    }

    discard_ready_default_notifications(kernel);

    /* Fds beyond the kernel table cannot be open. */
    int scan_max = nfds < POSIX_KERNEL_FD_MAX ? nfds : POSIX_KERNEL_FD_MAX;
    for (int fd = scan_max; fd < nfds; fd++) {
        if ((readfds && posix_fd_isset(fd, readfds)) ||
            (writefds && posix_fd_isset(fd, writefds)) ||
            (exceptfds && posix_fd_isset(fd, exceptfds))) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EBADF;
        }
    }

    if (posix_kernel_thread(kernel)->wait.active) {
        int wait_status = posix_kernel_wait_poll(kernel);
        if (wait_status == POSIX_WAIT_SIGNAL) {
            int signal = first_unmasked_pending(kernel);
            if (signal) {
                claim_interrupted_signal(kernel, signal);
            }
            posix_kernel_cancel_wait(kernel);
            if (readfds) posix_fd_zero(readfds);
            if (writefds) posix_fd_zero(writefds);
            if (exceptfds) posix_fd_zero(exceptfds);
            return -POSIX_EINTR;
        }
        if (wait_status == POSIX_WAIT_TIMEOUT) {
            posix_kernel_cancel_wait(kernel);
            if (readfds) posix_fd_zero(readfds);
            if (writefds) posix_fd_zero(writefds);
            if (exceptfds) posix_fd_zero(exceptfds);
            return 0;
        }
        /* A readiness transition is checked again below so output sets are
           built from the current guest interests, not the copied record. */
    }

    if (first_unmasked_pending(kernel)) {
        int signal = first_unmasked_pending(kernel);
        claim_interrupted_signal(kernel, signal);
        if (readfds) posix_fd_zero(readfds);
        if (writefds) posix_fd_zero(writefds);
        if (exceptfds) posix_fd_zero(exceptfds);
        return -POSIX_EINTR;
    }

    posix_fd_set out_read, out_write, out_except;
    posix_fd_zero(&out_read);
    posix_fd_zero(&out_write);
    posix_fd_zero(&out_except);
    int count = 0;

    for (int fd = 0; fd < scan_max; fd++) {
        int want_read = readfds && posix_fd_isset(fd, readfds);
        int want_write = writefds && posix_fd_isset(fd, writefds);
        int want_except = exceptfds && posix_fd_isset(fd, exceptfds);
        if (!want_read && !want_write && !want_except) continue;

        int readiness = posix_kernel_query_readiness(kernel, fd);
        if (readiness < 0) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EBADF;
        }

        if (want_read && (readiness & (POSIX_POLL_IN | POSIX_POLL_HUP))) {
            posix_fd_set_bit(fd, &out_read);
            count++;
        }
        if (want_write && (readiness & POSIX_POLL_OUT)) {
            posix_fd_set_bit(fd, &out_write);
            count++;
        }
        if (want_except && (readiness & POSIX_POLL_ERR)) {
            posix_fd_set_bit(fd, &out_except);
            count++;
        }
    }

    if (count > 0) {
        posix_kernel_cancel_wait(kernel);
        if (readfds) *readfds = out_read;
        if (writefds) *writefds = out_write;
        if (exceptfds) *exceptfds = out_except;
        return count;
    }

    /* Nothing ready. */
    if (is_zero_timeout) {
        posix_kernel_cancel_wait(kernel);
        if (readfds) posix_fd_zero(readfds);
        if (writefds) posix_fd_zero(writefds);
        if (exceptfds) posix_fd_zero(exceptfds);
        return 0;
    }

    /* Preserve only copied interests and a deadline.  The executor turns this
       result into EXEC_YIELD; a later invocation polls the same record. */
    if (posix_kernel_thread(kernel)->wait.active) {
        has_deadline = posix_kernel_thread(kernel)->wait.has_deadline;
        deadline_ns = posix_kernel_thread(kernel)->wait.deadline_ns;
    }
    posix_kernel_thread(kernel)->wait.active = 1;
    if (!had_wait) {
        posix_kernel_thread(kernel)->wait.generation++;
        if (posix_kernel_thread(kernel)->wait.generation == 0) posix_kernel_thread(kernel)->wait.generation = 1;
        posix_kernel_thread(kernel)->wait.nfds = nfds;
        posix_kernel_thread(kernel)->wait.read_minimum = 0;
        if (readfds) posix_kernel_thread(kernel)->wait.readfds = *readfds;
        else posix_fd_zero(&posix_kernel_thread(kernel)->wait.readfds);
        if (writefds) posix_kernel_thread(kernel)->wait.writefds = *writefds;
        else posix_fd_zero(&posix_kernel_thread(kernel)->wait.writefds);
        if (exceptfds) posix_kernel_thread(kernel)->wait.exceptfds = *exceptfds;
        else posix_fd_zero(&posix_kernel_thread(kernel)->wait.exceptfds);
        int snapshot = wait_snapshot_ofds(kernel, &posix_kernel_thread(kernel)->wait);
        if (snapshot) {
            posix_kernel_cancel_wait(kernel);
            return snapshot;
        }
    }
    posix_kernel_thread(kernel)->wait.has_deadline = has_deadline;
    posix_kernel_thread(kernel)->wait.deadline_ns = deadline_ns;
    if (!posix_kernel_thread(kernel)->wait.has_signal_mask && temporary_mask) {
        posix_kernel_thread(kernel)->wait.saved_mask = posix_kernel_thread(kernel)->signal_mask;
        posix_kernel_thread(kernel)->wait.temporary_mask = *temporary_mask;
        normalize_signal_mask(&posix_kernel_thread(kernel)->wait.temporary_mask);
        posix_kernel_thread(kernel)->wait.has_signal_mask = 1;
        posix_kernel_thread(kernel)->signal_mask = posix_kernel_thread(kernel)->wait.temporary_mask;
    }
    return -POSIX_EAGAIN;
}

static uint64_t timeout_ns(int64_t seconds, int32_t fraction,
                           uint64_t fraction_scale) {
    uint64_t scale = UINT64_C(1000000000);
    uint64_t sec = (uint64_t)seconds;
    if (sec > UINT64_MAX / scale) return UINT64_MAX;
    uint64_t result = sec * scale;
    uint64_t part = (uint64_t)fraction * fraction_scale;
    if (UINT64_MAX - result < part) return UINT64_MAX;
    return result + part;
}

static uint64_t deadline_from(posix_kernel *kernel, uint64_t duration) {
    if (!kernel->clock_now) return 0;
    uint64_t now = kernel->clock_now(kernel->clock_data);
    if (UINT64_MAX - now < duration) return UINT64_MAX;
    return now + duration;
}

int posix_kernel_select(posix_kernel *kernel, int nfds,
                        posix_fd_set *readfds, posix_fd_set *writefds,
                        posix_fd_set *exceptfds, const posix_timeval *timeout) {
    int is_zero = 0, has_deadline = 0;
    uint64_t deadline = 0;
    if (timeout) {
        if (posix_timeval_validate(timeout) != 0) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EINVAL;
        }
        is_zero = (timeout->tv_sec == 0 && timeout->tv_usec == 0);
        if (!is_zero && kernel && kernel->clock_now) {
            has_deadline = 1;
            deadline = deadline_from(kernel,
                                     timeout_ns(timeout->tv_sec,
                                                timeout->tv_usec, 1000));
        }
    }
    return kernel_select_core(kernel, nfds, readfds, writefds, exceptfds,
                              is_zero, has_deadline, deadline, NULL);
}

int posix_kernel_pselect(posix_kernel *kernel, int nfds,
                         posix_fd_set *readfds, posix_fd_set *writefds,
                         posix_fd_set *exceptfds,
                         const posix_timespec *timeout,
                         const posix_sigset *sigmask) {
    int is_zero = 0, has_deadline = 0;
    uint64_t deadline = 0;
    if (timeout) {
        if (posix_timespec_validate(timeout) != 0) {
            posix_kernel_cancel_wait(kernel);
            return -POSIX_EINVAL;
        }
        is_zero = (timeout->tv_sec == 0 && timeout->tv_nsec == 0);
        if (!is_zero && kernel && kernel->clock_now) {
            has_deadline = 1;
            deadline = deadline_from(kernel,
                                     timeout_ns(timeout->tv_sec,
                                                timeout->tv_nsec, 1));
        }
    }
    return kernel_select_core(kernel, nfds, readfds, writefds, exceptfds,
                              is_zero, has_deadline, deadline, sigmask);
}

/* System V queues belong to a bounded sandbox IPC namespace shared by fork
 * and exec. Queue IDs never recycle; a removed queue remains alive only for
 * existing waiters, which must observe EIDRM rather than a replacement. */
static posix_message_namespace *message_namespace_create(void) {
    posix_message_namespace *space = calloc(1, sizeof(*space));
    if (space) { space->refs = 1; space->next_id = 1; }
    return space;
}
static void message_queue_release(posix_message_queue *queue) {
    if (!queue || --queue->refs) return;
    while (queue->head) {
        posix_message *next = queue->head->next;
        free(queue->head); queue->head = next;
    }
    free(queue);
}
static void message_namespace_release(posix_message_namespace *space) {
    if (!space || --space->refs) return;
    for (unsigned i = 0; i < WASTE_MESSAGE_QUEUE_MAX; i++)
        message_queue_release(space->queues[i]);
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++)
        mqueue_queue_release(space->named[i]);
    free(space);
}
static posix_message_queue *message_find(const posix_kernel *kernel, int id) {
    if (!kernel || !kernel->messages || id <= 0) return NULL;
    for (unsigned i = 0; i < WASTE_MESSAGE_QUEUE_MAX; i++) {
        posix_message_queue *queue = kernel->messages->queues[i];
        if (queue && queue->id == id) return queue;
    }
    return NULL;
}
static int message_access(const posix_kernel *kernel, const posix_message_queue *queue, unsigned wanted) {
    if (!kernel->uid) return 1;
    unsigned mode = queue->info.mode;
    mode >>= kernel->uid == queue->info.uid ? 6 : kernel_group_member(kernel, queue->info.gid) ? 3 : 0;
    return (mode & wanted) == wanted;
}
static int message_owner(const posix_kernel *kernel, const posix_message_queue *queue) {
    return !kernel->uid || kernel->uid == queue->info.uid || kernel->uid == queue->info.cuid;
}
int posix_kernel_msgget(posix_kernel *kernel, int32_t key, int flags) {
    if (!kernel || !kernel->messages || (flags & ~(0777 | WASTE_IPC_CREAT | WASTE_IPC_EXCL)))
        return -POSIX_EINVAL;
    posix_message_namespace *space = kernel->messages;
    unsigned slot = WASTE_MESSAGE_QUEUE_MAX;
    for (unsigned i = 0; i < WASTE_MESSAGE_QUEUE_MAX; i++) {
        posix_message_queue *queue = space->queues[i];
        if (!queue) { if (slot == WASTE_MESSAGE_QUEUE_MAX) slot = i; continue; }
        if (!key || queue->info.key != key) continue;
        if ((flags & (WASTE_IPC_CREAT | WASTE_IPC_EXCL)) == (WASTE_IPC_CREAT | WASTE_IPC_EXCL))
            return -POSIX_EEXIST;
        unsigned wanted = ((unsigned)flags | (unsigned)flags >> 3 | (unsigned)flags >> 6) & 7;
        return message_access(kernel, queue, wanted) ? queue->id : -POSIX_EACCES;
    }
    if (key && !(flags & WASTE_IPC_CREAT)) return -POSIX_ENOENT;
    if (slot == WASTE_MESSAGE_QUEUE_MAX || space->next_id > INT_MAX) return -POSIX_ENOSPC;
    posix_message_queue *queue = calloc(1, sizeof(*queue));
    if (!queue) return -POSIX_ENOMEM;
    queue->refs = 1;
    queue->id = (int)space->next_id++;
    queue->info = (posix_message_info){.key = key, .uid = kernel->uid, .gid = kernel->gid,
        .cuid = kernel->uid, .cgid = kernel->gid, .mode = flags & 0777,
        .capacity = WASTE_MESSAGE_QUEUE_BYTES,
        .changed_at = posix_kernel_realtime_now(kernel) / UINT64_C(1000000000)};
    space->queues[slot] = queue;
    return queue->id;
}
int posix_kernel_msgctl(posix_kernel *kernel, int id, int command, posix_message_info *info) {
    posix_message_queue *queue = message_find(kernel, id);
    if (!queue) return -POSIX_EINVAL;
    if (command == WASTE_IPC_STAT) {
        if (!info) return -POSIX_EFAULT;
        if (!message_access(kernel, queue, 4)) return -POSIX_EACCES;
        *info = queue->info; return 0;
    }
    if (command != WASTE_IPC_SET && command != WASTE_IPC_RMID) return -POSIX_EINVAL;
    if (!message_owner(kernel, queue)) return -POSIX_EPERM;
    if (command == WASTE_IPC_SET) {
        if (!info) return -POSIX_EFAULT;
        if (info->uid == UINT32_MAX || info->gid == UINT32_MAX ||
            info->capacity > WASTE_MESSAGE_QUEUE_BYTES_MAX) return -POSIX_EINVAL;
        if (kernel->uid && info->capacity > WASTE_MESSAGE_QUEUE_BYTES) return -POSIX_EPERM;
        queue->info.uid = info->uid; queue->info.gid = info->gid;
        queue->info.mode = info->mode & 0777;
        queue->info.capacity = info->capacity;
        queue->info.changed_at = posix_kernel_realtime_now(kernel) / UINT64_C(1000000000);
        return 0;
    }
    for (unsigned i = 0; i < WASTE_MESSAGE_QUEUE_MAX; i++) {
        if (kernel->messages->queues[i] != queue) continue;
        kernel->messages->queues[i] = NULL;
        queue->removed = 1;
        message_queue_release(queue);
        return 0;
    }
    return -POSIX_EINVAL;
}
static posix_message *message_select(const posix_message_queue *queue, int32_t selector) {
    posix_message *selected = NULL;
    uint32_t limit = selector < 0 ? (uint32_t)(-(int64_t)selector) : 0;
    for (posix_message *message = queue->head; message; message = message->next) {
        if (!selector || (selector > 0 && message->type == selector)) return message;
        if (selector < 0 && (uint32_t)message->type <= limit &&
            (!selected || message->type < selected->type)) selected = message;
    }
    return selected;
}
static int message_room(const posix_message_queue *queue, uint32_t length) {
    return queue->info.count < WASTE_MESSAGE_COUNT_MAX &&
        queue->info.count < queue->info.capacity &&
        queue->info.bytes <= queue->info.capacity && length <= queue->info.capacity - queue->info.bytes;
}
static int message_wait_ready(posix_kernel *kernel, const posix_wait_record *wait) {
    const posix_message_queue *queue = wait->message_queue;
    if (queue->removed || !message_access(kernel, queue, wait->message_operation == WASTE_MESSAGE_SEND ? 2 : 4)) return 1;
    return wait->message_operation == WASTE_MESSAGE_SEND ?
        message_room(queue, wait->message_pending->length) : message_select(queue, wait->message_selector) != NULL;
}
static posix_message_queue *message_for_call(posix_kernel *kernel, int id, int operation, int *error) {
    if (!kernel) { *error = -POSIX_EINVAL; return NULL; }
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_message_queue *queue = wait->active ? wait->message_queue : message_find(kernel, id);
    if (wait->active && (!queue || queue->id != id || wait->message_operation != operation)) {
        *error = -POSIX_EBUSY; return NULL;
    }
    if (queue && queue->removed) {
        posix_kernel_cancel_wait(kernel); *error = -POSIX_EIDRM; return NULL;
    }
    if (!queue) { *error = -POSIX_EINVAL; return NULL; }
    if (!message_access(kernel, queue, operation == WASTE_MESSAGE_SEND ? 2 : 4)) {
        posix_kernel_cancel_wait(kernel); *error = -POSIX_EACCES; return NULL;
    }
    return queue;
}
static int message_wait(posix_kernel *kernel, posix_message_queue *queue, int operation,
        int32_t selector, posix_message *pending) {
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (wait->active) return -POSIX_EAGAIN;
    if (queue->refs == UINT32_MAX) return -POSIX_EOVERFLOW;
    queue->refs++;
    wait->message_queue = queue; wait->message_pending = pending;
    wait->message_operation = operation; wait->message_selector = selector;
    posix_fd_zero(&wait->readfds); posix_fd_zero(&wait->writefds); posix_fd_zero(&wait->exceptfds);
    wait->nfds = 0; wait->has_deadline = wait->has_signal_mask = 0;
    wait->generation++; if (!wait->generation) wait->generation = 1;
    wait->active = 1;
    return -POSIX_EAGAIN;
}
int posix_kernel_msgsnd(posix_kernel *kernel, int id, const uint8_t *data, uint32_t length,
                       int32_t type, int flags) {
    if ((flags & ~WASTE_IPC_NOWAIT) || length > WASTE_MESSAGE_MAX_BYTES || type <= 0) return -POSIX_EINVAL;
    int error = 0;
    posix_message_queue *queue = message_for_call(kernel, id, WASTE_MESSAGE_SEND, &error);
    if (!queue) return error;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_message *pending = wait->message_pending;
    if (pending) { length = pending->length; type = pending->type; }
    else if (length && !data) return -POSIX_EFAULT;
    if (!message_room(queue, length)) {
        if (flags & WASTE_IPC_NOWAIT) { posix_kernel_cancel_wait(kernel); return -POSIX_EAGAIN; }
        if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
    }
    if (!pending) {
        pending = malloc(sizeof(*pending) + length);
        if (!pending) return -POSIX_ENOMEM;
        pending->next = NULL; pending->length = length; pending->type = type;
        if (length) memcpy(pending->data, data, length);
    }
    if (!message_room(queue, length)) {
        error = message_wait(kernel, queue, WASTE_MESSAGE_SEND, 0, pending);
        if (!wait->active) free(pending);
        return error;
    }
    wait->message_pending = NULL;
    posix_kernel_cancel_wait(kernel);
    if (queue->tail) queue->tail->next = pending;
    else queue->head = pending;
    queue->tail = pending;
    queue->info.count++; queue->info.bytes += length;
    queue->info.lspid = kernel->lock_owner->pid;
    queue->info.sent_at = posix_kernel_realtime_now(kernel) / UINT64_C(1000000000);
    return 0;
}
int posix_kernel_msgrcv_peek(posix_kernel *kernel, int id, uint32_t capacity, int32_t selector, int flags) {
    if (flags & ~(WASTE_IPC_NOWAIT | WASTE_MSG_NOERROR)) return -POSIX_EINVAL;
    int error = 0;
    posix_message_queue *queue = message_for_call(kernel, id, WASTE_MESSAGE_RECEIVE, &error);
    if (!queue) return error;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (wait->active) selector = wait->message_selector;
    posix_message *message = message_select(queue, selector);
    if (message) {
        if (message->length > capacity && !(flags & WASTE_MSG_NOERROR)) {
            posix_kernel_cancel_wait(kernel); return -POSIX_E2BIG;
        }
        return (int)(message->length < capacity ? message->length : capacity);
    }
    if (flags & WASTE_IPC_NOWAIT) { posix_kernel_cancel_wait(kernel); return -POSIX_ENOMSG; }
    if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
    return message_wait(kernel, queue, WASTE_MESSAGE_RECEIVE, selector, NULL);
}
int posix_kernel_msgrcv(posix_kernel *kernel, int id, uint8_t *data, uint32_t capacity,
                       int32_t selector, int flags, int32_t *type) {
    int length = posix_kernel_msgrcv_peek(kernel, id, capacity, selector, flags);
    if (length < 0) return length;
    if (!type || (length && !data)) return -POSIX_EFAULT;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_message_queue *queue = wait->active ? wait->message_queue : message_find(kernel, id);
    if (wait->active) selector = wait->message_selector;
    posix_message *message = message_select(queue, selector), *previous = NULL;
    for (posix_message *scan = queue->head; scan != message; scan = scan->next) previous = scan;
    *type = message->type;
    if (length) memcpy(data, message->data, (size_t)length);
    if (previous) previous->next = message->next; else queue->head = message->next;
    if (queue->tail == message) queue->tail = previous;
    queue->info.count--; queue->info.bytes -= message->length;
    queue->info.lrpid = kernel->lock_owner->pid;
    queue->info.received_at = posix_kernel_realtime_now(kernel) / UINT64_C(1000000000);
    free(message);
    posix_kernel_cancel_wait(kernel);
    return length;
}

/* POSIX named queues share the sandbox namespace but have distinct semantics:
 * open descriptions, unlink lifetime, priority FIFO and absolute timed waits. */
/* AIO retains the actual description, with an endpoint interest for pipes.
 * Result records stay alive until aio_return and every enrolled wait retire. */
static void aio_drop_transfer(posix_aio_request *request) {
    if (request->ofd) {
        pipe_count_dec(request->ofd);
        ofd_release(request->ofd);
        request->ofd = NULL;
    }
    free(request->bytes); request->bytes = NULL;
}
static void aio_release(posix_aio_request *request) {
    if (!request || --request->refs) return;
    aio_drop_transfer(request);
    free(request);
}
void posix_kernel_aio_complete(posix_aio_request *request, int result) {
    if (!request || request->completed) return;
    aio_drop_transfer(request);
    request->result = result;
    request->completed = 1;
}
void posix_kernel_aio_clear(posix_kernel *kernel) {
    if (!kernel) return;
    for (unsigned i = 0; i < WASTE_AIO_MAX; i++) {
        posix_aio_request *request = kernel->aio_requests[i];
        kernel->aio_requests[i] = NULL;
        if (!request) continue;
        posix_kernel_aio_complete(request, -POSIX_ECANCELED);
        aio_release(request);
    }
}
static posix_aio_request *aio_find(posix_kernel *kernel, uint32_t key) {
    if (kernel && key) for (unsigned i = 0; i < WASTE_AIO_MAX; i++)
        if (kernel->aio_requests[i] && kernel->aio_requests[i]->key == key) return kernel->aio_requests[i];
    return NULL;
}
int posix_kernel_aio_submit(posix_kernel *kernel, uint32_t key, int operation, int fd,
        uint32_t buffer, uint32_t count, int64_t offset, const uint8_t *write_bytes) {
    if (!kernel || !key || (operation != WASTE_AIO_READ && operation != WASTE_AIO_WRITE && operation != WASTE_AIO_FSYNC) ||
        (operation != WASTE_AIO_FSYNC && count > WASTE_AIO_MAX_BYTES)) return -POSIX_EINVAL;
    if (aio_find(kernel, key)) return -POSIX_EBUSY;
    if (!fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_ofd *ofd = kernel->fds[fd].ofd;
    if (ofd->kind == POSIX_OFD_REGULAR && operation != WASTE_AIO_FSYNC && offset < 0) return -POSIX_EINVAL;
    int read = operation == WASTE_AIO_READ;
    if ((ofd->kind == POSIX_OFD_REGULAR && !(read ? ofd->regular.readable : ofd->regular.writable)) ||
        (ofd->kind == POSIX_OFD_NULL && !(read ? ofd->null_device.readable : ofd->null_device.writable)) ||
        (ofd->kind == POSIX_OFD_PIPE_READ && !read) || (ofd->kind == POSIX_OFD_PIPE_WRITE && read)) return -POSIX_EBADF;
    if (operation == WASTE_AIO_FSYNC && ofd->kind != POSIX_OFD_REGULAR) return -POSIX_EINVAL;
    if (ofd->kind != POSIX_OFD_REGULAR && ofd->kind != POSIX_OFD_PIPE_READ &&
        ofd->kind != POSIX_OFD_PIPE_WRITE && ofd->kind != POSIX_OFD_NULL) return -POSIX_EOPNOTSUPP;
    unsigned slot;
    for (slot = 0; slot < WASTE_AIO_MAX && kernel->aio_requests[slot]; slot++) {}
    if (slot == WASTE_AIO_MAX || kernel->aio_sequence == UINT64_MAX || ofd->ref_count == INT_MAX ||
        (ofd->kind == POSIX_OFD_PIPE_READ && ofd->pipe->readers == INT_MAX) ||
        (ofd->kind == POSIX_OFD_PIPE_WRITE && ofd->pipe->writers == INT_MAX)) return -POSIX_EAGAIN;
    if (count && operation == WASTE_AIO_WRITE && !write_bytes) return -POSIX_EFAULT;
    posix_aio_request *request = calloc(1, sizeof(*request));
    if (!request) return -POSIX_EAGAIN;
    if (count && operation != WASTE_AIO_FSYNC) {
        request->bytes = malloc(count);
        if (!request->bytes) { free(request); return -POSIX_EAGAIN; }
        if (operation == WASTE_AIO_WRITE) memcpy(request->bytes, write_bytes, count);
    }
    request->refs = 1; request->key = key; request->operation = operation;
    request->fd = fd; request->buffer = buffer; request->count = count; request->offset = offset;
    request->sequence = ++kernel->aio_sequence; request->ofd = ofd;
    ofd_retain(ofd);
    if (ofd->kind == POSIX_OFD_PIPE_READ) ofd->pipe->readers++;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) ofd->pipe->writers++;
    kernel->aio_requests[slot] = request;
    return 0;
}
int posix_kernel_aio_error(posix_kernel *kernel, uint32_t key) {
    posix_aio_request *request = aio_find(kernel, key);
    return !request ? -POSIX_EINVAL : !request->completed ? POSIX_EINPROGRESS : request->result < 0 ? -request->result : 0;
}
int posix_kernel_aio_return(posix_kernel *kernel, uint32_t key) {
    posix_aio_request *request = aio_find(kernel, key);
    if (!request || !request->completed) return -POSIX_EINVAL;
    int result = request->result;
    for (unsigned i = 0; i < WASTE_AIO_MAX; i++) if (kernel->aio_requests[i] == request) {
        kernel->aio_requests[i] = NULL; break;
    }
    aio_release(request);
    return result;
}
int posix_kernel_aio_cancel(posix_kernel *kernel, int fd, uint32_t key) {
    if (!kernel || !fd_valid(fd) || !kernel->fds[fd].ofd) return -POSIX_EBADF;
    posix_aio_request *selected = key ? aio_find(kernel, key) : NULL;
    if (key && (!selected || selected->fd != fd ||
        (!selected->completed && selected->ofd != kernel->fds[fd].ofd))) return -POSIX_EINVAL;
    int canceled = 0;
    for (unsigned i = 0; i < WASTE_AIO_MAX; i++) {
        posix_aio_request *request = kernel->aio_requests[i];
        if (!request || (key && request != selected) || request->completed || request->ofd != kernel->fds[fd].ofd) continue;
        posix_kernel_aio_complete(request, -POSIX_ECANCELED); canceled = 1;
    }
    return canceled ? WASTE_AIO_CANCELED : WASTE_AIO_ALLDONE;
}
posix_aio_request *posix_kernel_aio_next(posix_kernel *kernel, uint64_t *cursor) {
    posix_aio_request *selected = NULL;
    if (!kernel || !cursor) return NULL;
    for (unsigned i = 0; i < WASTE_AIO_MAX; i++) {
        posix_aio_request *request = kernel->aio_requests[i];
        if (request && !request->completed && request->sequence > *cursor &&
            (!selected || request->sequence < selected->sequence)) selected = request;
    }
    if (selected) *cursor = selected->sequence;
    return selected;
}
int posix_kernel_aio_ready(const posix_kernel *kernel, const posix_aio_request *request) {
    if (!kernel || !request || request->completed || !request->ofd) return -POSIX_EINVAL;
    posix_ofd *ofd = request->ofd;
    if (request->operation == WASTE_AIO_FSYNC) {
        for (unsigned i = 0; i < WASTE_AIO_MAX; i++) {
            const posix_aio_request *prior = kernel->aio_requests[i];
            if (prior && !prior->completed && prior->sequence < request->sequence && prior->operation == WASTE_AIO_WRITE &&
                prior->ofd->kind == POSIX_OFD_REGULAR && prior->ofd->regular.file == ofd->regular.file) return -POSIX_EINPROGRESS;
        }
        return 0;
    }
    if (!request->count) return 0;
    if (ofd->kind == POSIX_OFD_PIPE_READ && !ofd->pipe->length && ofd->pipe->writers)
        return (ofd->status->flags & POSIX_O_NONBLOCK) ? -POSIX_EAGAIN : -POSIX_EINPROGRESS;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) {
        if (!ofd->pipe->readers) return -POSIX_EPIPE;
        uint32_t space = (uint32_t)(ofd->pipe->capacity - ofd->pipe->length);
        if (!space || ((ofd->status->flags & POSIX_O_NONBLOCK) && request->count <= (uint32_t)ofd->pipe->capacity && request->count > space))
            return (ofd->status->flags & POSIX_O_NONBLOCK) ? -POSIX_EAGAIN : -POSIX_EINPROGRESS;
    }
    if (request->operation == WASTE_AIO_READ) {
        uint64_t available = ofd->kind == POSIX_OFD_REGULAR ?
            ((uint64_t)request->offset < ofd->regular.file->data_capacity ? ofd->regular.file->data_capacity - (uint64_t)request->offset : 0) :
            ofd->kind == POSIX_OFD_PIPE_READ ? (uint32_t)ofd->pipe->length : 0;
        return (int)(available < request->count ? available : request->count);
    }
    return 0;
}
int posix_kernel_aio_transfer(posix_kernel *kernel, posix_aio_request *request) {
    int ready = posix_kernel_aio_ready(kernel, request);
    if (ready < 0 || request->operation == WASTE_AIO_FSYNC || !request->count) return ready;
    posix_ofd *ofd = request->ofd;
    if (request->operation == WASTE_AIO_READ) {
        if (ofd->kind == POSIX_OFD_REGULAR) {
            file_copy_views(ofd->regular.file, (uint64_t)request->offset, (size_t)ready, 1);
            if (ready) memcpy(request->bytes, ofd->regular.file->data + (size_t)request->offset, (size_t)ready);
        } else if (ofd->kind == POSIX_OFD_PIPE_READ) {
            if (ready) memcpy(request->bytes, ofd->pipe->buffer, (size_t)ready);
            ofd->pipe->length -= ready;
            if (ofd->pipe->length) memmove(ofd->pipe->buffer, ofd->pipe->buffer + ready, (size_t)ofd->pipe->length);
        }
        return ready;
    }
    if (ofd->kind == POSIX_OFD_NULL) return (int)request->count;
    if (ofd->kind == POSIX_OFD_PIPE_WRITE) {
        uint32_t available = (uint32_t)(ofd->pipe->capacity - ofd->pipe->length);
        uint32_t count = request->count < available ? request->count : available;
        memcpy(ofd->pipe->buffer + ofd->pipe->length, request->bytes, count);
        ofd->pipe->length += (int)count;
        return (int)count;
    }
    uint64_t offset = (ofd->status->flags & POSIX_O_APPEND) ? ofd->regular.file->data_capacity : (uint64_t)request->offset;
    if (offset > (uint64_t)INT64_MAX - request->count || offset > WASTE_FILE_MAX_BYTES || request->count > WASTE_FILE_MAX_BYTES - offset) return -POSIX_EFBIG;
    return posix_kernel_file_write_object(kernel, ofd->regular.file, offset, request->bytes, request->count);
}
static int aio_wait_ready(const posix_wait_record *wait) {
    int complete = 0;
    for (uint32_t i = 0; i < wait->aio_count; i++) complete += wait->aio_requests[i]->completed != 0;
    return wait->aio_all ? complete == (int)wait->aio_count : complete != 0;
}
int posix_kernel_aio_suspend(posix_kernel *kernel, const uint32_t *keys, uint32_t count,
        const uint64_t *deadline, int all) {
    if (!kernel || count > WASTE_AIO_MAX || (count && !keys)) return -POSIX_EINVAL;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (wait->active && !wait->aio_count) return -POSIX_EBUSY;
    if (!wait->active) {
        posix_aio_request *selected[WASTE_AIO_MAX];
        uint32_t used = 0;
        for (uint32_t i = 0; i < count; i++) {
            if (!keys[i]) continue;
            posix_aio_request *request = aio_find(kernel, keys[i]);
            if (!request) return -POSIX_EINVAL;
            uint32_t j;
            for (j = 0; j < used && selected[j] != request; j++) {}
            if (j != used) continue;
            if (request->refs == UINT32_MAX) return -POSIX_EAGAIN;
            selected[used++] = request;
        }
        if (!used) return 0;
        for (uint32_t i = 0; i < used; i++) { wait->aio_requests[i] = selected[i]; selected[i]->refs++; }
        wait->aio_count = used; wait->aio_all = all != 0;
        posix_fd_zero(&wait->readfds); posix_fd_zero(&wait->writefds); posix_fd_zero(&wait->exceptfds);
        wait->nfds = 0; wait->has_signal_mask = 0;
        wait->has_deadline = deadline != NULL; wait->deadline_ns = deadline ? *deadline : 0;
        wait->generation++; if (!wait->generation) wait->generation = 1;
        wait->active = 1;
    }
    if (aio_wait_ready(wait)) {
        int result = 0;
        if (wait->aio_all) for (uint32_t i = 0; i < wait->aio_count; i++)
            if (wait->aio_requests[i]->result < 0) result = -POSIX_EIO;
        posix_kernel_cancel_wait(kernel); return result;
    }
    if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
    if (wait->has_deadline) {
        if (!kernel->clock_now) { posix_kernel_cancel_wait(kernel); return -POSIX_ENOSYS; }
        if (kernel->clock_now(kernel->clock_data) >= wait->deadline_ns) {
            posix_kernel_cancel_wait(kernel); return -POSIX_EAGAIN;
        }
    }
    return -POSIX_EINPROGRESS;
}

static void mqueue_queue_release(posix_mqueue *queue) {
    if (!queue || --queue->refs) return;
    while (queue->head) {
        posix_message *next = queue->head->next;
        free(queue->head); queue->head = next;
    }
    free(queue);
}
static void mqueue_description_release(posix_mqueue_description *description) {
    if (!description || --description->refs) return;
    mqueue_queue_release(description->queue);
    free(description);
}
static int mqueue_name(const char *name) {
    if (!name || name[0] != '/' || !name[1]) return -POSIX_EINVAL;
    size_t length = strlen(name);
    if (length > WASTE_MQ_NAME_MAX) return -POSIX_ENAMETOOLONG;
    return strchr(name + 1, '/') ? -POSIX_EACCES : 0;
}
int posix_kernel_mq_named(const posix_kernel *kernel, const char *name) {
    if (!kernel || !kernel->messages || !name) return 0;
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) {
        const posix_mqueue *queue = kernel->messages->named[i];
        if (queue && queue->name[0] && !strcmp(queue->name, name)) return 1;
    }
    return 0;
}
int posix_kernel_mq_open(posix_kernel *kernel, const char *name, int flags, uint32_t mode,
                         const posix_mqueue_attr *attributes) {
    int error = mqueue_name(name);
    if (error) return error;
    if (!kernel || !kernel->messages || (flags & ~(3 | POSIX_O_CREAT | POSIX_O_EXCL |
        POSIX_O_NONBLOCK | POSIX_O_CLOEXEC)) || (flags & 3) == 3) return -POSIX_EINVAL;
    unsigned descriptor = WASTE_MQ_MAX, slot = WASTE_MQ_MAX;
    posix_mqueue *queue = NULL;
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) {
        if (!kernel->mqueue_descriptors[i] && descriptor == WASTE_MQ_MAX) descriptor = i;
        posix_mqueue *candidate = kernel->messages->named[i];
        if (candidate && !candidate->name[0] && candidate->refs == 1) {
            kernel->messages->named[i] = NULL;
            mqueue_queue_release(candidate); candidate = NULL;
        }
        if (!candidate && slot == WASTE_MQ_MAX) slot = i;
        if (candidate && !strcmp(candidate->name, name)) queue = candidate;
    }
    if (descriptor == WASTE_MQ_MAX) return -POSIX_EMFILE;
    int created = !queue;
    if (queue) {
        if ((flags & (POSIX_O_CREAT | POSIX_O_EXCL)) == (POSIX_O_CREAT | POSIX_O_EXCL)) return -POSIX_EEXIST;
        unsigned wanted = (flags & 3) == POSIX_O_RDWR ? 6 : (flags & POSIX_O_WRONLY) ? 2 : 4;
        unsigned permissions = queue->mode >> (kernel->uid == queue->uid ? 6 :
            kernel_group_member(kernel, queue->gid) ? 3 : 0);
        if (kernel->uid && (permissions & wanted) != wanted) return -POSIX_EACCES;
        if (queue->refs == UINT32_MAX) return -POSIX_EOVERFLOW;
    } else {
        if (!(flags & POSIX_O_CREAT)) return -POSIX_ENOENT;
        if (slot == WASTE_MQ_MAX) return -POSIX_ENOSPC;
        if (attributes && (!attributes->maxmsg || attributes->maxmsg > WASTE_MQ_MESSAGE_MAX ||
            !attributes->msgsize || attributes->msgsize > WASTE_MQ_MSGSIZE_MAX)) return -POSIX_EINVAL;
        queue = calloc(1, sizeof(*queue));
        if (!queue) return -POSIX_ENOMEM;
        queue->refs = 1;
        queue->uid = kernel->uid; queue->gid = kernel->gid;
        queue->mode = (mode & 0777u) & ~kernel->creation_mask;
        queue->maxmsg = attributes ? attributes->maxmsg : 10;
        queue->msgsize = attributes ? attributes->msgsize : WASTE_MQ_MSGSIZE_MAX;
        memcpy(queue->name, name, strlen(name) + 1);
    }
    posix_mqueue_description *description = calloc(1, sizeof(*description));
    if (!description) { if (created) mqueue_queue_release(queue); return -POSIX_ENOMEM; }
    description->refs = 1; description->flags = flags & (3 | POSIX_O_NONBLOCK);
    description->queue = queue; queue->refs++;
    if (created) kernel->messages->named[slot] = queue;
    kernel->mqueue_descriptors[descriptor] = description;
    return (int)descriptor;
}
int posix_kernel_mq_close(posix_kernel *kernel, int descriptor) {
    if (!kernel || descriptor < 0 || (unsigned)descriptor >= WASTE_MQ_MAX ||
        !kernel->mqueue_descriptors[descriptor]) return -POSIX_EBADF;
    posix_mqueue_description *description = kernel->mqueue_descriptors[descriptor];
    kernel->mqueue_descriptors[descriptor] = NULL;
    mqueue_description_release(description);
    return 0;
}
int posix_kernel_mq_unlink(posix_kernel *kernel, const char *name) {
    int error = mqueue_name(name);
    if (error) return error;
    if (!kernel || !kernel->messages) return -POSIX_EINVAL;
    for (unsigned i = 0; i < WASTE_MQ_MAX; i++) {
        posix_mqueue *queue = kernel->messages->named[i];
        if (!queue || strcmp(queue->name, name)) continue;
        if (kernel->uid && kernel->uid != queue->uid) return -POSIX_EACCES;
        queue->name[0] = 0;
        if (queue->refs == 1) { kernel->messages->named[i] = NULL; mqueue_queue_release(queue); }
        return 0;
    }
    return -POSIX_ENOENT;
}
int posix_kernel_mq_getsetattr(posix_kernel *kernel, int descriptor,
        const posix_mqueue_attr *attributes, posix_mqueue_attr *old) {
    if (!kernel || descriptor < 0 || (unsigned)descriptor >= WASTE_MQ_MAX ||
        !kernel->mqueue_descriptors[descriptor]) return -POSIX_EBADF;
    posix_mqueue_description *description = kernel->mqueue_descriptors[descriptor];
    posix_mqueue *queue = description->queue;
    if (attributes && (attributes->flags & ~POSIX_O_NONBLOCK)) return -POSIX_EINVAL;
    if (old) *old = (posix_mqueue_attr){description->flags & POSIX_O_NONBLOCK,
        queue->maxmsg, queue->msgsize, queue->count};
    if (attributes) description->flags = (description->flags & ~POSIX_O_NONBLOCK) | attributes->flags;
    return 0;
}
static int mqueue_wait_ready(posix_kernel *kernel, const posix_wait_record *wait) {
    posix_mqueue_description *description = wait->mqueue_description;
    if (kernel->mqueue_descriptors[wait->mqueue_descriptor] != description ||
        (description->flags & POSIX_O_NONBLOCK)) return 1;
    return wait->mqueue_operation == WASTE_MQ_SEND ?
        description->queue->count < description->queue->maxmsg : description->queue->head != NULL;
}
static posix_mqueue_description *mqueue_for_call(posix_kernel *kernel, int descriptor, int operation, int *error) {
    if (!kernel || descriptor < 0 || (unsigned)descriptor >= WASTE_MQ_MAX) { *error = -POSIX_EBADF; return NULL; }
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_mqueue_description *description = kernel->mqueue_descriptors[descriptor];
    if (wait->active && (!wait->mqueue_description || wait->mqueue_operation != operation ||
        wait->mqueue_descriptor != descriptor)) { *error = -POSIX_EBUSY; return NULL; }
    if (!description || (wait->active && description != wait->mqueue_description) ||
        (operation == WASTE_MQ_SEND ? (description->flags & 3) == 0 :
         (description->flags & 3) == POSIX_O_WRONLY)) {
        posix_kernel_cancel_wait(kernel); *error = -POSIX_EBADF; return NULL;
    }
    return description;
}
static int mqueue_block(posix_kernel *kernel, posix_mqueue_description *description,
        int descriptor, int operation, const uint64_t *deadline, posix_message *pending) {
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (!wait->active) {
        if (description->refs == UINT32_MAX) return -POSIX_EOVERFLOW;
        description->refs++;
        wait->mqueue_description = description; wait->mqueue_pending = pending;
        wait->mqueue_descriptor = descriptor; wait->mqueue_operation = operation;
        posix_fd_zero(&wait->readfds); posix_fd_zero(&wait->writefds); posix_fd_zero(&wait->exceptfds);
        wait->nfds = 0; wait->has_signal_mask = 0;
        wait->has_deadline = deadline != NULL; wait->deadline_ns = deadline ? *deadline : 0;
        wait->generation++; if (!wait->generation) wait->generation = 1;
        wait->active = 1;
    }
    return -POSIX_EAGAIN;
}
static int mqueue_unavailable(posix_kernel *kernel, posix_mqueue_description *description,
        const uint64_t *deadline) {
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    if (description->flags & POSIX_O_NONBLOCK) { posix_kernel_cancel_wait(kernel); return -POSIX_EAGAIN; }
    if (posix_kernel_signal_interrupt(kernel)) return -POSIX_EINTR;
    if (wait->active) deadline = wait->has_deadline ? &wait->deadline_ns : NULL;
    if (deadline) {
        if (!kernel->clock_now) { posix_kernel_cancel_wait(kernel); return -POSIX_ENOSYS; }
        if (kernel->clock_now(kernel->clock_data) >= *deadline) {
            posix_kernel_cancel_wait(kernel); return -POSIX_ETIMEDOUT;
        }
    }
    return 0;
}
int posix_kernel_mq_send(posix_kernel *kernel, int descriptor, const uint8_t *bytes,
        uint32_t length, uint32_t priority, const uint64_t *deadline) {
    int error = 0;
    posix_mqueue_description *description = mqueue_for_call(kernel, descriptor, WASTE_MQ_SEND, &error);
    if (!description) return error;
    posix_mqueue *queue = description->queue;
    posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
    posix_message *message = wait->mqueue_pending;
    if (message) { length = message->length; priority = (uint32_t)message->type; }
    if (priority >= WASTE_MQ_PRIO_MAX) return -POSIX_EINVAL;
    if (length > queue->msgsize) return -POSIX_EMSGSIZE;
    if (queue->count == queue->maxmsg && (error = mqueue_unavailable(kernel, description, deadline))) return error;
    if (!message) {
        if (length && !bytes) return -POSIX_EFAULT;
        message = malloc(sizeof(*message) + length);
        if (!message) return -POSIX_ENOMEM;
        message->length = length; message->type = (int32_t)priority; message->next = NULL;
        if (length) memcpy(message->data, bytes, length);
    }
    if (queue->count == queue->maxmsg) {
        error = mqueue_block(kernel, description, descriptor, WASTE_MQ_SEND, deadline, message);
        if (!wait->active) free(message);
        return error;
    }
    wait->mqueue_pending = NULL;
    posix_kernel_cancel_wait(kernel);
    posix_message **at = &queue->head;
    while (*at && (*at)->type >= message->type) at = &(*at)->next;
    message->next = *at; *at = message; queue->count++;
    return 0;
}
int posix_kernel_mq_receive_peek(posix_kernel *kernel, int descriptor, uint32_t capacity,
        const uint64_t *deadline) {
    int error = 0;
    posix_mqueue_description *description = mqueue_for_call(kernel, descriptor, WASTE_MQ_RECEIVE, &error);
    if (!description) return error;
    if (capacity < description->queue->msgsize) { posix_kernel_cancel_wait(kernel); return -POSIX_EMSGSIZE; }
    if (description->queue->head) return (int)description->queue->head->length;
    if ((error = mqueue_unavailable(kernel, description, deadline))) return error;
    return mqueue_block(kernel, description, descriptor, WASTE_MQ_RECEIVE, deadline, NULL);
}
int posix_kernel_mq_receive(posix_kernel *kernel, int descriptor, uint8_t *bytes,
        uint32_t capacity, uint32_t *priority, const uint64_t *deadline) {
    int length = posix_kernel_mq_receive_peek(kernel, descriptor, capacity, deadline);
    if (length < 0) return length;
    if (length && !bytes) { posix_kernel_cancel_wait(kernel); return -POSIX_EFAULT; }
    posix_mqueue *queue = kernel->mqueue_descriptors[descriptor]->queue;
    posix_message *message = queue->head;
    if (length) memcpy(bytes, message->data, (size_t)length);
    if (priority) *priority = (uint32_t)message->type;
    queue->head = message->next; queue->count--; free(message);
    posix_kernel_cancel_wait(kernel);
    return length;
}
