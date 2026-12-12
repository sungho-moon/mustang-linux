#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR 1
#define VK_USE_PLATFORM_XCB_KHR 1
#define VK_USE_PLATFORM_XLIB_KHR 1
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_icd.h>

/* ---- Minimal libwayland-client ABI (loaded via dlopen) ---- */
struct wl_proxy;
struct wl_display;
struct wl_surface;
struct wl_event_queue;
struct wl_registry;
struct wl_buffer;
struct wl_callback;

struct wl_message {
    const char *name;
    const char *signature;
    const struct wl_interface **types;
};

struct wl_interface {
    const char *name;
    int version;
    int method_count;
    const struct wl_message *methods;
    int event_count;
    const struct wl_message *events;
};

#define WL_MARSHAL_FLAG_DESTROY (1 << 0)

typedef struct wl_event_queue *(*pfn_wl_display_create_queue)(struct wl_display *);
typedef void (*pfn_wl_event_queue_destroy)(struct wl_event_queue *);
typedef int (*pfn_wl_display_roundtrip_queue)(struct wl_display *, struct wl_event_queue *);
typedef int (*pfn_wl_display_dispatch_queue_pending)(struct wl_display *, struct wl_event_queue *);
typedef int (*pfn_wl_display_dispatch_queue)(struct wl_display *, struct wl_event_queue *);
typedef int (*pfn_wl_display_flush)(struct wl_display *);
typedef void *(*pfn_wl_proxy_create_wrapper)(void *);
typedef void (*pfn_wl_proxy_wrapper_destroy)(void *);
typedef void (*pfn_wl_proxy_set_queue)(struct wl_proxy *, struct wl_event_queue *);
typedef int (*pfn_wl_proxy_add_listener)(struct wl_proxy *, void (**)(void), void *);
typedef void (*pfn_wl_proxy_destroy)(struct wl_proxy *);
typedef uint32_t (*pfn_wl_proxy_get_version)(struct wl_proxy *);
typedef struct wl_proxy *(*pfn_wl_proxy_marshal_flags)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, uint32_t, ...);

static struct {
    int inited;
    int ok;
    void *lib;
    pfn_wl_display_create_queue display_create_queue;
    pfn_wl_event_queue_destroy event_queue_destroy;
    pfn_wl_display_roundtrip_queue display_roundtrip_queue;
    pfn_wl_display_dispatch_queue_pending display_dispatch_queue_pending;
    pfn_wl_display_dispatch_queue display_dispatch_queue;
    pfn_wl_display_flush display_flush;
    pfn_wl_proxy_create_wrapper proxy_create_wrapper;
    pfn_wl_proxy_wrapper_destroy proxy_wrapper_destroy;
    pfn_wl_proxy_set_queue proxy_set_queue;
    pfn_wl_proxy_add_listener proxy_add_listener;
    pfn_wl_proxy_destroy proxy_destroy;
    pfn_wl_proxy_get_version proxy_get_version;
    pfn_wl_proxy_marshal_flags proxy_marshal_flags;
    const struct wl_interface *wl_registry_interface;
    const struct wl_interface *wl_callback_interface;
    const struct wl_interface *wl_buffer_interface;
} g_wl;

static pthread_mutex_t g_wl_init_lock = PTHREAD_MUTEX_INITIALIZER;

/* zwp_linux_dmabuf_v1 / zwp_linux_buffer_params_v1 protocol interfaces */
static const struct wl_interface zwp_linux_buffer_params_v1_interface;
static const struct wl_interface zwp_linux_dmabuf_v1_interface;

static const struct wl_interface *dmabuf_create_params_types[] = {
    &zwp_linux_buffer_params_v1_interface,
};
static const struct wl_interface *dmabuf_empty_types[] = {
    NULL, NULL, NULL, NULL, NULL, NULL,
};
static const struct wl_interface *params_create_immed_types[5] = {
    NULL, /* patched at init to g_wl.wl_buffer_interface */
    NULL, NULL, NULL, NULL,
};

static const struct wl_message zwp_linux_dmabuf_v1_requests[] = {
    { "destroy", "", dmabuf_empty_types },
    { "create_params", "n", dmabuf_create_params_types },
};
static const struct wl_message zwp_linux_dmabuf_v1_events[] = {
    { "format", "u", dmabuf_empty_types },
    { "modifier", "3uuu", dmabuf_empty_types },
};
static const struct wl_interface zwp_linux_dmabuf_v1_interface = {
    "zwp_linux_dmabuf_v1", 3,
    2, zwp_linux_dmabuf_v1_requests,
    2, zwp_linux_dmabuf_v1_events,
};

static const struct wl_message zwp_linux_buffer_params_v1_requests[] = {
    { "destroy", "", dmabuf_empty_types },
    { "add", "huuuuu", dmabuf_empty_types },
    { "create", "iiuu", dmabuf_empty_types },
    { "create_immed", "2niiuu", params_create_immed_types },
};
static const struct wl_message zwp_linux_buffer_params_v1_events[] = {
    { "created", "n", params_create_immed_types },
    { "failed", "", dmabuf_empty_types },
};
static const struct wl_interface zwp_linux_buffer_params_v1_interface = {
    "zwp_linux_buffer_params_v1", 3,
    4, zwp_linux_buffer_params_v1_requests,
    2, zwp_linux_buffer_params_v1_events,
};

static int wl_load(void) {
    pthread_mutex_lock(&g_wl_init_lock);
    if (g_wl.inited) {
        int ok = g_wl.ok;
        pthread_mutex_unlock(&g_wl_init_lock);
        return ok;
    }
    g_wl.inited = 1;
    g_wl.lib = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!g_wl.lib) {
        fprintf(stderr, "[pvr_wsi] dlopen(libwayland-client.so.0) failed: %s\n", dlerror());
        pthread_mutex_unlock(&g_wl_init_lock);
        return 0;
    }
#define LOAD_SYM(field, name) do { \
    g_wl.field = dlsym(g_wl.lib, name); \
    if (!g_wl.field) { \
        fprintf(stderr, "[pvr_wsi] missing symbol %s\n", name); \
        pthread_mutex_unlock(&g_wl_init_lock); \
        return 0; \
    } \
} while (0)
    LOAD_SYM(display_create_queue, "wl_display_create_queue");
    LOAD_SYM(event_queue_destroy, "wl_event_queue_destroy");
    LOAD_SYM(display_roundtrip_queue, "wl_display_roundtrip_queue");
    LOAD_SYM(display_dispatch_queue_pending, "wl_display_dispatch_queue_pending");
    LOAD_SYM(display_dispatch_queue, "wl_display_dispatch_queue");
    LOAD_SYM(display_flush, "wl_display_flush");
    LOAD_SYM(proxy_create_wrapper, "wl_proxy_create_wrapper");
    LOAD_SYM(proxy_wrapper_destroy, "wl_proxy_wrapper_destroy");
    LOAD_SYM(proxy_set_queue, "wl_proxy_set_queue");
    LOAD_SYM(proxy_add_listener, "wl_proxy_add_listener");
    LOAD_SYM(proxy_destroy, "wl_proxy_destroy");
    LOAD_SYM(proxy_get_version, "wl_proxy_get_version");
    LOAD_SYM(proxy_marshal_flags, "wl_proxy_marshal_flags");
    LOAD_SYM(wl_registry_interface, "wl_registry_interface");
    LOAD_SYM(wl_callback_interface, "wl_callback_interface");
    LOAD_SYM(wl_buffer_interface, "wl_buffer_interface");
#undef LOAD_SYM
    params_create_immed_types[0] = g_wl.wl_buffer_interface;
    g_wl.ok = 1;
    pthread_mutex_unlock(&g_wl_init_lock);
    return 1;
}

/* ---- Minimal libxcb / libxcb-shm / libX11-xcb ABI (loaded via dlopen) ---- */
typedef struct { uint32_t sequence; } xcb_void_cookie_local_t;
typedef struct { uint32_t sequence; } xcb_get_geometry_cookie_local_t;
typedef struct {
    uint8_t response_type;
    uint8_t depth;
    uint16_t sequence;
    uint32_t length;
    uint32_t root;
    int16_t x;
    int16_t y;
    uint16_t width;
    uint16_t height;
    uint16_t border_width;
    uint8_t pad0[2];
} xcb_get_geometry_reply_local_t;
typedef struct { uint32_t sequence; } xcb_get_input_focus_cookie_local_t;
typedef struct { uint32_t sequence; } xcb_shm_query_version_cookie_local_t;
typedef struct { uint32_t sequence; } xcb_dri3_query_version_cookie_local_t;
typedef struct { uint32_t sequence; } xcb_present_query_version_cookie_local_t;
typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t major_version;
    uint32_t minor_version;
} xcb_ext_version_reply_local_t;

typedef uint32_t (*pfn_xcb_generate_id)(xcb_connection_t *);
typedef xcb_get_geometry_cookie_local_t (*pfn_xcb_get_geometry)(xcb_connection_t *, uint32_t);
typedef xcb_get_geometry_reply_local_t *(*pfn_xcb_get_geometry_reply)(xcb_connection_t *, xcb_get_geometry_cookie_local_t, void **);
typedef xcb_void_cookie_local_t (*pfn_xcb_create_gc)(xcb_connection_t *, uint32_t, uint32_t, uint32_t, const void *);
typedef xcb_void_cookie_local_t (*pfn_xcb_free_gc)(xcb_connection_t *, uint32_t);
typedef xcb_void_cookie_local_t (*pfn_xcb_free_pixmap)(xcb_connection_t *, uint32_t);
typedef void *(*pfn_xcb_request_check)(xcb_connection_t *, xcb_void_cookie_local_t);
typedef xcb_void_cookie_local_t (*pfn_xcb_put_image)(
    xcb_connection_t *, uint8_t, uint32_t, uint32_t, uint16_t, uint16_t,
    int16_t, int16_t, uint8_t, uint8_t, uint32_t, const uint8_t *);
typedef int (*pfn_xcb_flush)(xcb_connection_t *);
typedef xcb_get_input_focus_cookie_local_t (*pfn_xcb_get_input_focus)(xcb_connection_t *);
typedef void *(*pfn_xcb_get_input_focus_reply)(xcb_connection_t *, xcb_get_input_focus_cookie_local_t, void **);

typedef xcb_shm_query_version_cookie_local_t (*pfn_xcb_shm_query_version)(xcb_connection_t *);
typedef void *(*pfn_xcb_shm_query_version_reply)(xcb_connection_t *, xcb_shm_query_version_cookie_local_t, void **);
typedef xcb_void_cookie_local_t (*pfn_xcb_shm_attach)(xcb_connection_t *, uint32_t, uint32_t, uint8_t);
typedef xcb_void_cookie_local_t (*pfn_xcb_shm_detach)(xcb_connection_t *, uint32_t);
typedef xcb_void_cookie_local_t (*pfn_xcb_shm_put_image)(
    xcb_connection_t *, uint32_t, uint32_t, uint16_t, uint16_t,
    uint16_t, uint16_t, uint16_t, uint16_t, int16_t, int16_t,
    uint8_t, uint8_t, uint8_t, uint32_t, uint32_t);
typedef xcb_dri3_query_version_cookie_local_t (*pfn_xcb_dri3_query_version)(xcb_connection_t *, uint32_t, uint32_t);
typedef xcb_ext_version_reply_local_t *(*pfn_xcb_dri3_query_version_reply)(xcb_connection_t *, xcb_dri3_query_version_cookie_local_t, void **);
typedef xcb_void_cookie_local_t (*pfn_xcb_dri3_pixmap_from_buffers_checked)(
    xcb_connection_t *, uint32_t, uint32_t, uint8_t, uint16_t, uint16_t,
    uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
    uint8_t, uint8_t, uint64_t, const int32_t *);
typedef xcb_present_query_version_cookie_local_t (*pfn_xcb_present_query_version)(xcb_connection_t *, uint32_t, uint32_t);
typedef xcb_ext_version_reply_local_t *(*pfn_xcb_present_query_version_reply)(xcb_connection_t *, xcb_present_query_version_cookie_local_t, void **);
typedef xcb_void_cookie_local_t (*pfn_xcb_present_pixmap)(
    xcb_connection_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
    int16_t, int16_t, uint32_t, uint32_t, uint32_t, uint32_t,
    uint64_t, uint64_t, uint64_t, uint32_t, const void *);
typedef xcb_connection_t *(*pfn_XGetXCBConnection)(Display *);

static struct {
    int inited;
    int ok;
    int shm_ok;
    int dri3_ok;
    void *lib_xcb;
    void *lib_shm;
    void *lib_dri3;
    void *lib_present;
    void *lib_x11xcb;
    pfn_xcb_generate_id generate_id;
    pfn_xcb_get_geometry get_geometry;
    pfn_xcb_get_geometry_reply get_geometry_reply;
    pfn_xcb_create_gc create_gc;
    pfn_xcb_free_gc free_gc;
    pfn_xcb_free_pixmap free_pixmap;
    pfn_xcb_request_check request_check;
    pfn_xcb_put_image put_image;
    pfn_xcb_flush flush;
    pfn_xcb_get_input_focus get_input_focus;
    pfn_xcb_get_input_focus_reply get_input_focus_reply;
    pfn_xcb_shm_query_version shm_query_version;
    pfn_xcb_shm_query_version_reply shm_query_version_reply;
    pfn_xcb_shm_attach shm_attach;
    pfn_xcb_shm_detach shm_detach;
    pfn_xcb_shm_put_image shm_put_image;
    pfn_xcb_dri3_query_version dri3_query_version;
    pfn_xcb_dri3_query_version_reply dri3_query_version_reply;
    pfn_xcb_dri3_pixmap_from_buffers_checked dri3_pixmap_from_buffers_checked;
    pfn_xcb_present_query_version present_query_version;
    pfn_xcb_present_query_version_reply present_query_version_reply;
    pfn_xcb_present_pixmap present_pixmap;
    pfn_XGetXCBConnection xget_xcb_conn;
} g_xcb;

static pthread_mutex_t g_xcb_init_lock = PTHREAD_MUTEX_INITIALIZER;

static int xcb_load(void) {
    pthread_mutex_lock(&g_xcb_init_lock);
    if (g_xcb.inited) {
        int ok = g_xcb.ok;
        pthread_mutex_unlock(&g_xcb_init_lock);
        return ok;
    }
    g_xcb.inited = 1;
    g_xcb.lib_xcb = dlopen("libxcb.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!g_xcb.lib_xcb) {
        fprintf(stderr, "[pvr_wsi] dlopen(libxcb.so.1) failed: %s\n", dlerror());
        pthread_mutex_unlock(&g_xcb_init_lock);
        return 0;
    }
#define LOAD_XCB(field, name) do { \
    g_xcb.field = dlsym(g_xcb.lib_xcb, name); \
    if (!g_xcb.field) { \
        fprintf(stderr, "[pvr_wsi] missing xcb symbol %s\n", name); \
        pthread_mutex_unlock(&g_xcb_init_lock); \
        return 0; \
    } \
} while (0)
    LOAD_XCB(generate_id, "xcb_generate_id");
    LOAD_XCB(get_geometry, "xcb_get_geometry");
    LOAD_XCB(get_geometry_reply, "xcb_get_geometry_reply");
    LOAD_XCB(create_gc, "xcb_create_gc");
    LOAD_XCB(free_gc, "xcb_free_gc");
    LOAD_XCB(free_pixmap, "xcb_free_pixmap");
    LOAD_XCB(request_check, "xcb_request_check");
    LOAD_XCB(put_image, "xcb_put_image");
    LOAD_XCB(flush, "xcb_flush");
    LOAD_XCB(get_input_focus, "xcb_get_input_focus");
    LOAD_XCB(get_input_focus_reply, "xcb_get_input_focus_reply");
#undef LOAD_XCB

    g_xcb.lib_shm = dlopen("libxcb-shm.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (g_xcb.lib_shm) {
        g_xcb.shm_query_version = dlsym(g_xcb.lib_shm, "xcb_shm_query_version");
        g_xcb.shm_query_version_reply = dlsym(g_xcb.lib_shm, "xcb_shm_query_version_reply");
        g_xcb.shm_attach = dlsym(g_xcb.lib_shm, "xcb_shm_attach");
        g_xcb.shm_detach = dlsym(g_xcb.lib_shm, "xcb_shm_detach");
        g_xcb.shm_put_image = dlsym(g_xcb.lib_shm, "xcb_shm_put_image");
        if (g_xcb.shm_query_version && g_xcb.shm_query_version_reply &&
            g_xcb.shm_attach && g_xcb.shm_detach && g_xcb.shm_put_image) {
            g_xcb.shm_ok = 1;
        }
    }
    g_xcb.lib_dri3 = dlopen("libxcb-dri3.so.0", RTLD_LAZY | RTLD_LOCAL);
    g_xcb.lib_present = dlopen("libxcb-present.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (g_xcb.lib_dri3 && g_xcb.lib_present) {
        g_xcb.dri3_query_version = dlsym(g_xcb.lib_dri3, "xcb_dri3_query_version");
        g_xcb.dri3_query_version_reply = dlsym(g_xcb.lib_dri3, "xcb_dri3_query_version_reply");
        g_xcb.dri3_pixmap_from_buffers_checked = dlsym(g_xcb.lib_dri3, "xcb_dri3_pixmap_from_buffers_checked");
        g_xcb.present_query_version = dlsym(g_xcb.lib_present, "xcb_present_query_version");
        g_xcb.present_query_version_reply = dlsym(g_xcb.lib_present, "xcb_present_query_version_reply");
        g_xcb.present_pixmap = dlsym(g_xcb.lib_present, "xcb_present_pixmap");
        if (g_xcb.dri3_query_version && g_xcb.dri3_query_version_reply &&
            g_xcb.dri3_pixmap_from_buffers_checked &&
            g_xcb.present_query_version && g_xcb.present_query_version_reply &&
            g_xcb.present_pixmap) {
            g_xcb.dri3_ok = 1;
        }
    }
    g_xcb.lib_x11xcb = dlopen("libX11-xcb.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (g_xcb.lib_x11xcb) {
        g_xcb.xget_xcb_conn = dlsym(g_xcb.lib_x11xcb, "XGetXCBConnection");
    }
    g_xcb.ok = 1;
    pthread_mutex_unlock(&g_xcb_init_lock);
    return 1;
}

struct mustang_dma_buf_sync {
    uint64_t flags;
};
#define MUSTANG_DMA_BUF_SYNC_READ  (1ULL << 0)
#define MUSTANG_DMA_BUF_SYNC_START (0ULL << 2)
#define MUSTANG_DMA_BUF_SYNC_END   (1ULL << 2)
#define MUSTANG_DMA_BUF_IOCTL_SYNC _IOW('b', 0, struct mustang_dma_buf_sync)

/* ---- /dev/dma_heap/system-uncached allocator ---- */
struct dma_heap_allocation_data {
    uint64_t len;
    uint32_t fd;
    uint32_t fd_flags;
    uint64_t heap_flags;
};
#define DMA_HEAP_IOC_MAGIC 'H'
#define DMA_HEAP_IOCTL_ALLOC _IOWR(DMA_HEAP_IOC_MAGIC, 0x0, struct dma_heap_allocation_data)

static int alloc_dmabuf(size_t size, int cached) {
    /* Android ueventd sets /dev/dma_heap/system* to 0444; DMA_HEAP_IOCTL_ALLOC works with O_RDONLY */
    int hfd = -1;
    if (cached) {
        hfd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
        if (hfd < 0) hfd = open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC);
    }
    if (hfd < 0) hfd = open("/dev/dma_heap/system-uncached", O_RDONLY | O_CLOEXEC);
    if (hfd < 0) hfd = open("/dev/dma_heap/system-uncached", O_RDWR | O_CLOEXEC);
    if (hfd < 0) hfd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (hfd < 0) hfd = open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC);
    if (hfd < 0) {
        fprintf(stderr, "[pvr_wsi] open /dev/dma_heap/system* failed: %s\n", strerror(errno));
        return -1;
    }
    struct dma_heap_allocation_data req;
    memset(&req, 0, sizeof(req));
    req.len = (uint64_t)((size + 4095ULL) & ~4095ULL);
    req.fd_flags = O_RDWR | O_CLOEXEC;
    req.heap_flags = 0;
    if (ioctl(hfd, DMA_HEAP_IOCTL_ALLOC, &req) < 0) {
        fprintf(stderr, "[pvr_wsi] DMA_HEAP_IOCTL_ALLOC(%zu) failed: %s\n", size, strerror(errno));
        close(hfd);
        return -1;
    }
    close(hfd);
    return (int)req.fd;
}

/* ---- DRM FourCC helpers ---- */
#define FOURCC_CODE(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define DRM_FORMAT_XRGB8888 FOURCC_CODE('X', 'R', '2', '4')
#define DRM_FORMAT_ARGB8888 FOURCC_CODE('A', 'R', '2', '4')
#define DRM_FORMAT_XBGR8888 FOURCC_CODE('X', 'B', '2', '4')
#define DRM_FORMAT_ABGR8888 FOURCC_CODE('A', 'B', '2', '4')

static uint32_t vk_format_to_fourcc(VkFormat fmt, VkCompositeAlphaFlagBitsKHR alpha) {
    int opaque = (alpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    switch (fmt) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
        return opaque ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_ARGB8888;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
        return opaque ? DRM_FORMAT_XBGR8888 : DRM_FORMAT_ABGR8888;
    default:
        return opaque ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_ARGB8888;
    }
}

/* ---- Hook callbacks from vulkan_mustang_pvr.c ---- */
typedef struct {
    PFN_vkGetDeviceProcAddr get_dev_proc;
    PFN_vkGetPhysicalDeviceMemoryProperties get_phys_mem_props;
    PFN_vkQueueSubmit real_queue_submit;
    PFN_vkQueueWaitIdle real_queue_wait_idle;
} wsi_hooks_t;

extern wsi_hooks_t g_wsi_hooks;

/* Per-device state (physDevice + default queue) */
#define MAX_DEVICES 64
typedef struct {
    VkDevice device;
    VkPhysicalDevice phys;
    VkQueue queue;
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkGetMemoryFdPropertiesKHR GetMemoryFdPropertiesKHR;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkQueueWaitIdle QueueWaitIdle;
    PFN_vkCreateFence CreateFence;
    PFN_vkDestroyFence DestroyFence;
    PFN_vkWaitForFences WaitForFences;
    PFN_vkResetFences ResetFences;
    PFN_vkGetFenceFdKHR GetFenceFdKHR;
} wsi_dev_t;

static pthread_mutex_t g_dev_lock = PTHREAD_MUTEX_INITIALIZER;
static wsi_dev_t g_devs[MAX_DEVICES];

void wsi_register_device(VkPhysicalDevice phys, VkDevice device, PFN_vkGetDeviceProcAddr gdpa) {
    pthread_mutex_lock(&g_dev_lock);
    for (int i = 0; i < MAX_DEVICES; i++) {
        if (g_devs[i].device == VK_NULL_HANDLE || g_devs[i].device == device) {
            wsi_dev_t *d = &g_devs[i];
            memset(d, 0, sizeof(*d));
            d->device = device;
            d->phys = phys;
            d->CreateImage = (PFN_vkCreateImage)gdpa(device, "vkCreateImage");
            d->DestroyImage = (PFN_vkDestroyImage)gdpa(device, "vkDestroyImage");
            d->GetImageMemoryRequirements = (PFN_vkGetImageMemoryRequirements)gdpa(device, "vkGetImageMemoryRequirements");
            d->GetMemoryFdPropertiesKHR = (PFN_vkGetMemoryFdPropertiesKHR)gdpa(device, "vkGetMemoryFdPropertiesKHR");
            d->AllocateMemory = (PFN_vkAllocateMemory)gdpa(device, "vkAllocateMemory");
            d->FreeMemory = (PFN_vkFreeMemory)gdpa(device, "vkFreeMemory");
            d->BindImageMemory = (PFN_vkBindImageMemory)gdpa(device, "vkBindImageMemory");
            d->GetDeviceQueue = (PFN_vkGetDeviceQueue)gdpa(device, "vkGetDeviceQueue");
            d->QueueSubmit = (PFN_vkQueueSubmit)gdpa(device, "vkQueueSubmit");
            d->QueueWaitIdle = (PFN_vkQueueWaitIdle)gdpa(device, "vkQueueWaitIdle");
            d->CreateFence = (PFN_vkCreateFence)gdpa(device, "vkCreateFence");
            d->DestroyFence = (PFN_vkDestroyFence)gdpa(device, "vkDestroyFence");
            d->WaitForFences = (PFN_vkWaitForFences)gdpa(device, "vkWaitForFences");
            d->ResetFences = (PFN_vkResetFences)gdpa(device, "vkResetFences");
            d->GetFenceFdKHR = (PFN_vkGetFenceFdKHR)gdpa(device, "vkGetFenceFdKHR");
            if (d->QueueSubmit) g_wsi_hooks.real_queue_submit = d->QueueSubmit;
            if (d->QueueWaitIdle) g_wsi_hooks.real_queue_wait_idle = d->QueueWaitIdle;
            if (d->GetDeviceQueue) {
                d->GetDeviceQueue(device, 0, 0, &d->queue);
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_dev_lock);
}

void wsi_unregister_device(VkDevice device) {
    pthread_mutex_lock(&g_dev_lock);
    for (int i = 0; i < MAX_DEVICES; i++) {
        if (g_devs[i].device == device) {
            memset(&g_devs[i], 0, sizeof(g_devs[i]));
            break;
        }
    }
    pthread_mutex_unlock(&g_dev_lock);
}

static wsi_dev_t *wsi_find_dev(VkDevice device) {
    pthread_mutex_lock(&g_dev_lock);
    for (int i = 0; i < MAX_DEVICES; i++) {
        if (g_devs[i].device == device) {
            pthread_mutex_unlock(&g_dev_lock);
            return &g_devs[i];
        }
    }
    pthread_mutex_unlock(&g_dev_lock);
    return NULL;
}

/* ---- Surface API ---- */
VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateWaylandSurfaceKHR(
    VkInstance instance,
    const VkWaylandSurfaceCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSurfaceKHR *pSurface)
{
    (void)instance;
    (void)pAllocator;
    if (!pCreateInfo || !pSurface) return VK_ERROR_INITIALIZATION_FAILED;
    VkIcdSurfaceWayland *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->base.platform = VK_ICD_WSI_PLATFORM_WAYLAND;
    s->display = pCreateInfo->display;
    s->surface = pCreateInfo->surface;
    *pSurface = (VkSurfaceKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateXcbSurfaceKHR(
    VkInstance instance,
    const VkXcbSurfaceCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSurfaceKHR *pSurface)
{
    (void)instance;
    (void)pAllocator;
    if (!pCreateInfo || !pSurface) return VK_ERROR_INITIALIZATION_FAILED;
    VkIcdSurfaceXcb *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->base.platform = VK_ICD_WSI_PLATFORM_XCB;
    s->connection = pCreateInfo->connection;
    s->window = pCreateInfo->window;
    *pSurface = (VkSurfaceKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateXlibSurfaceKHR(
    VkInstance instance,
    const VkXlibSurfaceCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSurfaceKHR *pSurface)
{
    (void)instance;
    (void)pAllocator;
    if (!pCreateInfo || !pSurface) return VK_ERROR_INITIALIZATION_FAILED;
    VkIcdSurfaceXlib *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->base.platform = VK_ICD_WSI_PLATFORM_XLIB;
    s->dpy = pCreateInfo->dpy;
    s->window = pCreateInfo->window;
    *pSurface = (VkSurfaceKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL wsi_DestroySurfaceKHR(
    VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *pAllocator)
{
    (void)instance;
    (void)pAllocator;
    if (surface != VK_NULL_HANDLE) {
        free((void *)(uintptr_t)surface);
    }
}

VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceWaylandPresentationSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex, struct wl_display *display)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)display;
    return VK_TRUE;
}

VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceXcbPresentationSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
    xcb_connection_t *connection, xcb_visualid_t visual_id)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)connection;
    (void)visual_id;
    return VK_TRUE;
}

VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceXlibPresentationSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
    Display *dpy, VisualID visualID)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)dpy;
    (void)visualID;
    return VK_TRUE;
}

static int wsi_surface_get_xcb(VkSurfaceKHR surface, xcb_connection_t **out_conn, xcb_window_t *out_win) {
    if (!surface) return 0;
    const VkIcdSurfaceBase *base = (const VkIcdSurfaceBase *)(uintptr_t)surface;
    if (base->platform == VK_ICD_WSI_PLATFORM_XCB) {
        const VkIcdSurfaceXcb *xs = (const VkIcdSurfaceXcb *)base;
        if (!xs->connection || !xs->window) return 0;
        *out_conn = xs->connection;
        *out_win = xs->window;
        return 1;
    }
    if (base->platform == VK_ICD_WSI_PLATFORM_XLIB) {
        const VkIcdSurfaceXlib *ls = (const VkIcdSurfaceXlib *)base;
        if (!ls->dpy || !ls->window || !xcb_load() || !g_xcb.xget_xcb_conn) return 0;
        xcb_connection_t *c = g_xcb.xget_xcb_conn(ls->dpy);
        if (!c) return 0;
        *out_conn = c;
        *out_win = (xcb_window_t)ls->window;
        return 1;
    }
    return 0;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
    VkSurfaceKHR surface, VkBool32 *pSupported)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)surface;
    if (pSupported) *pSupported = VK_TRUE;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR *pCaps)
{
    (void)physicalDevice;
    (void)surface;
    if (!pCaps) return VK_ERROR_INITIALIZATION_FAILED;
    pCaps->minImageCount = 2;
    pCaps->maxImageCount = 8;
    pCaps->currentExtent.width = 0xFFFFFFFFU;
    pCaps->currentExtent.height = 0xFFFFFFFFU;
    pCaps->minImageExtent.width = 1;
    pCaps->minImageExtent.height = 1;
    pCaps->maxImageExtent.width = 16384;
    pCaps->maxImageExtent.height = 16384;
    {
        xcb_connection_t *xconn = NULL;
        xcb_window_t xwin = 0;
        if (wsi_surface_get_xcb(surface, &xconn, &xwin) && xcb_load()) {
            xcb_get_geometry_reply_local_t *g =
                g_xcb.get_geometry_reply(xconn, g_xcb.get_geometry(xconn, xwin), NULL);
            if (g) {
                uint32_t w = g->width ? g->width : 1;
                uint32_t h = g->height ? g->height : 1;
                pCaps->currentExtent.width = w;
                pCaps->currentExtent.height = h;
                pCaps->minImageExtent.width = w;
                pCaps->minImageExtent.height = h;
                pCaps->maxImageExtent.width = w;
                pCaps->maxImageExtent.height = h;
                free(g);
            }
        }
    }
    pCaps->maxImageArrayLayers = 1;
    pCaps->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    pCaps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    pCaps->supportedCompositeAlpha =
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    pCaps->supportedUsageFlags =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice physicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR *pSurfaceInfo,
    VkSurfaceCapabilities2KHR *pSurfaceCapabilities)
{
    if (!pSurfaceInfo || !pSurfaceCapabilities) return VK_ERROR_INITIALIZATION_FAILED;
    return wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR(
        physicalDevice, pSurfaceInfo->surface, &pSurfaceCapabilities->surfaceCapabilities);
}

static const VkSurfaceFormatKHR k_surface_formats[] = {
    { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_B8G8R8A8_SRGB,  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_R8G8B8A8_SRGB,  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
};

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pCount, VkSurfaceFormatKHR *pFormats)
{
    (void)physicalDevice;
    (void)surface;
    const uint32_t total = (uint32_t)(sizeof(k_surface_formats) / sizeof(k_surface_formats[0]));
    if (!pFormats) {
        *pCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = *pCount < total ? *pCount : total;
    for (uint32_t i = 0; i < n; i++) pFormats[i] = k_surface_formats[i];
    *pCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice physicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR *pSurfaceInfo,
    uint32_t *pCount, VkSurfaceFormat2KHR *pFormats)
{
    (void)physicalDevice;
    (void)pSurfaceInfo;
    const uint32_t total = (uint32_t)(sizeof(k_surface_formats) / sizeof(k_surface_formats[0]));
    if (!pFormats) {
        *pCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = *pCount < total ? *pCount : total;
    for (uint32_t i = 0; i < n; i++) {
        pFormats[i].sType = VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR;
        pFormats[i].pNext = NULL;
        pFormats[i].surfaceFormat = k_surface_formats[i];
    }
    *pCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static const VkPresentModeKHR k_present_modes[] = {
    VK_PRESENT_MODE_FIFO_KHR,
    VK_PRESENT_MODE_MAILBOX_KHR,
    VK_PRESENT_MODE_IMMEDIATE_KHR,
};

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pCount, VkPresentModeKHR *pModes)
{
    (void)physicalDevice;
    (void)surface;
    const uint32_t total = (uint32_t)(sizeof(k_present_modes) / sizeof(k_present_modes[0]));
    if (!pModes) {
        *pCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = *pCount < total ? *pCount : total;
    for (uint32_t i = 0; i < n; i++) pModes[i] = k_present_modes[i];
    *pCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

/* ---- Swapchain implementation ---- */
#define MAX_SWAPCHAIN_IMAGES 8

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    int dmabuf_fd;
    void *mapped;
    size_t mapped_size;
    struct wl_buffer *wl_buf;
    uint32_t xcb_pixmap;
    VkFence present_fence;
    int pending_present;
    int busy;
} wsi_image_t;

typedef struct {
    wsi_dev_t *dev;
    int is_x11;
    int swap_rb;
    int use_dri3;
    uint32_t present_serial;
    pthread_t x11_thread;
    pthread_mutex_t x11_lock;
    pthread_cond_t x11_cond;
    uint32_t x11_ring[16];
    uint32_t x11_head;
    uint32_t x11_tail;
    int x11_thread_started;
    int x11_stop;
    struct wl_display *display;
    struct wl_surface *surface;
    struct wl_event_queue *queue;
    struct wl_display *display_wrapper;
    struct wl_surface *surface_wrapper;
    struct wl_proxy *dmabuf;
    xcb_connection_t *xcb_conn;
    xcb_window_t xcb_win;
    uint32_t xcb_gc;
    uint8_t xcb_depth;
    int use_shm;
    uint32_t shm_seg;
    int shmid;
    void *shm_ptr;
    size_t shm_size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t fourcc;
    VkPresentModeKHR present_mode;
    uint32_t image_count;
    uint32_t next_index;
    wsi_image_t images[MAX_SWAPCHAIN_IMAGES];
    struct wl_callback *frame_cb;
    int frame_pending;
} wsi_swapchain_t;

/* Wayland registry listener */
static void reg_global(void *data, struct wl_registry *reg, uint32_t name,
                       const char *iface, uint32_t version)
{
    wsi_swapchain_t *sc = (wsi_swapchain_t *)data;
    if (strcmp(iface, "zwp_linux_dmabuf_v1") == 0 && !sc->dmabuf) {
        uint32_t bind_ver = version < 3 ? version : 3;
        sc->dmabuf = g_wl.proxy_marshal_flags(
            (struct wl_proxy *)reg, 0 /* bind */,
            &zwp_linux_dmabuf_v1_interface, bind_ver, 0,
            name, zwp_linux_dmabuf_v1_interface.name, bind_ver, NULL);
    }
}
static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}
static void (*const k_reg_listener[2])(void) = {
    (void (*)(void))reg_global,
    (void (*)(void))reg_global_remove,
};

/* wl_buffer.release listener */
static void buf_release(void *data, struct wl_buffer *buf) {
    (void)buf;
    wsi_image_t *img = (wsi_image_t *)data;
    img->busy = 0;
}
static void (*const k_buf_listener[1])(void) = {
    (void (*)(void))buf_release,
};

/* wl_callback.done listener */
static void frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    (void)time;
    wsi_swapchain_t *sc = (wsi_swapchain_t *)data;
    if (sc->frame_cb == cb) sc->frame_cb = NULL;
    g_wl.proxy_destroy((struct wl_proxy *)cb);
    sc->frame_pending = 0;
}
static void (*const k_frame_listener[1])(void) = {
    (void (*)(void))frame_done,
};

static uint32_t pick_mem_type(VkPhysicalDevice phys, uint32_t type_bits) {
    if (!g_wsi_hooks.get_phys_mem_props) return 0;
    VkPhysicalDeviceMemoryProperties mp;
    g_wsi_hooks.get_phys_mem_props(phys, &mp);
    /* Prefer DEVICE_LOCAL */
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            return i;
    }
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if (type_bits & (1u << i)) return i;
    }
    return 0;
}

static void x11_blit_image(wsi_swapchain_t *sc, wsi_image_t *img) {
    if (!sc || !img || !img->mapped || !sc->xcb_conn || !sc->xcb_gc) return;
    struct mustang_dma_buf_sync s_start = { MUSTANG_DMA_BUF_SYNC_START | MUSTANG_DMA_BUF_SYNC_READ };
    struct mustang_dma_buf_sync s_end   = { MUSTANG_DMA_BUF_SYNC_END   | MUSTANG_DMA_BUF_SYNC_READ };
    if (img->dmabuf_fd >= 0) ioctl(img->dmabuf_fd, MUSTANG_DMA_BUF_IOCTL_SYNC, &s_start);

    const uint8_t *src = (const uint8_t *)img->mapped;
    uint32_t row_bytes = sc->width * 4u;
    if (sc->use_shm && sc->shm_ptr) {
        uint8_t *dst = (uint8_t *)sc->shm_ptr;
        if (!sc->swap_rb) {
            if (sc->stride == row_bytes) {
                memcpy(dst, src, (size_t)row_bytes * sc->height);
            } else {
                for (uint32_t y = 0; y < sc->height; y++) {
                    memcpy(dst + (size_t)y * row_bytes, src + (size_t)y * sc->stride, row_bytes);
                }
            }
        } else {
            for (uint32_t y = 0; y < sc->height; y++) {
                const uint32_t *sp = (const uint32_t *)(src + (size_t)y * sc->stride);
                uint32_t *dp = (uint32_t *)(dst + (size_t)y * row_bytes);
                for (uint32_t x = 0; x < sc->width; x++) {
                    uint32_t v = sp[x];
                    dp[x] = (v & 0xFF00FF00u) | ((v & 0x00FF0000u) >> 16) | ((v & 0x000000FFu) << 16);
                }
            }
        }
        g_xcb.shm_put_image(sc->xcb_conn, sc->xcb_win, sc->xcb_gc,
                            (uint16_t)sc->width, (uint16_t)sc->height,
                            0, 0, (uint16_t)sc->width, (uint16_t)sc->height,
                            0, 0, sc->xcb_depth, 2 /* Z_PIXMAP */, 0, sc->shm_seg, 0);
    } else {
        uint32_t chunk_h = 32;
        uint8_t *tmp = malloc((size_t)row_bytes * chunk_h);
        if (tmp) {
            for (uint32_t y0 = 0; y0 < sc->height; y0 += chunk_h) {
                uint32_t h = sc->height - y0;
                if (h > chunk_h) h = chunk_h;
                for (uint32_t dy = 0; dy < h; dy++) {
                    const uint8_t *sr = src + (size_t)(y0 + dy) * sc->stride;
                    uint8_t *dr = tmp + (size_t)dy * row_bytes;
                    if (!sc->swap_rb) {
                        memcpy(dr, sr, row_bytes);
                    } else {
                        const uint32_t *sp = (const uint32_t *)sr;
                        uint32_t *dp = (uint32_t *)dr;
                        for (uint32_t x = 0; x < sc->width; x++) {
                            uint32_t v = sp[x];
                            dp[x] = (v & 0xFF00FF00u) | ((v & 0x00FF0000u) >> 16) | ((v & 0x000000FFu) << 16);
                        }
                    }
                }
                g_xcb.put_image(sc->xcb_conn, 2 /* Z_PIXMAP */, sc->xcb_win, sc->xcb_gc,
                                (uint16_t)sc->width, (uint16_t)h, 0, (int16_t)y0,
                                0, sc->xcb_depth, row_bytes * h, tmp);
            }
            free(tmp);
        }
    }
    if (img->dmabuf_fd >= 0) ioctl(img->dmabuf_fd, MUSTANG_DMA_BUF_IOCTL_SYNC, &s_end);
    g_xcb.flush(sc->xcb_conn);
}

static void *x11_present_worker(void *arg) {
    wsi_swapchain_t *sc = (wsi_swapchain_t *)arg;
    for (;;) {
        pthread_mutex_lock(&sc->x11_lock);
        while (sc->x11_head == sc->x11_tail && !sc->x11_stop) {
            pthread_cond_wait(&sc->x11_cond, &sc->x11_lock);
        }
        if (sc->x11_head == sc->x11_tail && sc->x11_stop) {
            pthread_mutex_unlock(&sc->x11_lock);
            break;
        }
        uint32_t idx = sc->x11_ring[sc->x11_head & 15u];
        sc->x11_head++;
        pthread_mutex_unlock(&sc->x11_lock);

        if (idx < sc->image_count) {
            wsi_image_t *img = &sc->images[idx];
            if (img->present_fence && sc->dev && sc->dev->WaitForFences && sc->dev->ResetFences) {
                sc->dev->WaitForFences(sc->dev->device, 1, &img->present_fence, VK_TRUE, 2000000000ULL);
                sc->dev->ResetFences(sc->dev->device, 1, &img->present_fence);
            }
            x11_blit_image(sc, img);
            pthread_mutex_lock(&sc->x11_lock);
            img->pending_present = 0;
            pthread_cond_broadcast(&sc->x11_cond);
            pthread_mutex_unlock(&sc->x11_lock);
        }
    }
    return NULL;
}

static void destroy_swapchain_resources(wsi_swapchain_t *sc) {
    if (!sc) return;
    if (sc->x11_thread_started) {
        pthread_mutex_lock(&sc->x11_lock);
        sc->x11_stop = 1;
        pthread_cond_broadcast(&sc->x11_cond);
        pthread_mutex_unlock(&sc->x11_lock);
        pthread_join(sc->x11_thread, NULL);
        pthread_cond_destroy(&sc->x11_cond);
        pthread_mutex_destroy(&sc->x11_lock);
        sc->x11_thread_started = 0;
    }
    if (sc->frame_cb) {
        g_wl.proxy_destroy((struct wl_proxy *)sc->frame_cb);
        sc->frame_cb = NULL;
    }
    for (uint32_t i = 0; i < sc->image_count; i++) {
        wsi_image_t *img = &sc->images[i];
        if (img->mapped && img->mapped != MAP_FAILED) {
            munmap(img->mapped, img->mapped_size);
            img->mapped = NULL;
            img->mapped_size = 0;
        }
        if (img->wl_buf) {
            g_wl.proxy_marshal_flags((struct wl_proxy *)img->wl_buf, 0 /* destroy */,
                                     NULL, g_wl.proxy_get_version((struct wl_proxy *)img->wl_buf),
                                     WL_MARSHAL_FLAG_DESTROY);
            img->wl_buf = NULL;
        }
        if (img->present_fence && sc->dev && sc->dev->DestroyFence) {
            sc->dev->DestroyFence(sc->dev->device, img->present_fence, NULL);
            img->present_fence = VK_NULL_HANDLE;
        }
        if (img->xcb_pixmap && sc->xcb_conn && g_xcb.ok && g_xcb.free_pixmap) {
            g_xcb.free_pixmap(sc->xcb_conn, img->xcb_pixmap);
            img->xcb_pixmap = 0;
        }
        if (img->image && sc->dev && sc->dev->DestroyImage) {
            sc->dev->DestroyImage(sc->dev->device, img->image, NULL);
            img->image = VK_NULL_HANDLE;
        }
        if (img->memory && sc->dev && sc->dev->FreeMemory) {
            sc->dev->FreeMemory(sc->dev->device, img->memory, NULL);
            img->memory = VK_NULL_HANDLE;
        }
        if (img->dmabuf_fd >= 0) {
            close(img->dmabuf_fd);
            img->dmabuf_fd = -1;
        }
    }
    if (sc->is_x11 && sc->xcb_conn && g_xcb.ok) {
        if (sc->use_shm && sc->shm_seg && g_xcb.shm_detach) {
            g_xcb.shm_detach(sc->xcb_conn, sc->shm_seg);
            sc->shm_seg = 0;
        }
        if (sc->xcb_gc) {
            g_xcb.free_gc(sc->xcb_conn, sc->xcb_gc);
            sc->xcb_gc = 0;
        }
        g_xcb.flush(sc->xcb_conn);
    }
    if (sc->shm_ptr && sc->shm_ptr != (void *)-1) {
        shmdt(sc->shm_ptr);
        sc->shm_ptr = NULL;
    }
    if (sc->shmid >= 0) {
        shmctl(sc->shmid, IPC_RMID, NULL);
        sc->shmid = -1;
    }
    if (sc->dmabuf) {
        g_wl.proxy_marshal_flags(sc->dmabuf, 0 /* destroy */, NULL,
                                 g_wl.proxy_get_version(sc->dmabuf), WL_MARSHAL_FLAG_DESTROY);
        sc->dmabuf = NULL;
    }
    if (sc->surface_wrapper) {
        g_wl.proxy_wrapper_destroy(sc->surface_wrapper);
        sc->surface_wrapper = NULL;
    }
    if (sc->display_wrapper) {
        g_wl.proxy_wrapper_destroy(sc->display_wrapper);
        sc->display_wrapper = NULL;
    }
    if (sc->queue) {
        g_wl.event_queue_destroy(sc->queue);
        sc->queue = NULL;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateSwapchainKHR(
    VkDevice device,
    const VkSwapchainCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSwapchainKHR *pSwapchain)
{
    (void)pAllocator;
    if (!pCreateInfo || !pSwapchain) return VK_ERROR_INITIALIZATION_FAILED;
    wsi_dev_t *dev = wsi_find_dev(device);
    if (!dev || !dev->CreateImage || !dev->AllocateMemory || !dev->BindImageMemory)
        return VK_ERROR_INITIALIZATION_FAILED;

    const VkIcdSurfaceBase *base = (const VkIcdSurfaceBase *)(uintptr_t)pCreateInfo->surface;
    if (!base) return VK_ERROR_SURFACE_LOST_KHR;
    int is_x11 = (base->platform == VK_ICD_WSI_PLATFORM_XCB || base->platform == VK_ICD_WSI_PLATFORM_XLIB);
    if (is_x11) {
        if (!xcb_load()) return VK_ERROR_INITIALIZATION_FAILED;
    } else {
        if (!wl_load()) return VK_ERROR_INITIALIZATION_FAILED;
    }

    wsi_swapchain_t *sc = calloc(1, sizeof(*sc));
    if (!sc) return VK_ERROR_OUT_OF_HOST_MEMORY;
    sc->shmid = -1;
    for (int i = 0; i < MAX_SWAPCHAIN_IMAGES; i++) sc->images[i].dmabuf_fd = -1;

    sc->dev = dev;
    sc->is_x11 = is_x11;
    sc->swap_rb = (pCreateInfo->imageFormat == VK_FORMAT_R8G8B8A8_UNORM ||
                   pCreateInfo->imageFormat == VK_FORMAT_R8G8B8A8_SRGB) ? 1 : 0;
    sc->width = pCreateInfo->imageExtent.width ? pCreateInfo->imageExtent.width : 1;
    sc->height = pCreateInfo->imageExtent.height ? pCreateInfo->imageExtent.height : 1;
    sc->stride = (sc->width * 4u + 255u) & ~255u;
    sc->fourcc = vk_format_to_fourcc(pCreateInfo->imageFormat, pCreateInfo->compositeAlpha);
    sc->present_mode = pCreateInfo->presentMode;

    uint32_t cnt = pCreateInfo->minImageCount;
    if (cnt < 3) cnt = 3;
    if (cnt > MAX_SWAPCHAIN_IMAGES) cnt = MAX_SWAPCHAIN_IMAGES;
    sc->image_count = cnt;

    if (is_x11) {
        if (!wsi_surface_get_xcb(pCreateInfo->surface, &sc->xcb_conn, &sc->xcb_win)) goto fail;
        xcb_get_geometry_reply_local_t *g =
            g_xcb.get_geometry_reply(sc->xcb_conn, g_xcb.get_geometry(sc->xcb_conn, sc->xcb_win), NULL);
        sc->xcb_depth = 24;
        if (g) {
            if (g->depth) sc->xcb_depth = g->depth;
            if (!pCreateInfo->imageExtent.width && g->width) sc->width = g->width;
            if (!pCreateInfo->imageExtent.height && g->height) sc->height = g->height;
            free(g);
        }
        sc->stride = (sc->width * 4u + 255u) & ~255u;
        sc->xcb_gc = g_xcb.generate_id(sc->xcb_conn);
        g_xcb.create_gc(sc->xcb_conn, sc->xcb_gc, sc->xcb_win, 0, NULL);

        const char *dri3_env = getenv("PVR_WSI_X11_DRI3");
        int allow_dri3 = (dri3_env && dri3_env[0] == '1' && dri3_env[1] == '\0');
        if (allow_dri3 && g_xcb.dri3_ok && !sc->swap_rb) {
            xcb_ext_version_reply_local_t *dr = g_xcb.dri3_query_version_reply(
                sc->xcb_conn, g_xcb.dri3_query_version(sc->xcb_conn, 1, 2), NULL);
            xcb_ext_version_reply_local_t *pr = g_xcb.present_query_version_reply(
                sc->xcb_conn, g_xcb.present_query_version(sc->xcb_conn, 1, 2), NULL);
            if (dr && pr && (dr->major_version > 1 || (dr->major_version == 1 && dr->minor_version >= 2))) {
                sc->use_dri3 = 1;
            }
            if (dr) free(dr);
            if (pr) free(pr);
        }

        if (!sc->use_dri3 && g_xcb.shm_ok) {
            void *sv = g_xcb.shm_query_version_reply(sc->xcb_conn, g_xcb.shm_query_version(sc->xcb_conn), NULL);
            if (sv) {
                free(sv);
                size_t ssz = (size_t)sc->width * (size_t)sc->height * 4u;
                int id = shmget(IPC_PRIVATE, ssz, IPC_CREAT | 0666);
                if (id >= 0) {
                    void *ptr = shmat(id, NULL, 0);
                    if (ptr && ptr != (void *)-1) {
                        uint32_t seg = g_xcb.generate_id(sc->xcb_conn);
                        g_xcb.shm_attach(sc->xcb_conn, seg, (uint32_t)id, 0);
                        g_xcb.flush(sc->xcb_conn);
                        void *sync_r = g_xcb.get_input_focus_reply(sc->xcb_conn, g_xcb.get_input_focus(sc->xcb_conn), NULL);
                        if (sync_r) free(sync_r);
                        shmctl(id, IPC_RMID, NULL);
                        sc->shmid = -1;
                        sc->shm_ptr = ptr;
                        sc->shm_size = ssz;
                        sc->shm_seg = seg;
                        sc->use_shm = 1;
                    } else {
                        shmctl(id, IPC_RMID, NULL);
                    }
                }
            }
        }
    } else {
        const VkIcdSurfaceWayland *surf = (const VkIcdSurfaceWayland *)base;
        if (!surf->display || !surf->surface) goto fail;
        sc->display = surf->display;
        sc->surface = surf->surface;

        /* Private Wayland event queue & wrappers so we never interfere with app's main queue */
        sc->queue = g_wl.display_create_queue(sc->display);
        if (!sc->queue) goto fail;
        sc->display_wrapper = g_wl.proxy_create_wrapper(sc->display);
        sc->surface_wrapper = g_wl.proxy_create_wrapper(sc->surface);
        if (!sc->display_wrapper || !sc->surface_wrapper) goto fail;
        g_wl.proxy_set_queue((struct wl_proxy *)sc->display_wrapper, sc->queue);
        g_wl.proxy_set_queue((struct wl_proxy *)sc->surface_wrapper, sc->queue);

        /* Discover zwp_linux_dmabuf_v1 */
        struct wl_proxy *reg = g_wl.proxy_marshal_flags(
            (struct wl_proxy *)sc->display_wrapper, 1 /* get_registry */,
            g_wl.wl_registry_interface, 1, 0, NULL);
        if (!reg) goto fail;
        g_wl.proxy_add_listener(reg, (void (**)(void))k_reg_listener, sc);
        g_wl.display_roundtrip_queue(sc->display, sc->queue);
        g_wl.proxy_destroy(reg);
        if (!sc->dmabuf) {
            fprintf(stderr, "[pvr_wsi] compositor did not advertise zwp_linux_dmabuf_v1\n");
            goto fail;
        }
    }

    size_t img_size = (size_t)sc->stride * (size_t)sc->height;
    img_size = (img_size + 4095u) & ~4095u;

    for (uint32_t i = 0; i < sc->image_count; i++) {
        wsi_image_t *img = &sc->images[i];
        img->dmabuf_fd = alloc_dmabuf(img_size, (is_x11 && !sc->use_dri3) ? 1 : 0);
        if (img->dmabuf_fd < 0) goto fail;

        VkSubresourceLayout plane = {0};
        plane.offset = 0;
        plane.size = img_size;
        plane.rowPitch = sc->stride;

        VkImageDrmFormatModifierExplicitCreateInfoEXT mod_ci = {0};
        mod_ci.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT;
        mod_ci.drmFormatModifier = 0ULL; /* DRM_FORMAT_MOD_LINEAR */
        mod_ci.drmFormatModifierPlaneCount = 1;
        mod_ci.pPlaneLayouts = &plane;

        VkExternalMemoryImageCreateInfo ext_ci = {0};
        ext_ci.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
        ext_ci.pNext = &mod_ci;
        ext_ci.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

        VkImageCreateInfo ici = {0};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.pNext = &ext_ci;
        if (pCreateInfo->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR)
            ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = pCreateInfo->imageFormat;
        ici.extent.width = sc->width;
        ici.extent.height = sc->height;
        ici.extent.depth = 1;
        ici.mipLevels = 1;
        ici.arrayLayers = pCreateInfo->imageArrayLayers ? pCreateInfo->imageArrayLayers : 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
        ici.usage = pCreateInfo->imageUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = pCreateInfo->imageSharingMode;
        ici.queueFamilyIndexCount = pCreateInfo->queueFamilyIndexCount;
        ici.pQueueFamilyIndices = pCreateInfo->pQueueFamilyIndices;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkResult r = dev->CreateImage(device, &ici, NULL, &img->image);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "[pvr_wsi] CreateImage(%ux%u fmt=%d) failed: %d\n",
                    sc->width, sc->height, pCreateInfo->imageFormat, r);
            goto fail;
        }

        VkMemoryRequirements mr = {0};
        dev->GetImageMemoryRequirements(device, img->image, &mr);

        uint32_t type_bits = mr.memoryTypeBits;
        if (dev->GetMemoryFdPropertiesKHR) {
            VkMemoryFdPropertiesKHR fdp = {0};
            fdp.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR;
            if (dev->GetMemoryFdPropertiesKHR(device,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                    img->dmabuf_fd, &fdp) == VK_SUCCESS && fdp.memoryTypeBits) {
                uint32_t common = type_bits & fdp.memoryTypeBits;
                if (common) type_bits = common;
            }
        }

        int dup_fd = dup(img->dmabuf_fd);
        if (dup_fd < 0) goto fail;

        VkMemoryDedicatedAllocateInfo ded_ai = {0};
        ded_ai.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
        ded_ai.image = img->image;

        VkImportMemoryFdInfoKHR imp_ai = {0};
        imp_ai.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
        imp_ai.pNext = &ded_ai;
        imp_ai.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        imp_ai.fd = dup_fd;

        VkMemoryAllocateInfo mai = {0};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.pNext = &imp_ai;
        mai.allocationSize = img_size > mr.size ? img_size : mr.size;
        mai.memoryTypeIndex = pick_mem_type(dev->phys, type_bits);

        r = dev->AllocateMemory(device, &mai, NULL, &img->memory);
        if (r != VK_SUCCESS) {
            close(dup_fd);
            fprintf(stderr, "[pvr_wsi] AllocateMemory(dmabuf) failed: %d\n", r);
            goto fail;
        }

        r = dev->BindImageMemory(device, img->image, img->memory, 0);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "[pvr_wsi] BindImageMemory failed: %d\n", r);
            goto fail;
        }

        if (is_x11) {
            if (sc->use_dri3) {
                int32_t pfd = dup(img->dmabuf_fd);
                if (pfd >= 0) {
                    uint32_t pix = g_xcb.generate_id(sc->xcb_conn);
                    xcb_void_cookie_local_t ck = g_xcb.dri3_pixmap_from_buffers_checked(
                        sc->xcb_conn, pix, sc->xcb_win, 1,
                        (uint16_t)sc->width, (uint16_t)sc->height,
                        sc->stride, 0, 0, 0, 0, 0, 0, 0,
                        sc->xcb_depth, 32, 0ULL, &pfd);
                    void *err = g_xcb.request_check(sc->xcb_conn, ck);
                    if (!err) {
                        img->xcb_pixmap = pix;
                    } else {
                        free(err);
                        fprintf(stderr, "[pvr_wsi] DRI3 pixmap_from_buffers failed (%ux%u depth=%u), falling back to XShm\n",
                                sc->width, sc->height, sc->xcb_depth);
                        sc->use_dri3 = 0;
                    }
                } else {
                    sc->use_dri3 = 0;
                }
            }
            if (!sc->use_dri3) {
                img->mapped = mmap(NULL, img_size, PROT_READ, MAP_SHARED, img->dmabuf_fd, 0);
                if (!img->mapped || img->mapped == MAP_FAILED) {
                    fprintf(stderr, "[pvr_wsi] mmap(dmabuf_fd, %zu) failed: %s\n", img_size, strerror(errno));
                    img->mapped = NULL;
                    goto fail;
                }
                img->mapped_size = img_size;
            }
            img->busy = 0;
        } else {
            /* Create wl_buffer synchronously via zwp_linux_buffer_params_v1.create_immed */
            struct wl_proxy *params = g_wl.proxy_marshal_flags(
                sc->dmabuf, 1 /* create_params */,
                &zwp_linux_buffer_params_v1_interface,
                g_wl.proxy_get_version(sc->dmabuf), 0, NULL);
            if (!params) goto fail;

            g_wl.proxy_marshal_flags(params, 1 /* add */, NULL,
                                     g_wl.proxy_get_version(params), 0,
                                     img->dmabuf_fd, 0u, 0u, sc->stride, 0u, 0u);
            img->wl_buf = (struct wl_buffer *)g_wl.proxy_marshal_flags(
                params, 3 /* create_immed */,
                g_wl.wl_buffer_interface, 1, 0,
                NULL, (int32_t)sc->width, (int32_t)sc->height, sc->fourcc, 0u);
            g_wl.proxy_marshal_flags(params, 0 /* destroy */, NULL,
                                     g_wl.proxy_get_version(params), WL_MARSHAL_FLAG_DESTROY);
            if (!img->wl_buf) goto fail;

            g_wl.proxy_set_queue((struct wl_proxy *)img->wl_buf, sc->queue);
            g_wl.proxy_add_listener((struct wl_proxy *)img->wl_buf, (void (**)(void))k_buf_listener, img);
            img->busy = 0;
        }
    }

    if (is_x11 && sc->use_dri3) {
        fprintf(stderr, "[pvr_wsi] X11 DRI3+Present zero-copy active (%ux%u x %u)\n",
                sc->width, sc->height, sc->image_count);
    } else if (is_x11 && !sc->use_dri3 && dev->CreateFence && dev->DestroyFence &&
               dev->WaitForFences && dev->ResetFences && g_wsi_hooks.real_queue_submit) {
        int all_fences = 1;
        VkFenceCreateInfo fci = {0};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        for (uint32_t i = 0; i < sc->image_count; i++) {
            if (dev->CreateFence(device, &fci, NULL, &sc->images[i].present_fence) != VK_SUCCESS) {
                all_fences = 0;
                break;
            }
        }
        if (all_fences) {
            pthread_mutex_init(&sc->x11_lock, NULL);
            pthread_cond_init(&sc->x11_cond, NULL);
            if (pthread_create(&sc->x11_thread, NULL, x11_present_worker, sc) == 0) {
                sc->x11_thread_started = 1;
            } else {
                pthread_cond_destroy(&sc->x11_cond);
                pthread_mutex_destroy(&sc->x11_lock);
            }
        }
    }
    *pSwapchain = (VkSwapchainKHR)(uintptr_t)sc;
    return VK_SUCCESS;

fail:
    destroy_swapchain_resources(sc);
    free(sc);
    return VK_ERROR_INITIALIZATION_FAILED;
}

VKAPI_ATTR void VKAPI_CALL wsi_DestroySwapchainKHR(
    VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *pAllocator)
{
    (void)device;
    (void)pAllocator;
    if (!swapchain) return;
    wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)swapchain;
    if (sc->dev && sc->dev->QueueWaitIdle && sc->dev->queue) {
        sc->dev->QueueWaitIdle(sc->dev->queue);
    }
    destroy_swapchain_resources(sc);
    free(sc);
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_GetSwapchainImagesKHR(
    VkDevice device, VkSwapchainKHR swapchain,
    uint32_t *pCount, VkImage *pImages)
{
    (void)device;
    wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)swapchain;
    if (!sc || !pCount) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pImages) {
        *pCount = sc->image_count;
        return VK_SUCCESS;
    }
    uint32_t n = *pCount < sc->image_count ? *pCount : sc->image_count;
    for (uint32_t i = 0; i < n; i++) pImages[i] = sc->images[i].image;
    *pCount = n;
    return n < sc->image_count ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_AcquireNextImageKHR(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, uint32_t *pImageIndex)
{
    (void)device;
    (void)timeout;
    wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)swapchain;
    if (!sc || !pImageIndex) return VK_ERROR_INITIALIZATION_FAILED;

    int chosen = -1;
    if (sc->is_x11) {
        chosen = (int)(sc->next_index % sc->image_count);
        if (sc->x11_thread_started) {
            pthread_mutex_lock(&sc->x11_lock);
            while (sc->images[chosen].pending_present) {
                pthread_cond_wait(&sc->x11_cond, &sc->x11_lock);
            }
            pthread_mutex_unlock(&sc->x11_lock);
        }
    } else {
        g_wl.display_dispatch_queue_pending(sc->display, sc->queue);
        for (int tries = 0; tries < 20 && chosen < 0; tries++) {
            for (uint32_t k = 0; k < sc->image_count; k++) {
                uint32_t idx = (sc->next_index + k) % sc->image_count;
                if (!sc->images[idx].busy) {
                    chosen = (int)idx;
                    break;
                }
            }
            if (chosen < 0) {
                if (g_wl.display_dispatch_queue(sc->display, sc->queue) < 0)
                    break;
            }
        }
        if (chosen < 0) chosen = (int)(sc->next_index % sc->image_count);
    }
    sc->next_index = ((uint32_t)chosen + 1u) % sc->image_count;
    *pImageIndex = (uint32_t)chosen;

    /* Signal acquire semaphore / fence via lightweight queue submit */
    if ((semaphore != VK_NULL_HANDLE || fence != VK_NULL_HANDLE) &&
        sc->dev && sc->dev->queue && sc->dev->QueueSubmit) {
        if (semaphore != VK_NULL_HANDLE) {
            VkSubmitInfo si = {0};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &semaphore;
            sc->dev->QueueSubmit(sc->dev->queue, 1, &si, fence);
        } else {
            sc->dev->QueueSubmit(sc->dev->queue, 0, NULL, fence);
        }
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_AcquireNextImage2KHR(
    VkDevice device, const VkAcquireNextImageInfoKHR *pAcquireInfo, uint32_t *pImageIndex)
{
    if (!pAcquireInfo) return VK_ERROR_INITIALIZATION_FAILED;
    return wsi_AcquireNextImageKHR(device, pAcquireInfo->swapchain, pAcquireInfo->timeout,
                                   pAcquireInfo->semaphore, pAcquireInfo->fence, pImageIndex);
}

struct mustang_dma_buf_import_sync_file {
    uint32_t flags;
    int32_t fd;
};
#define MUSTANG_DMA_BUF_SYNC_WRITE 2u
#define MUSTANG_DMA_BUF_IOCTL_IMPORT_SYNC_FILE 0x40086203UL

static int wsi_async_present_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *e = getenv("PVR_WSI_ASYNC_PRESENT");
        enabled = (e && e[0] == '0' && e[1] == '\0') ? 0 : 1;
    }
    return enabled;
}

VKAPI_ATTR VkResult VKAPI_CALL wsi_QueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
    if (!pPresentInfo || pPresentInfo->swapchainCount == 0) return VK_SUCCESS;

    /* Try zero-wait async sync_file export -> DMA_BUF_IOCTL_IMPORT_SYNC_FILE (Wayland + X11 DRI3) */
    int synced_async = 0;
    int all_zero_copy = 1;
    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
        wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)pPresentInfo->pSwapchains[i];
        if (sc && sc->is_x11 && !sc->use_dri3) { all_zero_copy = 0; break; }
    }
    wsi_swapchain_t *sc0 = (wsi_swapchain_t *)(uintptr_t)pPresentInfo->pSwapchains[0];
    wsi_dev_t *dev0 = sc0 ? sc0->dev : NULL;

    /* Fast path: async X11 XShm present worker (non-blocking QueuePresentKHR, full CPU/GPU/XShm overlap) */
    if (pPresentInfo->swapchainCount == 1 && sc0 && sc0->is_x11 && !sc0->use_dri3 &&
        sc0->x11_thread_started && g_wsi_hooks.real_queue_submit) {
        uint32_t idx = pPresentInfo->pImageIndices[0];
        if (idx >= sc0->image_count) {
            if (pPresentInfo->pResults) pPresentInfo->pResults[0] = VK_ERROR_OUT_OF_DATE_KHR;
            return VK_ERROR_OUT_OF_DATE_KHR;
        }
        wsi_image_t *img = &sc0->images[idx];
        pthread_mutex_lock(&sc0->x11_lock);
        while (img->pending_present || (sc0->x11_tail - sc0->x11_head) >= 15u) {
            pthread_cond_wait(&sc0->x11_cond, &sc0->x11_lock);
        }
        pthread_mutex_unlock(&sc0->x11_lock);

        VkResult sr;
        if (pPresentInfo->waitSemaphoreCount > 0) {
            VkPipelineStageFlags stages[16];
            uint32_t wc = pPresentInfo->waitSemaphoreCount;
            if (wc > 16) wc = 16;
            for (uint32_t i = 0; i < wc; i++) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkSubmitInfo si = {0};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount = wc;
            si.pWaitSemaphores = pPresentInfo->pWaitSemaphores;
            si.pWaitDstStageMask = stages;
            sr = g_wsi_hooks.real_queue_submit(queue, 1, &si, img->present_fence);
        } else {
            sr = g_wsi_hooks.real_queue_submit(queue, 0, NULL, img->present_fence);
        }
        if (sr == VK_SUCCESS) {
            pthread_mutex_lock(&sc0->x11_lock);
            img->pending_present = 1;
            sc0->x11_ring[sc0->x11_tail & 15u] = idx;
            sc0->x11_tail++;
            pthread_cond_signal(&sc0->x11_cond);
            pthread_mutex_unlock(&sc0->x11_lock);
            if (pPresentInfo->pResults) pPresentInfo->pResults[0] = VK_SUCCESS;
            return VK_SUCCESS;
        }
    }

    if (all_zero_copy && wsi_async_present_enabled() && dev0 && dev0->CreateFence && dev0->DestroyFence &&
        dev0->GetFenceFdKHR && g_wsi_hooks.real_queue_submit) {
        VkExportFenceCreateInfo efci = {0};
        efci.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO;
        efci.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
        VkFenceCreateInfo fci = {0};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.pNext = &efci;
        VkFence fence = VK_NULL_HANDLE;
        if (dev0->CreateFence(dev0->device, &fci, NULL, &fence) == VK_SUCCESS && fence != VK_NULL_HANDLE) {
            VkResult sr;
            if (pPresentInfo->waitSemaphoreCount > 0) {
                VkPipelineStageFlags stages[16];
                uint32_t wc = pPresentInfo->waitSemaphoreCount;
                if (wc > 16) wc = 16;
                for (uint32_t i = 0; i < wc; i++) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                VkSubmitInfo si = {0};
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.waitSemaphoreCount = wc;
                si.pWaitSemaphores = pPresentInfo->pWaitSemaphores;
                si.pWaitDstStageMask = stages;
                sr = g_wsi_hooks.real_queue_submit(queue, 1, &si, fence);
            } else {
                sr = g_wsi_hooks.real_queue_submit(queue, 0, NULL, fence);
            }
            if (sr == VK_SUCCESS) {
                VkFenceGetFdInfoKHR gfi = {0};
                gfi.sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR;
                gfi.fence = fence;
                gfi.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
                int sync_fd = -1;
                if (dev0->GetFenceFdKHR(dev0->device, &gfi, &sync_fd) == VK_SUCCESS && sync_fd >= 0) {
                    int all_ok = 1;
                    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
                        wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)pPresentInfo->pSwapchains[i];
                        uint32_t idx = pPresentInfo->pImageIndices[i];
                        if (sc && idx < sc->image_count && sc->images[idx].dmabuf_fd >= 0) {
                            struct mustang_dma_buf_import_sync_file imp = {
                                .flags = MUSTANG_DMA_BUF_SYNC_WRITE,
                                .fd = sync_fd,
                            };
                            if (ioctl(sc->images[idx].dmabuf_fd, MUSTANG_DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &imp) < 0) {
                                all_ok = 0;
                            }
                        }
                    }
                    close(sync_fd);
                    synced_async = all_ok;
                }
            }
            dev0->DestroyFence(dev0->device, fence, NULL);
        }
    }

    if (!synced_async) {
        /* Prefer waiting only on this frame's fence instead of draining the whole queue via QueueWaitIdle */
        int fenced = 0;
        if (dev0 && dev0->CreateFence && dev0->DestroyFence && dev0->WaitForFences &&
            g_wsi_hooks.real_queue_submit) {
            VkFenceCreateInfo fci = {0};
            fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            VkFence fence = VK_NULL_HANDLE;
            if (dev0->CreateFence(dev0->device, &fci, NULL, &fence) == VK_SUCCESS && fence != VK_NULL_HANDLE) {
                VkResult sr;
                if (pPresentInfo->waitSemaphoreCount > 0) {
                    VkPipelineStageFlags stages[16];
                    uint32_t wc = pPresentInfo->waitSemaphoreCount;
                    if (wc > 16) wc = 16;
                    for (uint32_t i = 0; i < wc; i++) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                    VkSubmitInfo si = {0};
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.waitSemaphoreCount = wc;
                    si.pWaitSemaphores = pPresentInfo->pWaitSemaphores;
                    si.pWaitDstStageMask = stages;
                    sr = g_wsi_hooks.real_queue_submit(queue, 1, &si, fence);
                } else {
                    sr = g_wsi_hooks.real_queue_submit(queue, 0, NULL, fence);
                }
                if (sr == VK_SUCCESS) {
                    dev0->WaitForFences(dev0->device, 1, &fence, VK_TRUE, 2000000000ULL);
                    fenced = 1;
                }
                dev0->DestroyFence(dev0->device, fence, NULL);
            }
        }
        if (!fenced) {
            /* Fallback: drain wait semaphores & wait idle */
            if (pPresentInfo->waitSemaphoreCount > 0 && g_wsi_hooks.real_queue_submit) {
                VkPipelineStageFlags stages[16];
                uint32_t wc = pPresentInfo->waitSemaphoreCount;
                if (wc > 16) wc = 16;
                for (uint32_t i = 0; i < wc; i++) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                VkSubmitInfo si = {0};
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.waitSemaphoreCount = wc;
                si.pWaitSemaphores = pPresentInfo->pWaitSemaphores;
                si.pWaitDstStageMask = stages;
                g_wsi_hooks.real_queue_submit(queue, 1, &si, VK_NULL_HANDLE);
            }
            if (g_wsi_hooks.real_queue_wait_idle) {
                g_wsi_hooks.real_queue_wait_idle(queue);
            }
        }
    }

    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
        wsi_swapchain_t *sc = (wsi_swapchain_t *)(uintptr_t)pPresentInfo->pSwapchains[i];
        uint32_t idx = pPresentInfo->pImageIndices[i];
        if (!sc || idx >= sc->image_count) {
            if (pPresentInfo->pResults) pPresentInfo->pResults[i] = VK_ERROR_OUT_OF_DATE_KHR;
            continue;
        }
        wsi_image_t *img = &sc->images[idx];
        if (sc->is_x11) {
            if (sc->use_dri3 && img->xcb_pixmap && sc->xcb_conn && g_xcb.present_pixmap) {
                g_xcb.present_pixmap(sc->xcb_conn, sc->xcb_win, img->xcb_pixmap,
                                     ++sc->present_serial, 0, 0, 0, 0, 0, 0, 0,
                                     1 /* XCB_PRESENT_OPTION_ASYNC */, 0, 0, 0, 0, NULL);
                g_xcb.flush(sc->xcb_conn);
                if (pPresentInfo->pResults) pPresentInfo->pResults[i] = VK_SUCCESS;
                continue;
            }
            x11_blit_image(sc, img);
            if (pPresentInfo->pResults) pPresentInfo->pResults[i] = VK_SUCCESS;
            continue;
        }

        /* Pace FIFO presentation with wl_surface.frame callback */
        if (sc->present_mode == VK_PRESENT_MODE_FIFO_KHR && sc->frame_pending) {
            g_wl.display_dispatch_queue_pending(sc->display, sc->queue);
            int guard = 0;
            while (sc->frame_pending && guard++ < 4) {
                if (g_wl.display_dispatch_queue(sc->display, sc->queue) < 0) break;
            }
        }

        img->busy = 1;

        uint32_t sver = g_wl.proxy_get_version((struct wl_proxy *)sc->surface_wrapper);
        /* wl_surface.attach(buffer, 0, 0) */
        g_wl.proxy_marshal_flags((struct wl_proxy *)sc->surface_wrapper, 1 /* attach */,
                                 NULL, sver, 0, img->wl_buf, 0, 0);
        /* wl_surface.damage_buffer(0, 0, w, h) if v4+, else damage */
        if (sver >= 4) {
            g_wl.proxy_marshal_flags((struct wl_proxy *)sc->surface_wrapper, 9 /* damage_buffer */,
                                     NULL, sver, 0, 0, 0, (int32_t)sc->width, (int32_t)sc->height);
        } else {
            g_wl.proxy_marshal_flags((struct wl_proxy *)sc->surface_wrapper, 2 /* damage */,
                                     NULL, sver, 0, 0, 0, (int32_t)sc->width, (int32_t)sc->height);
        }

        if (sc->present_mode == VK_PRESENT_MODE_FIFO_KHR && !sc->frame_cb) {
            sc->frame_cb = (struct wl_callback *)g_wl.proxy_marshal_flags(
                (struct wl_proxy *)sc->surface_wrapper, 3 /* frame */,
                g_wl.wl_callback_interface, 1, 0, NULL);
            if (sc->frame_cb) {
                g_wl.proxy_set_queue((struct wl_proxy *)sc->frame_cb, sc->queue);
                g_wl.proxy_add_listener((struct wl_proxy *)sc->frame_cb,
                                        (void (**)(void))k_frame_listener, sc);
                sc->frame_pending = 1;
            }
        }

        /* wl_surface.commit() */
        g_wl.proxy_marshal_flags((struct wl_proxy *)sc->surface_wrapper, 6 /* commit */,
                                 NULL, sver, 0);
        g_wl.display_flush(sc->display);

        if (pPresentInfo->pResults) pPresentInfo->pResults[i] = VK_SUCCESS;
    }
    return VK_SUCCESS;
}
