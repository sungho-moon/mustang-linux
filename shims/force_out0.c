/* Force libdrm clients (Weston/Phoc) to use Out_ctrl0 (CRTC 33) + 1344x2992x120@120 on Pixel 10 vs-drm,
 * and back DRM PRIME exports with /dev/dma_heap/system-uncached so Android 18 (Kernel 6.12.92)
 * vs-drm + pvrsrvkm can both import swapchain DMA-BUFs without hitting drm_gem_map_dma_buf -ENOSYS. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <pthread.h>
extern void *dlsym(void *handle, const char *symbol);
#define RTLD_NEXT ((void *)-1L)

struct drmModeRes_partial {
    int count_fbs;
    unsigned int *fbs;
    int count_crtcs;
    unsigned int *crtcs;
};

struct drmModeModeInfo_raw {
    unsigned int clock;
    unsigned char rest[64]; /* total 68 bytes */
};

struct drmModeConnector_partial {
    unsigned int connector_id;
    unsigned int encoder_id;
    unsigned int connector_type;
    unsigned int connector_type_id;
    int connection;
    unsigned int mmWidth;
    unsigned int mmHeight;
    int subpixel;
    int count_modes;
    struct drmModeModeInfo_raw *modes;
};

typedef struct drmModeRes_partial *(*get_res_fn)(int fd);
typedef struct drmModeConnector_partial *(*get_conn_fn)(int fd, unsigned int conn_id);

struct drmModeRes_partial *drmModeGetResources(int fd) {
    get_res_fn real_fn = (get_res_fn)dlsym(RTLD_NEXT, "drmModeGetResources");
    if (!real_fn)
        return (struct drmModeRes_partial *)0;
    struct drmModeRes_partial *res = real_fn(fd);
    if (res && res->count_crtcs > 1) {
        res->count_crtcs = 1;
    }
    return res;
}

static void filter_modes(struct drmModeConnector_partial *c) {
    if (!c || c->count_modes <= 1 || !c->modes)
        return;
    /* Pick 1344x2992x120@120 (clock == 545400) for native 120Hz with PowerVR Vulkan */
    for (int i = 0; i < c->count_modes; i++) {
        if (c->modes[i].clock == 545400) {
            c->modes[0] = c->modes[i];
            c->count_modes = 1;
            return;
        }
    }
}

struct drmModeConnector_partial *drmModeGetConnector(int fd, unsigned int conn_id) {
    get_conn_fn real_fn = (get_conn_fn)dlsym(RTLD_NEXT, "drmModeGetConnector");
    if (!real_fn)
        return (struct drmModeConnector_partial *)0;
    struct drmModeConnector_partial *c = real_fn(fd, conn_id);
    filter_modes(c);
    return c;
}

struct drmModeConnector_partial *drmModeGetConnectorCurrent(int fd, unsigned int conn_id) {
    get_conn_fn real_fn = (get_conn_fn)dlsym(RTLD_NEXT, "drmModeGetConnectorCurrent");
    if (!real_fn)
        return (struct drmModeConnector_partial *)0;
    struct drmModeConnector_partial *c = real_fn(fd, conn_id);
    filter_modes(c);
    return c;
}

unsigned long long gbm_bo_get_modifier(void *bo) {
    typedef unsigned long long (*gbm_mod_fn)(void *);
    gbm_mod_fn real_fn = (gbm_mod_fn)dlsym(RTLD_NEXT, "gbm_bo_get_modifier");
    if (!real_fn)
        return 0ULL;
    unsigned long long m = real_fn(bo);
    if (m == 0x00FFFFFFFFFFFFFFULL)
        return 0ULL; /* DRM_FORMAT_MOD_INVALID -> DRM_FORMAT_MOD_LINEAR */
    return m;
}

struct mustang_dma_heap_alloc {
    uint64_t len;
    uint32_t fd;
    uint32_t fd_flags;
    uint64_t heap_flags;
};

struct mustang_drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
};

#define MUSTANG_DMA_HEAP_IOCTL_ALLOC        0xC0184800UL
#define MUSTANG_DRM_IOCTL_GEM_CLOSE         0x40086409UL
#define MUSTANG_DRM_IOCTL_PRIME_HANDLE_TO_FD 0xC00C642DUL
#define MUSTANG_DRM_IOCTL_MODE_DESTROY_DUMB 0xC00464B4UL

#define PRIME_CACHE_MAX 128
typedef struct {
    int drm_fd;
    unsigned int handle;
    int heap_fd;
} prime_cache_entry_t;

static pthread_mutex_t g_prime_lock = PTHREAD_MUTEX_INITIALIZER;
static prime_cache_entry_t g_prime_cache[PRIME_CACHE_MAX];
static int g_prime_cache_init = 0;
static int g_heap_dev_fd = -1;
static __thread int g_in_prime_hook = 0;

static void prime_cache_ensure_init_locked(void) {
    if (!g_prime_cache_init) {
        for (int i = 0; i < PRIME_CACHE_MAX; i++) {
            g_prime_cache[i].drm_fd = -1;
            g_prime_cache[i].handle = 0;
            g_prime_cache[i].heap_fd = -1;
        }
        g_prime_cache_init = 1;
    }
}

static int prime_cache_get_dup(int drm_fd, unsigned int handle, unsigned int flags) {
    int dup_fd = -1;
    pthread_mutex_lock(&g_prime_lock);
    prime_cache_ensure_init_locked();
    for (int i = 0; i < PRIME_CACHE_MAX; i++) {
        if (g_prime_cache[i].drm_fd == drm_fd &&
            g_prime_cache[i].handle == handle &&
            g_prime_cache[i].heap_fd >= 0) {
            dup_fd = (flags & O_CLOEXEC)
                ? fcntl(g_prime_cache[i].heap_fd, F_DUPFD_CLOEXEC, 0)
                : dup(g_prime_cache[i].heap_fd);
            break;
        }
    }
    pthread_mutex_unlock(&g_prime_lock);
    return dup_fd;
}

static void prime_cache_put(int drm_fd, unsigned int handle, int heap_fd) {
    int keep = fcntl(heap_fd, F_DUPFD_CLOEXEC, 0);
    if (keep < 0) return;
    int old_fd = -1;
    pthread_mutex_lock(&g_prime_lock);
    prime_cache_ensure_init_locked();
    int slot = -1;
    for (int i = 0; i < PRIME_CACHE_MAX; i++) {
        if (g_prime_cache[i].drm_fd == drm_fd && g_prime_cache[i].handle == handle) {
            old_fd = g_prime_cache[i].heap_fd;
            slot = i;
            break;
        }
        if (slot < 0 && g_prime_cache[i].heap_fd < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        slot = 0;
        old_fd = g_prime_cache[0].heap_fd;
    }
    g_prime_cache[slot].drm_fd = drm_fd;
    g_prime_cache[slot].handle = handle;
    g_prime_cache[slot].heap_fd = keep;
    pthread_mutex_unlock(&g_prime_lock);
    if (old_fd >= 0) close(old_fd);
}

static void prime_cache_evict(int drm_fd, unsigned int handle) {
    int old_fd = -1;
    pthread_mutex_lock(&g_prime_lock);
    if (g_prime_cache_init) {
        for (int i = 0; i < PRIME_CACHE_MAX; i++) {
            if (g_prime_cache[i].drm_fd == drm_fd && g_prime_cache[i].handle == handle) {
                old_fd = g_prime_cache[i].heap_fd;
                g_prime_cache[i].drm_fd = -1;
                g_prime_cache[i].handle = 0;
                g_prime_cache[i].heap_fd = -1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_prime_lock);
    if (old_fd >= 0) close(old_fd);
}

static int alloc_dma_heap_dmabuf(size_t size, unsigned int flags) {
    pthread_mutex_lock(&g_prime_lock);
    if (g_heap_dev_fd < 0) {
        g_heap_dev_fd = open("/dev/dma_heap/system-uncached", O_RDONLY | O_CLOEXEC);
        if (g_heap_dev_fd < 0) g_heap_dev_fd = open("/dev/dma_heap/system-uncached", O_RDWR | O_CLOEXEC);
        if (g_heap_dev_fd < 0) g_heap_dev_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
        if (g_heap_dev_fd < 0) g_heap_dev_fd = open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC);
    }
    int hfd = g_heap_dev_fd;
    pthread_mutex_unlock(&g_prime_lock);
    if (hfd < 0) return -1;

    struct mustang_dma_heap_alloc req;
    req.len = ((uint64_t)size + 4095ULL) & ~4095ULL;
    if (req.len == 0) req.len = 4096ULL;
    req.fd = 0;
    req.fd_flags = O_RDWR | ((flags & O_CLOEXEC) ? O_CLOEXEC : 0);
    req.heap_flags = 0;
    if (ioctl(hfd, MUSTANG_DMA_HEAP_IOCTL_ALLOC, &req) != 0)
        return -1;
    return (int)req.fd;
}

static void replace_prime_fd_with_dma_heap(int drm_fd, unsigned int handle, unsigned int flags, int *pfd) {
    if (!pfd || *pfd < 0) return;
    int cached = prime_cache_get_dup(drm_fd, handle, flags);
    if (cached >= 0) {
        close(*pfd);
        *pfd = cached;
        return;
    }
    off_t sz = lseek(*pfd, 0, SEEK_END);
    if (sz <= 0) return;
    int heap_fd = alloc_dma_heap_dmabuf((size_t)sz, flags);
    if (heap_fd >= 0) {
        close(*pfd);
        prime_cache_put(drm_fd, handle, heap_fd);
        *pfd = heap_fd;
    }
}

int drmPrimeHandleToFD(int fd, unsigned int handle, unsigned int flags, int *prime_fd) {
    typedef int (*prime_fn)(int, unsigned int, unsigned int, int *);
    prime_fn real_fn = (prime_fn)dlsym(RTLD_NEXT, "drmPrimeHandleToFD");
    if (!real_fn)
        return -1;
    g_in_prime_hook++;
    int r = real_fn(fd, handle, flags | 2u, prime_fd); /* Force DRM_RDWR */
    g_in_prime_hook--;
    if (r == 0 && prime_fd && *prime_fd >= 0) {
        replace_prime_fd_with_dma_heap(fd, handle, flags, prime_fd);
    }
    return r;
}

int drmIoctl(int fd, unsigned long request, void *arg) {
    typedef int (*drm_ioctl_fn)(int, unsigned long, void *);
    drm_ioctl_fn real_fn = (drm_ioctl_fn)dlsym(RTLD_NEXT, "drmIoctl");
    if (!real_fn)
        return -1;
    if (arg && (request == MUSTANG_DRM_IOCTL_GEM_CLOSE ||
                request == MUSTANG_DRM_IOCTL_MODE_DESTROY_DUMB)) {
        prime_cache_evict(fd, *(uint32_t *)arg);
    }
    if (!g_in_prime_hook && arg && request == MUSTANG_DRM_IOCTL_PRIME_HANDLE_TO_FD) {
        struct mustang_drm_prime_handle *ph = (struct mustang_drm_prime_handle *)arg;
        ph->flags |= 2u;
        int r = real_fn(fd, request, arg);
        if (r == 0 && ph->fd >= 0) {
            int pfd = ph->fd;
            replace_prime_fd_with_dma_heap(fd, ph->handle, ph->flags, &pfd);
            ph->fd = pfd;
        }
        return r;
    }
    return real_fn(fd, request, arg);
}

#define PVR_FAKE_PRIME_HANDLE 0x70767201u

int drmPrimeFDToHandle(int fd, int prime_fd, unsigned int *handle) {
    typedef int (*fd2h_fn)(int, int, unsigned int *);
    fd2h_fn real_fn = (fd2h_fn)dlsym(RTLD_NEXT, "drmPrimeFDToHandle");
    if (!real_fn)
        return -1;
    int r = real_fn(fd, prime_fd, handle);
    if (r != 0 && prime_fd >= 0 && handle) {
        /* pvrsrvkm renderD128 has no GEM PRIME ioctl; allow wlroots check_importable() */
        *handle = PVR_FAKE_PRIME_HANDLE;
        return 0;
    }
    return r;
}

int drmCloseBufferHandle(int fd, unsigned int handle) {
    prime_cache_evict(fd, handle);
    if (handle == PVR_FAKE_PRIME_HANDLE)
        return 0;
    typedef int (*close_h_fn)(int, unsigned int);
    close_h_fn real_fn = (close_h_fn)dlsym(RTLD_NEXT, "drmCloseBufferHandle");
    if (!real_fn)
        return -1;
    return real_fn(fd, handle);
}

int wlr_drm_format_set_add(void *set, unsigned int format, unsigned long long modifier) {
    typedef int (*fmt_add_fn)(void *, unsigned int, unsigned long long);
    fmt_add_fn real_fn = (fmt_add_fn)dlsym(RTLD_NEXT, "wlr_drm_format_set_add");
    if (!real_fn)
        return 0;
    if (modifier == 0x00FFFFFFFFFFFFFFULL)
        modifier = 0ULL; /* DRM_FORMAT_MOD_INVALID -> DRM_FORMAT_MOD_LINEAR for PowerVR Vulkan */
    return real_fn(set, format, modifier);
}
