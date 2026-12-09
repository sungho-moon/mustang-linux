#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR 1
#define VK_USE_PLATFORM_XCB_KHR 1
#define VK_USE_PLATFORM_XLIB_KHR 1
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <vulkan/vulkan.h>
#include "bcn_emu.h"

#define PVR_DRM_IOCTL_MODE_CREATE_DUMB  0xC02064B2UL
#define PVR_DRM_IOCTL_MODE_DESTROY_DUMB 0xC00464B4UL
#define PVR_DRM_IOCTL_PRIME_HANDLE_TO_FD 0xC00C642DUL

struct pvr_drm_mode_create_dumb {
    uint32_t height, width, bpp, flags;
    uint32_t handle, pitch;
    uint64_t size;
};
struct pvr_drm_mode_destroy_dumb { uint32_t handle; };
struct pvr_drm_prime_handle { uint32_t handle, flags; int32_t fd; };

#define PVR_DMA_BUF_SYNC_WRITE (1U << 1)
struct pvr_dma_buf_import_sync_file {
    uint32_t flags;
    int32_t fd;
};
#define PVR_DMA_BUF_IOCTL_IMPORT_SYNC_FILE 0x40086203UL

/* ---- Wayland WSI declarations (from wayland_wsi.c) ---- */
typedef struct {
    PFN_vkGetDeviceProcAddr get_dev_proc;
    PFN_vkGetPhysicalDeviceMemoryProperties get_phys_mem_props;
    PFN_vkQueueSubmit real_queue_submit;
    PFN_vkQueueWaitIdle real_queue_wait_idle;
} wsi_hooks_t;

wsi_hooks_t g_wsi_hooks = {0};

extern void wsi_register_device(VkPhysicalDevice phys, VkDevice device, PFN_vkGetDeviceProcAddr gdpa);
extern void wsi_unregister_device(VkDevice device);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateWaylandSurfaceKHR(
    VkInstance, const VkWaylandSurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateXcbSurfaceKHR(
    VkInstance, const VkXcbSurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateXlibSurfaceKHR(
    VkInstance, const VkXlibSurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *);
extern VKAPI_ATTR void VKAPI_CALL wsi_DestroySurfaceKHR(
    VkInstance, VkSurfaceKHR, const VkAllocationCallbacks *);
extern VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceWaylandPresentationSupportKHR(
    VkPhysicalDevice, uint32_t, struct wl_display *);
extern VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceXcbPresentationSupportKHR(
    VkPhysicalDevice, uint32_t, xcb_connection_t *, xcb_visualid_t);
extern VKAPI_ATTR VkBool32 VKAPI_CALL wsi_GetPhysicalDeviceXlibPresentationSupportKHR(
    VkPhysicalDevice, uint32_t, Display *, VisualID);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR *, VkSurfaceCapabilities2KHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t *, VkSurfaceFormatKHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR *, uint32_t *, VkSurfaceFormat2KHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t *, VkPresentModeKHR *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateSwapchainKHR(
    VkDevice, const VkSwapchainCreateInfoKHR *, const VkAllocationCallbacks *, VkSwapchainKHR *);
extern VKAPI_ATTR void VKAPI_CALL wsi_DestroySwapchainKHR(
    VkDevice, VkSwapchainKHR, const VkAllocationCallbacks *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_GetSwapchainImagesKHR(
    VkDevice, VkSwapchainKHR, uint32_t *, VkImage *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_AcquireNextImageKHR(
    VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_AcquireNextImage2KHR(
    VkDevice, const VkAcquireNextImageInfoKHR *, uint32_t *);
extern VKAPI_ATTR VkResult VKAPI_CALL wsi_QueuePresentKHR(
    VkQueue, const VkPresentInfoKHR *);

static void segv_trap(int sig, siginfo_t *si, void *uctx) {
    ucontext_t *uc = (ucontext_t *)uctx;
    unsigned long pc = (unsigned long)uc->uc_mcontext.pc;
    unsigned long lr = (unsigned long)uc->uc_mcontext.regs[30];
    void **tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    fprintf(stderr, "[pvr_icd] CRASH sig=%d si_addr=%p pc=0x%lx lr=0x%lx tp=%p tp[0]=%p x0=0x%lx x4=0x%lx\n",
            sig, si->si_addr, pc, lr, (void *)tp, tp ? tp[0] : NULL,
            (unsigned long)uc->uc_mcontext.regs[0], (unsigned long)uc->uc_mcontext.regs[4]);
    FILE *f = fopen("/proc/self/maps", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            unsigned long s, e;
            if (sscanf(line, "%lx-%lx", &s, &e) == 2 && ((pc >= s && pc < e) || (lr >= s && lr < e)))
                fprintf(stderr, "  MAP: %s", line);
        }
        fclose(f);
    }
    fflush(stderr);
    _exit(128 + sig);
}

extern void *android_dlopen(const char *filename, int flag);
extern void *android_dlsym(void *handle, const char *symbol);
extern char *android_dlerror(void);

#define RTLD_NOW 2

struct hw_module_t;
struct hw_device_t;
typedef struct hw_module_methods_t {
    int (*open)(const struct hw_module_t *module, const char *id, struct hw_device_t **device);
} hw_module_methods_t;
typedef struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char *id;
    const char *name;
    const char *author;
    struct hw_module_methods_t *methods;
    void *dso;
    uint64_t reserved[32 - 7];
} hw_module_t;
typedef struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t *module;
    uint64_t reserved[12];
    int (*close)(struct hw_device_t *device);
} hw_device_t;
typedef struct hwvulkan_device_t {
    struct hw_device_t common;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkCreateInstance CreateInstance;
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
} hwvulkan_device_t;

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static hwvulkan_device_t *g_vkdev = NULL;

static void init_pvr_hal(void) {
    if (getenv("PVR_ICD_TRAP")) {
        struct sigaction sa = {0};
        sa.sa_sigaction = segv_trap;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, NULL);
    }
    void **tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    void *saved_dtv = tp[0];
    const char *path = "/opt/mustang-android/vendor/lib64/hw/vulkan.powervr.so";
    void *h = android_dlopen(path, RTLD_NOW);
    if (tp[0] != saved_dtv) {
        fprintf(stderr, "[pvr_icd] WARNING: android_dlopen clobbered tp[0] %p -> %p, restoring!\n", saved_dtv, tp[0]);
        tp[0] = saved_dtv;
    }
    if (!h) {
        fprintf(stderr, "[mustang_pvr_icd] android_dlopen(%s) failed: %s\n", path, android_dlerror());
        return;
    }
    hw_module_t *hmi = (hw_module_t *)android_dlsym(h, "HMI");
    if (!hmi || !hmi->methods || !hmi->methods->open) {
        fprintf(stderr, "[mustang_pvr_icd] android_dlsym(HMI) failed\n");
        return;
    }
    hw_device_t *raw = NULL;
    int rc = hmi->methods->open(hmi, "vk0", &raw);
    if (tp[0] != saved_dtv) {
        fprintf(stderr, "[pvr_icd] WARNING: HMI->open clobbered tp[0] %p -> %p, restoring!\n", saved_dtv, tp[0]);
        tp[0] = saved_dtv;
    }
    if (rc != 0 || !raw) {
        fprintf(stderr, "[mustang_pvr_icd] HMI->open(vk0) failed: rc=%d\n", rc);
        return;
    }
    g_vkdev = (hwvulkan_device_t *)raw;
}

static int ensure_hal(void) {
    pthread_once(&g_once, init_pvr_hal);
    return g_vkdev != NULL;
}

static const VkExtensionProperties k_wsi_inst_exts[] = {
    { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_SURFACE_SPEC_VERSION },
    { VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_SPEC_VERSION },
    { VK_KHR_XCB_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_SPEC_VERSION },
    { VK_KHR_XLIB_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_SPEC_VERSION },
    { VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_KHR_GET_SURFACE_CAPABILITIES_2_SPEC_VERSION },
};

static int is_wsi_inst_ext(const char *name) {
    if (!name) return 0;
    for (size_t i = 0; i < sizeof(k_wsi_inst_exts) / sizeof(k_wsi_inst_exts[0]); i++) {
        if (strcmp(name, k_wsi_inst_exts[i].extensionName) == 0) return 1;
    }
    return 0;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_CreateInstance(
    const VkInstanceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance)
{
    if (!ensure_hal()) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pCreateInfo || pCreateInfo->enabledExtensionCount == 0) {
        return g_vkdev->CreateInstance(pCreateInfo, pAllocator, pInstance);
    }
    const char *filtered[128];
    uint32_t out_cnt = 0;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount && out_cnt < 128; i++) {
        const char *ext = pCreateInfo->ppEnabledExtensionNames[i];
        if (!is_wsi_inst_ext(ext)) filtered[out_cnt++] = ext;
    }
    VkInstanceCreateInfo ci = *pCreateInfo;
    ci.enabledExtensionCount = out_cnt;
    ci.ppEnabledExtensionNames = filtered;
    return g_vkdev->CreateInstance(&ci, pAllocator, pInstance);
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_EnumerateInstanceExtensionProperties(
    const char *pLayerName,
    uint32_t *pPropertyCount,
    VkExtensionProperties *pProperties)
{
    if (!ensure_hal()) return VK_ERROR_INITIALIZATION_FAILED;
    if (pLayerName != NULL) {
        return g_vkdev->EnumerateInstanceExtensionProperties(pLayerName, pPropertyCount, pProperties);
    }
    uint32_t real_cnt = 0;
    VkResult r = g_vkdev->EnumerateInstanceExtensionProperties(NULL, &real_cnt, NULL);
    if (r != VK_SUCCESS) return r;
    VkExtensionProperties *tmp = calloc(real_cnt + 8, sizeof(VkExtensionProperties));
    if (!tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    uint32_t got = real_cnt;
    r = g_vkdev->EnumerateInstanceExtensionProperties(NULL, &got, tmp);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) { free(tmp); return r; }
    uint32_t total = got;
    for (size_t i = 0; i < sizeof(k_wsi_inst_exts) / sizeof(k_wsi_inst_exts[0]); i++) {
        int exists = 0;
        for (uint32_t j = 0; j < total; j++) {
            if (strcmp(tmp[j].extensionName, k_wsi_inst_exts[i].extensionName) == 0) {
                exists = 1; break;
            }
        }
        if (!exists) tmp[total++] = k_wsi_inst_exts[i];
    }
    if (!pProperties) {
        *pPropertyCount = total;
        free(tmp);
        return VK_SUCCESS;
    }
    uint32_t n = *pPropertyCount < total ? *pPropertyCount : total;
    memcpy(pProperties, tmp, n * sizeof(VkExtensionProperties));
    *pPropertyCount = n;
    free(tmp);
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_EnumerateInstanceVersion(uint32_t *pApiVersion) {
    if (!ensure_hal()) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkEnumerateInstanceVersion fn =
        (PFN_vkEnumerateInstanceVersion)g_vkdev->GetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
    if (fn) return fn(pApiVersion);
    if (pApiVersion) *pApiVersion = VK_API_VERSION_1_3;
    return VK_SUCCESS;
}

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *pSupportedVersion) {
    if (!pSupportedVersion) return VK_ERROR_INCOMPATIBLE_DRIVER;
    if (*pSupportedVersion > 5) *pSupportedVersion = 5;
    return VK_SUCCESS;
}

static PFN_vkGetPhysicalDeviceFormatProperties g_real_GetFmtProps = NULL;
static PFN_vkGetPhysicalDeviceFormatProperties2 g_real_GetFmtProps2 = NULL;
static PFN_vkGetPhysicalDeviceImageFormatProperties g_real_GetImgFmtProps = NULL;
static PFN_vkGetPhysicalDeviceFeatures g_real_GetPhysFeatures = NULL;
static PFN_vkGetPhysicalDeviceFeatures2 g_real_GetPhysFeatures2 = NULL;
static PFN_vkGetPhysicalDeviceProperties g_real_GetPhysProps = NULL;
static PFN_vkGetPhysicalDeviceProperties2 g_real_GetPhysProps2 = NULL;
static PFN_vkGetPhysicalDeviceImageFormatProperties2 g_real_GetImgFmtProps2 = NULL;
static PFN_vkGetDeviceProcAddr g_real_GetDevProc = NULL;
static PFN_vkCreateImage g_real_CreateImage = NULL;
static PFN_vkDestroyImage g_real_DestroyImage = NULL;
static PFN_vkGetImageMemoryRequirements g_real_GetImgMemReq = NULL;
static PFN_vkGetImageMemoryRequirements2 g_real_GetImgMemReq2 = NULL;
static PFN_vkAllocateMemory g_real_AllocMem = NULL;
static PFN_vkFreeMemory g_real_FreeMem = NULL;
static PFN_vkGetMemoryFdKHR g_real_GetMemFd = NULL;
static PFN_vkBindImageMemory2 g_real_BindImgMem2 = NULL;
static PFN_vkBindImageMemory g_real_BindImgMem = NULL;
static PFN_vkQueueSubmit g_real_QueueSubmit = NULL;
static PFN_vkQueueSubmit2 g_real_QueueSubmit2 = NULL;
static PFN_vkQueueWaitIdle g_real_QueueWaitIdle = NULL;
static PFN_vkCreateFence g_real_CreateFence = NULL;
static PFN_vkDestroyFence g_real_DestroyFence = NULL;
static PFN_vkResetFences g_real_ResetFences = NULL;
static PFN_vkGetFenceFdKHR g_real_GetFenceFd = NULL;

#define EXT_IMG_MAX 1024
#define SYNC_FENCE_RING 4
static pthread_mutex_t g_ext_img_lock = PTHREAD_MUTEX_INITIALIZER;
static VkImage g_ext_imgs[EXT_IMG_MAX];
static uint8_t g_ext_img_rt[EXT_IMG_MAX];

typedef struct {
    VkDeviceMemory mem;
    VkImage img;
    int fd;
    uint8_t is_rt;
} ext_mem_entry_t;
static ext_mem_entry_t g_ext_mems[EXT_IMG_MAX];

static pthread_mutex_t g_sync_lock = PTHREAD_MUTEX_INITIALIZER;
static VkDevice g_sync_dev = VK_NULL_HANDLE;
static VkFence g_sync_fences[SYNC_FENCE_RING];
static uint32_t g_sync_fence_idx = 0;
static int g_sync_trace_cnt = 0;

static int g_sync_submit = -1;
static int g_sync_dmabuf = -1;
static int g_contig_export = -1;

static int contig_export_enabled(void) {
    if (g_contig_export < 0) {
        const char *e = getenv("PVR_ICD_CONTIG_EXPORT");
        g_contig_export = (e && e[0] == '1' && e[1] == '\0') ? 1 : 0;
    }
    return g_contig_export;
}

static int alloc_vs_drm_contig_dmabuf(VkDeviceSize size, VkDeviceSize *out_size) {
    int drm_fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (drm_fd < 0) return -1;
    struct pvr_drm_mode_create_dumb cd = {0};
    cd.width = 1024;
    cd.bpp = 32; /* pitch = 4096 bytes per row */
    cd.height = (uint32_t)((size + 4095ULL) / 4096ULL);
    if (cd.height == 0) cd.height = 1;
    if (ioctl(drm_fd, PVR_DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) {
        close(drm_fd);
        return -1;
    }
    struct pvr_drm_prime_handle ph = { cd.handle, O_RDWR | O_CLOEXEC, -1 };
    int pr = ioctl(drm_fd, PVR_DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph);
    struct pvr_drm_mode_destroy_dumb dd = { cd.handle };
    ioctl(drm_fd, PVR_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    close(drm_fd);
    if (pr != 0 || ph.fd < 0) return -1;
    if (out_size) *out_size = (VkDeviceSize)cd.size;
    return ph.fd;
}

static int ext_mem_get_fd(VkDeviceMemory mem) {
    if (!mem) return -1;
    int fd = -1;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_mems[i].mem == mem && g_ext_mems[i].fd >= 0) {
            fd = dup(g_ext_mems[i].fd);
            break;
        }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
    return fd;
}

static int sync_submit_enabled(void) {
    if (g_sync_submit < 0) {
        const char *e = getenv("PVR_ICD_SYNC_SUBMIT");
        g_sync_submit = (e && e[0] == '0' && e[1] == '\0') ? 0 : 1;
    }
    return g_sync_submit;
}

static int sync_dmabuf_enabled(void) {
    if (g_sync_dmabuf < 0) {
        const char *e = getenv("PVR_ICD_SYNC_DMABUF");
        g_sync_dmabuf = (e && e[0] == '1' && e[1] == '\0') ? 1 : 0;
    }
    return g_sync_dmabuf;
}

static void ext_img_add(VkImage img, int is_rt) {
    if (!img) return;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_imgs[i] == img) { g_ext_img_rt[i] = (uint8_t)is_rt; pthread_mutex_unlock(&g_ext_img_lock); return; }
    }
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_imgs[i] == VK_NULL_HANDLE) { g_ext_imgs[i] = img; g_ext_img_rt[i] = (uint8_t)is_rt; break; }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
}

static void ext_img_del(VkImage img) {
    if (!img) return;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_imgs[i] == img) { g_ext_imgs[i] = VK_NULL_HANDLE; g_ext_img_rt[i] = 0; break; }
    }
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_mems[i].img == img) { g_ext_mems[i].img = VK_NULL_HANDLE; g_ext_mems[i].is_rt = 0; }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
}

static int ext_img_has(VkImage img) {
    if (!img) return 0;
    int found = 0;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_imgs[i] == img) { found = 1; break; }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
    return found;
}

static int ext_img_is_rt(VkImage img) {
    if (!img) return 0;
    int rt = 0;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_imgs[i] == img) { rt = g_ext_img_rt[i]; break; }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
    return rt;
}

static void ext_mem_add(VkDeviceMemory mem, int fd) {
    if (!mem || fd < 0) return;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_mems[i].mem == VK_NULL_HANDLE) {
            g_ext_mems[i].mem = mem;
            g_ext_mems[i].img = VK_NULL_HANDLE;
            g_ext_mems[i].fd = fd;
            g_ext_mems[i].is_rt = 0;
            pthread_mutex_unlock(&g_ext_img_lock);
            return;
        }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
    close(fd);
}

static void ext_mem_bind(VkImage img, VkDeviceMemory mem) {
    if (!img || !mem || !sync_dmabuf_enabled()) return;
    int rt = ext_img_is_rt(img);
    if (!rt) return;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_mems[i].mem == mem) {
            g_ext_mems[i].img = img;
            g_ext_mems[i].is_rt = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
}

static void ext_mem_del(VkDeviceMemory mem) {
    if (!mem) return;
    int fd_to_close = -1;
    pthread_mutex_lock(&g_ext_img_lock);
    for (int i = 0; i < EXT_IMG_MAX; i++) {
        if (g_ext_mems[i].mem == mem) {
            fd_to_close = g_ext_mems[i].fd;
            g_ext_mems[i].mem = VK_NULL_HANDLE;
            g_ext_mems[i].img = VK_NULL_HANDLE;
            g_ext_mems[i].fd = -1;
            g_ext_mems[i].is_rt = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_ext_img_lock);
    if (fd_to_close >= 0) close(fd_to_close);
}

static void sync_dmabuf_export_and_import(VkFence fence, int is_q2) {
    if (!g_sync_dev || !g_real_GetFenceFd || fence == VK_NULL_HANDLE) return;
    VkFenceGetFdInfoKHR fg = {0};
    fg.sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR;
    fg.fence = fence;
    fg.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
    int sync_fd = -1;
    VkResult gr = g_real_GetFenceFd(g_sync_dev, &fg, &sync_fd);
    int rt_cnt = 0, imp_ok = 0;
    if (gr == VK_SUCCESS && sync_fd >= 0) {
        int fds[32];
        pthread_mutex_lock(&g_ext_img_lock);
        for (int i = 0; i < EXT_IMG_MAX && rt_cnt < 32; i++) {
            if (g_ext_mems[i].mem != VK_NULL_HANDLE && g_ext_mems[i].is_rt && g_ext_mems[i].fd >= 0) {
                fds[rt_cnt++] = g_ext_mems[i].fd;
            }
        }
        pthread_mutex_unlock(&g_ext_img_lock);
        struct pvr_dma_buf_import_sync_file imp = { PVR_DMA_BUF_SYNC_WRITE, sync_fd };
        for (int i = 0; i < rt_cnt; i++) {
            if (ioctl(fds[i], PVR_DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &imp) == 0) imp_ok++;
        }
        close(sync_fd);
    }
    if (g_sync_trace_cnt < 8) {
        g_sync_trace_cnt++;
        fprintf(stderr, "[pvr_icd] sync_dmabuf#%d q2=%d getfd_r=%d sync_fd=%d rt_cnt=%d imp_ok=%d\n",
                g_sync_trace_cnt, is_q2, (int)gr, sync_fd, rt_cnt, imp_ok);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_CreateImage(
    VkDevice device, const VkImageCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkImage *pImage)
{
    int orig_rt = (pCreateInfo && (pCreateInfo->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) ? 1 : 0;
    VkResult r = bcn_create_image(device, pCreateInfo, pAllocator, pImage, g_real_CreateImage);
    if (r != VK_SUCCESS && pCreateInfo &&
        pCreateInfo->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT &&
        !(pCreateInfo->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        VkImageCreateInfo alt = *pCreateInfo;
        alt.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        r = g_real_CreateImage(device, &alt, pAllocator, pImage);
    }
    if (r != VK_SUCCESS && pCreateInfo) {
        fprintf(stderr, "[pvr_icd] CreateImage failed r=%d fmt=%d %ux%u tiling=%d usage=0x%x\n",
                r, pCreateInfo->format, pCreateInfo->extent.width, pCreateInfo->extent.height,
                pCreateInfo->tiling, pCreateInfo->usage);
    }
    if (r == VK_SUCCESS && pCreateInfo && pImage && *pImage) {
        for (const VkBaseInStructure *n = (const VkBaseInStructure *)pCreateInfo->pNext; n; n = n->pNext) {
            if (n->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO) {
                const VkExternalMemoryImageCreateInfo *em = (const VkExternalMemoryImageCreateInfo *)n;
                if (em->handleTypes != 0) {
                    ext_img_add(*pImage, orig_rt);
                    break;
                }
            }
        }
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL icd_DestroyImage(
    VkDevice device, VkImage image, const VkAllocationCallbacks *pAllocator)
{
    bcn_destroy_image(device, image);
    ext_img_del(image);
    g_real_DestroyImage(device, image, pAllocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_QueueSubmit(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo *pSubmits, VkFence fence)
{
    bcn_pre_queue_submit(submitCount, pSubmits);
    if (!sync_submit_enabled() && sync_dmabuf_enabled() && g_sync_dev && g_real_GetFenceFd) {
        pthread_mutex_lock(&g_sync_lock);
        VkFence ef = g_sync_fences[g_sync_fence_idx];
        g_sync_fence_idx = (g_sync_fence_idx + 1) % SYNC_FENCE_RING;
        if (ef != VK_NULL_HANDLE && g_real_ResetFences) g_real_ResetFences(g_sync_dev, 1, &ef);
        VkResult r;
        if (fence == VK_NULL_HANDLE && ef != VK_NULL_HANDLE) {
            r = g_real_QueueSubmit(queue, submitCount, pSubmits, ef);
            if (r == VK_SUCCESS) sync_dmabuf_export_and_import(ef, 0);
        } else {
            r = g_real_QueueSubmit(queue, submitCount, pSubmits, fence);
            if (r == VK_SUCCESS && ef != VK_NULL_HANDLE) {
                if (g_real_QueueSubmit(queue, 0, NULL, ef) == VK_SUCCESS)
                    sync_dmabuf_export_and_import(ef, 0);
            }
        }
        pthread_mutex_unlock(&g_sync_lock);
        return r;
    }
    VkResult r = g_real_QueueSubmit(queue, submitCount, pSubmits, fence);
    if (r == VK_SUCCESS && sync_submit_enabled() && g_real_QueueWaitIdle) {
        g_real_QueueWaitIdle(queue);
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_QueueSubmit2(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits, VkFence fence)
{
    bcn_pre_queue_submit2(submitCount, pSubmits);
    if (!sync_submit_enabled() && sync_dmabuf_enabled() && g_sync_dev && g_real_GetFenceFd) {
        pthread_mutex_lock(&g_sync_lock);
        VkFence ef = g_sync_fences[g_sync_fence_idx];
        g_sync_fence_idx = (g_sync_fence_idx + 1) % SYNC_FENCE_RING;
        if (ef != VK_NULL_HANDLE && g_real_ResetFences) g_real_ResetFences(g_sync_dev, 1, &ef);
        VkResult r;
        if (fence == VK_NULL_HANDLE && ef != VK_NULL_HANDLE) {
            r = g_real_QueueSubmit2(queue, submitCount, pSubmits, ef);
            if (r == VK_SUCCESS) sync_dmabuf_export_and_import(ef, 1);
        } else {
            r = g_real_QueueSubmit2(queue, submitCount, pSubmits, fence);
            if (r == VK_SUCCESS && ef != VK_NULL_HANDLE && g_real_QueueSubmit) {
                if (g_real_QueueSubmit(queue, 0, NULL, ef) == VK_SUCCESS)
                    sync_dmabuf_export_and_import(ef, 1);
            }
        }
        pthread_mutex_unlock(&g_sync_lock);
        return r;
    }
    VkResult r = g_real_QueueSubmit2(queue, submitCount, pSubmits, fence);
    if (r == VK_SUCCESS && sync_submit_enabled() && g_real_QueueWaitIdle) {
        g_real_QueueWaitIdle(queue);
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_AllocateMemory(
    VkDevice device, const VkMemoryAllocateInfo *pAllocateInfo,
    const VkAllocationCallbacks *pAllocator, VkDeviceMemory *pMemory)
{
    int import_fd = -1;
    int dup_fd = -1;
    int want_dmabuf_export = 0;
    const VkMemoryDedicatedAllocateInfo *ded_in = NULL;
    for (const VkBaseInStructure *n = (const VkBaseInStructure *)pAllocateInfo->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR)
            import_fd = ((const VkImportMemoryFdInfoKHR *)n)->fd;
        else if (n->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO) {
            const VkExportMemoryAllocateInfo *ex = (const VkExportMemoryAllocateInfo *)n;
            if (ex->handleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT)
                want_dmabuf_export = 1;
        } else if (n->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO) {
            ded_in = (const VkMemoryDedicatedAllocateInfo *)n;
        }
    }

    if (import_fd < 0 && want_dmabuf_export && contig_export_enabled()) {
        VkDeviceSize csz = 0;
        int cfd = alloc_vs_drm_contig_dmabuf(pAllocateInfo->allocationSize, &csz);
        if (cfd >= 0) {
            int keep_fd = dup(cfd);
            VkMemoryDedicatedAllocateInfo ded_copy = {0};
            VkImportMemoryFdInfoKHR imp = {0};
            imp.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
            imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            imp.fd = cfd;
            if (ded_in) {
                ded_copy = *ded_in;
                ded_copy.pNext = NULL;
                imp.pNext = &ded_copy;
            }
            VkMemoryAllocateInfo cai = *pAllocateInfo;
            cai.pNext = &imp;
            if (csz > cai.allocationSize) cai.allocationSize = csz;
            VkResult cr = g_real_AllocMem(device, &cai, pAllocator, pMemory);
            if (cr == VK_SUCCESS && pMemory && *pMemory) {
                ext_mem_add(*pMemory, keep_fd);
                bcn_on_allocate_memory(device, &cai, *pMemory);
                fprintf(stderr, "[pvr_icd] contig_export OK size=%llu fd=%d mem=%p\n",
                        (unsigned long long)cai.allocationSize, keep_fd, (void *)*pMemory);
                return VK_SUCCESS;
            }
            fprintf(stderr, "[pvr_icd] contig_export import failed r=%d size=%llu type=%u, falling back\n",
                    cr, (unsigned long long)cai.allocationSize, cai.memoryTypeIndex);
            if (keep_fd >= 0) close(keep_fd);
            close(cfd);
        }
    }

    VkMemoryAllocateInfo ai = *pAllocateInfo;
    if (import_fd >= 0) {
        off_t fsz = lseek(import_fd, 0, SEEK_END);
        if (fsz > 0 && (VkDeviceSize)fsz > ai.allocationSize)
            ai.allocationSize = (VkDeviceSize)fsz;
        if (sync_dmabuf_enabled() || contig_export_enabled()) dup_fd = dup(import_fd);
    } else if (ai.allocationSize > 0) {
        ai.allocationSize = (ai.allocationSize + 4095ULL) & ~4095ULL;
    }
    VkResult r = g_real_AllocMem(device, &ai, pAllocator, pMemory);
    if (r == VK_SUCCESS && pMemory && *pMemory) {
        bcn_on_allocate_memory(device, &ai, *pMemory);
    }
    if (r == VK_SUCCESS && dup_fd >= 0 && pMemory && *pMemory) {
        ext_mem_add(*pMemory, dup_fd);
    } else if (dup_fd >= 0) {
        close(dup_fd);
    }
    if (r != VK_SUCCESS) {
        fprintf(stderr, "[pvr_icd] AllocateMemory failed r=%d size=%llu type=%u import_fd=%d\n",
                r, (unsigned long long)ai.allocationSize, ai.memoryTypeIndex, import_fd);
    }
    return r;
}

static int g_getmemfd_miss_cnt = 0;

static VKAPI_ATTR VkResult VKAPI_CALL icd_GetMemoryFdKHR(
    VkDevice device, const VkMemoryGetFdInfoKHR *pGetFdInfo, int *pFd)
{
    if (pGetFdInfo && pFd &&
        (pGetFdInfo->handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT ||
         pGetFdInfo->handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)) {
        int dfd = ext_mem_get_fd(pGetFdInfo->memory);
        if (dfd >= 0) {
            *pFd = dfd;
            return VK_SUCCESS;
        }
    }
    VkResult r = g_real_GetMemFd ? g_real_GetMemFd(device, pGetFdInfo, pFd) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r != VK_SUCCESS && g_getmemfd_miss_cnt < 8) {
        g_getmemfd_miss_cnt++;
        fprintf(stderr, "[pvr_icd] GetMemFd miss#%d mem=%p ht=0x%x r=%d\n",
                g_getmemfd_miss_cnt, pGetFdInfo ? (void *)pGetFdInfo->memory : NULL,
                pGetFdInfo ? pGetFdInfo->handleType : 0, (int)r);
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL icd_FreeMemory(
    VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *pAllocator)
{
    bcn_on_free_memory(device, memory);
    ext_mem_del(memory);
    if (g_real_FreeMem) g_real_FreeMem(device, memory, pAllocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_BindImageMemory2(
    VkDevice device, uint32_t bindInfoCount, const VkBindImageMemoryInfo *pBindInfos)
{
    VkResult r = g_real_BindImgMem2(device, bindInfoCount, pBindInfos);
    if (r != VK_SUCCESS && bindInfoCount == 1) {
        if (!g_real_BindImgMem && g_real_GetDevProc)
            g_real_BindImgMem = (PFN_vkBindImageMemory)g_real_GetDevProc(device, "vkBindImageMemory");
        if (g_real_BindImgMem) {
            VkResult r2 = g_real_BindImgMem(device, pBindInfos[0].image, pBindInfos[0].memory, pBindInfos[0].memoryOffset);
            if (r2 == VK_SUCCESS) {
                ext_mem_bind(pBindInfos[0].image, pBindInfos[0].memory);
                return r2;
            }
            fprintf(stderr, "[pvr_icd] BindImageMemory2+fallback failed r=%d r2=%d\n", r, r2);
        }
    }
    if (r == VK_SUCCESS && pBindInfos) {
        for (uint32_t i = 0; i < bindInfoCount; i++) {
            ext_mem_bind(pBindInfos[i].image, pBindInfos[i].memory);
        }
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_BindImageMemory(
    VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset)
{
    VkResult r = g_real_BindImgMem(device, image, memory, memoryOffset);
    if (r == VK_SUCCESS) {
        ext_mem_bind(image, memory);
    } else {
        fprintf(stderr, "[pvr_icd] BindImageMemory img=%p mem=%p off=%llu -> %d\n",
                (void *)image, (void *)memory, (unsigned long long)memoryOffset, r);
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL icd_GetImageMemoryRequirements(
    VkDevice device, VkImage image, VkMemoryRequirements *pMemoryRequirements)
{
    if (!g_real_GetImgMemReq) return;
    g_real_GetImgMemReq(device, image, pMemoryRequirements);
    if (pMemoryRequirements && pMemoryRequirements->size > 0) {
        pMemoryRequirements->size = (pMemoryRequirements->size + 4095ULL) & ~4095ULL;
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetImageMemoryRequirements2(
    VkDevice device, const VkImageMemoryRequirementsInfo2 *pInfo, VkMemoryRequirements2 *pReqs)
{
    if (!g_real_GetImgMemReq2) return;
    g_real_GetImgMemReq2(device, pInfo, pReqs);
    if (pReqs && pReqs->memoryRequirements.size > 0) {
        pReqs->memoryRequirements.size = (pReqs->memoryRequirements.size + 4095ULL) & ~4095ULL;
    }
    if (!pReqs || !pInfo || !ext_img_has(pInfo->image)) return;
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)pReqs->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS) {
            VkMemoryDedicatedRequirements *dr = (VkMemoryDedicatedRequirements *)n;
            dr->prefersDedicatedAllocation = VK_TRUE;
            dr->requiresDedicatedAllocation = VK_TRUE;
        }
    }
}

static PFN_vkEnumerateDeviceExtensionProperties g_real_EnumDevExts = NULL;
static PFN_vkCreateDevice g_real_CreateDevice = NULL;
static PFN_vkDestroyDevice g_real_DestroyDevice = NULL;

static VKAPI_ATTR VkResult VKAPI_CALL icd_EnumerateDeviceExtensionProperties(
    VkPhysicalDevice physicalDevice, const char *pLayerName,
    uint32_t *pPropertyCount, VkExtensionProperties *pProperties)
{
    if (!g_real_EnumDevExts) return VK_ERROR_INITIALIZATION_FAILED;
    if (pLayerName != NULL) {
        return g_real_EnumDevExts(physicalDevice, pLayerName, pPropertyCount, pProperties);
    }
    uint32_t real_cnt = 0;
    VkResult r = g_real_EnumDevExts(physicalDevice, NULL, &real_cnt, NULL);
    if (r != VK_SUCCESS) return r;
    VkExtensionProperties *tmp = calloc(real_cnt + 4, sizeof(VkExtensionProperties));
    if (!tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    uint32_t got = real_cnt;
    r = g_real_EnumDevExts(physicalDevice, NULL, &got, tmp);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) { free(tmp); return r; }
    uint32_t total = got;
    int has_sc = 0, has_sc_mut = 0;
    for (uint32_t i = 0; i < total; i++) {
        if (strcmp(tmp[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) has_sc = 1;
        if (strcmp(tmp[i].extensionName, VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME) == 0) has_sc_mut = 1;
    }
    if (!has_sc) {
        strncpy(tmp[total].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_MAX_EXTENSION_NAME_SIZE - 1);
        tmp[total].specVersion = VK_KHR_SWAPCHAIN_SPEC_VERSION;
        total++;
    }
    if (!has_sc_mut) {
        strncpy(tmp[total].extensionName, VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME, VK_MAX_EXTENSION_NAME_SIZE - 1);
        tmp[total].specVersion = VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_SPEC_VERSION;
        total++;
    }
    if (!pProperties) {
        *pPropertyCount = total;
        free(tmp);
        return VK_SUCCESS;
    }
    uint32_t n = *pPropertyCount < total ? *pPropertyCount : total;
    memcpy(pProperties, tmp, n * sizeof(VkExtensionProperties));
    *pPropertyCount = n;
    free(tmp);
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static int str_in_list(const char **list, uint32_t cnt, const char *s) {
    for (uint32_t i = 0; i < cnt; i++) {
        if (list[i] && strcmp(list[i], s) == 0) return 1;
    }
    return 0;
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_CreateDevice(
    VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkDevice *pDevice)
{
    if (!g_real_CreateDevice) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pCreateInfo) return g_real_CreateDevice(physicalDevice, pCreateInfo, pAllocator, pDevice);

    const char *exts[256];
    uint32_t out_cnt = 0;
    int want_sc = 0;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount && out_cnt < 240; i++) {
        const char *ext = pCreateInfo->ppEnabledExtensionNames[i];
        if (ext && (strcmp(ext, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0 ||
                    strcmp(ext, VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME) == 0)) {
            want_sc = 1;
            continue;
        }
        exts[out_cnt++] = ext;
    }
    if (want_sc) {
        static const char *const needed[] = {
            VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
            VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
            VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
            VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
            VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME,
            VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME,
            VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME,
        };
        for (size_t i = 0; i < sizeof(needed) / sizeof(needed[0]); i++) {
            if (!str_in_list(exts, out_cnt, needed[i]) && out_cnt < 256)
                exts[out_cnt++] = needed[i];
        }
    }

    if (sync_dmabuf_enabled()) {
        static const char *const fence_exts[] = {
            VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME,
            VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME,
        };
        for (size_t i = 0; i < sizeof(fence_exts) / sizeof(fence_exts[0]); i++) {
            if (!str_in_list(exts, out_cnt, fence_exts[i]) && out_cnt < 256)
                exts[out_cnt++] = fence_exts[i];
        }
    }

    VkDeviceCreateInfo ci;
    VkPhysicalDeviceFeatures stripped_feats;
    VkPhysicalDeviceFeatures2 stripped_feats2;
    void *bcn_pnext_storage = NULL;
    bcn_strip_create_device_bc_feature(pCreateInfo, &ci, &stripped_feats, &stripped_feats2, &bcn_pnext_storage);
    ci.enabledExtensionCount = out_cnt;
    ci.ppEnabledExtensionNames = exts;
    VkResult r = g_real_CreateDevice(physicalDevice, &ci, pAllocator, pDevice);
    bcn_free_create_device_storage(bcn_pnext_storage);
    if (r == VK_SUCCESS && pDevice && *pDevice && g_real_GetDevProc) {
        wsi_register_device(physicalDevice, *pDevice, g_real_GetDevProc);
        bcn_register_device(physicalDevice, *pDevice, g_real_GetDevProc);
        if (sync_dmabuf_enabled()) {
            pthread_mutex_lock(&g_sync_lock);
            g_sync_dev = *pDevice;
            g_real_CreateFence = (PFN_vkCreateFence)g_real_GetDevProc(*pDevice, "vkCreateFence");
            g_real_DestroyFence = (PFN_vkDestroyFence)g_real_GetDevProc(*pDevice, "vkDestroyFence");
            g_real_ResetFences = (PFN_vkResetFences)g_real_GetDevProc(*pDevice, "vkResetFences");
            g_real_GetFenceFd = (PFN_vkGetFenceFdKHR)g_real_GetDevProc(*pDevice, "vkGetFenceFdKHR");
            if (g_real_CreateFence && g_real_GetFenceFd) {
                VkExportFenceCreateInfo efci = {0};
                efci.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO;
                efci.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
                VkFenceCreateInfo fci = {0};
                fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                fci.pNext = &efci;
                for (int i = 0; i < SYNC_FENCE_RING; i++) {
                    g_sync_fences[i] = VK_NULL_HANDLE;
                    g_real_CreateFence(*pDevice, &fci, NULL, &g_sync_fences[i]);
                }
                fprintf(stderr, "[pvr_icd] sync_dmabuf enabled: fences=%p getfd=%p\n",
                        (void *)g_sync_fences[0], (void *)g_real_GetFenceFd);
            }
            pthread_mutex_unlock(&g_sync_lock);
        }
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL icd_DestroyDevice(
    VkDevice device, const VkAllocationCallbacks *pAllocator)
{
    pthread_mutex_lock(&g_sync_lock);
    if (device == g_sync_dev) {
        if (g_real_DestroyFence) {
            for (int i = 0; i < SYNC_FENCE_RING; i++) {
                if (g_sync_fences[i] != VK_NULL_HANDLE) {
                    g_real_DestroyFence(device, g_sync_fences[i], NULL);
                    g_sync_fences[i] = VK_NULL_HANDLE;
                }
            }
        }
        g_sync_dev = VK_NULL_HANDLE;
    }
    pthread_mutex_unlock(&g_sync_lock);
    wsi_unregister_device(device);
    bcn_unregister_device(device);
    if (g_real_DestroyDevice) g_real_DestroyDevice(device, pAllocator);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL icd_GetDeviceProcAddr(VkDevice device, const char *pName) {
    if (!g_real_GetDevProc || !pName) return NULL;
    if (!g_real_QueueWaitIdle && device != VK_NULL_HANDLE) {
        g_real_QueueWaitIdle = (PFN_vkQueueWaitIdle)g_real_GetDevProc(device, "vkQueueWaitIdle");
        g_wsi_hooks.real_queue_wait_idle = g_real_QueueWaitIdle;
    }
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0)
        return (PFN_vkVoidFunction)wsi_CreateSwapchainKHR;
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0)
        return (PFN_vkVoidFunction)wsi_DestroySwapchainKHR;
    if (strcmp(pName, "vkGetSwapchainImagesKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetSwapchainImagesKHR;
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0)
        return (PFN_vkVoidFunction)wsi_AcquireNextImageKHR;
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0)
        return (PFN_vkVoidFunction)wsi_AcquireNextImage2KHR;
    if (strcmp(pName, "vkQueuePresentKHR") == 0)
        return (PFN_vkVoidFunction)wsi_QueuePresentKHR;
    if (strcmp(pName, "vkDestroyDevice") == 0) {
        PFN_vkDestroyDevice real = (PFN_vkDestroyDevice)g_real_GetDevProc(device, pName);
        if (real) { g_real_DestroyDevice = real; return (PFN_vkVoidFunction)icd_DestroyDevice; }
    }
    if (strcmp(pName, "vkCreateImage") == 0) {
        PFN_vkCreateImage real = (PFN_vkCreateImage)g_real_GetDevProc(device, pName);
        if (real) { g_real_CreateImage = real; return (PFN_vkVoidFunction)icd_CreateImage; }
    } else if (strcmp(pName, "vkDestroyImage") == 0) {
        PFN_vkDestroyImage real = (PFN_vkDestroyImage)g_real_GetDevProc(device, pName);
        if (real) { g_real_DestroyImage = real; return (PFN_vkVoidFunction)icd_DestroyImage; }
    } else if (strcmp(pName, "vkGetImageMemoryRequirements") == 0) {
        PFN_vkGetImageMemoryRequirements real =
            (PFN_vkGetImageMemoryRequirements)g_real_GetDevProc(device, pName);
        if (real) { g_real_GetImgMemReq = real; return (PFN_vkVoidFunction)icd_GetImageMemoryRequirements; }
    } else if (strcmp(pName, "vkGetImageMemoryRequirements2") == 0 ||
        strcmp(pName, "vkGetImageMemoryRequirements2KHR") == 0) {
        PFN_vkGetImageMemoryRequirements2 real =
            (PFN_vkGetImageMemoryRequirements2)g_real_GetDevProc(device, pName);
        if (real) { g_real_GetImgMemReq2 = real; return (PFN_vkVoidFunction)icd_GetImageMemoryRequirements2; }
    } else if (strcmp(pName, "vkAllocateMemory") == 0) {
        PFN_vkAllocateMemory real = (PFN_vkAllocateMemory)g_real_GetDevProc(device, pName);
        if (real) { g_real_AllocMem = real; return (PFN_vkVoidFunction)icd_AllocateMemory; }
    } else if (strcmp(pName, "vkFreeMemory") == 0) {
        PFN_vkFreeMemory real = (PFN_vkFreeMemory)g_real_GetDevProc(device, pName);
        if (real) { g_real_FreeMem = real; return (PFN_vkVoidFunction)icd_FreeMemory; }
    } else if (strcmp(pName, "vkGetMemoryFdKHR") == 0) {
        PFN_vkGetMemoryFdKHR real = (PFN_vkGetMemoryFdKHR)g_real_GetDevProc(device, pName);
        if (real) { g_real_GetMemFd = real; return (PFN_vkVoidFunction)icd_GetMemoryFdKHR; }
    } else if (strcmp(pName, "vkBindImageMemory2") == 0 || strcmp(pName, "vkBindImageMemory2KHR") == 0) {
        PFN_vkBindImageMemory2 real = (PFN_vkBindImageMemory2)g_real_GetDevProc(device, pName);
        if (real) { g_real_BindImgMem2 = real; return (PFN_vkVoidFunction)icd_BindImageMemory2; }
    } else if (strcmp(pName, "vkBindImageMemory") == 0) {
        PFN_vkBindImageMemory real = (PFN_vkBindImageMemory)g_real_GetDevProc(device, pName);
        if (real) { g_real_BindImgMem = real; return (PFN_vkVoidFunction)icd_BindImageMemory; }
    } else if (strcmp(pName, "vkQueueSubmit") == 0) {
        PFN_vkQueueSubmit real = (PFN_vkQueueSubmit)g_real_GetDevProc(device, pName);
        if (real) { g_real_QueueSubmit = real; g_wsi_hooks.real_queue_submit = real; return (PFN_vkVoidFunction)icd_QueueSubmit; }
    } else if (strcmp(pName, "vkQueueSubmit2") == 0 || strcmp(pName, "vkQueueSubmit2KHR") == 0) {
        PFN_vkQueueSubmit2 real = (PFN_vkQueueSubmit2)g_real_GetDevProc(device, pName);
        if (real) { g_real_QueueSubmit2 = real; return (PFN_vkVoidFunction)icd_QueueSubmit2; }
    } else {
        PFN_vkVoidFunction bcn_fn = bcn_get_device_proc_addr(device, pName, g_real_GetDevProc);
        if (bcn_fn) return bcn_fn;
    }
    return g_real_GetDevProc(device, pName);
}

static void patch_linear_mod_features(const VkFormatProperties2 *pProps) {
    if (!pProps) return;
    VkFormatFeatureFlags want = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
                                VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                VK_FORMAT_FEATURE_BLIT_DST_BIT;
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)pProps->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT) {
            VkDrmFormatModifierPropertiesListEXT *l = (VkDrmFormatModifierPropertiesListEXT *)n;
            if (l->pDrmFormatModifierProperties) {
                for (uint32_t i = 0; i < l->drmFormatModifierCount; i++) {
                    if (l->pDrmFormatModifierProperties[i].drmFormatModifier == 0ULL &&
                        (l->pDrmFormatModifierProperties[i].drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {
                        l->pDrmFormatModifierProperties[i].drmFormatModifierTilingFeatures |= want;
                    }
                }
            }
        } else if (n->sType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT) {
            VkDrmFormatModifierPropertiesList2EXT *l2 = (VkDrmFormatModifierPropertiesList2EXT *)n;
            if (l2->pDrmFormatModifierProperties) {
                for (uint32_t i = 0; i < l2->drmFormatModifierCount; i++) {
                    if (l2->pDrmFormatModifierProperties[i].drmFormatModifier == 0ULL &&
                        (l2->pDrmFormatModifierProperties[i].drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_2_COLOR_ATTACHMENT_BIT)) {
                        l2->pDrmFormatModifierProperties[i].drmFormatModifierTilingFeatures |= (uint64_t)want;
                    }
                }
            }
        }
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceFeatures(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures *pFeatures)
{
    if (g_real_GetPhysFeatures) {
        g_real_GetPhysFeatures(physicalDevice, pFeatures);
        bcn_patch_features(pFeatures);
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceFeatures2(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures)
{
    if (g_real_GetPhysFeatures2) {
        g_real_GetPhysFeatures2(physicalDevice, pFeatures);
        if (pFeatures) bcn_patch_features(&pFeatures->features);
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceProperties(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties *pProperties)
{
    if (g_real_GetPhysProps) {
        g_real_GetPhysProps(physicalDevice, pProperties);
        bcn_patch_properties(pProperties);
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceProperties2(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2 *pProperties)
{
    if (g_real_GetPhysProps2) {
        g_real_GetPhysProps2(physicalDevice, pProperties);
        if (pProperties) bcn_patch_properties(&pProperties->properties);
    }
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceFormatProperties(
    VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties *pFormatProperties)
{
    if (bcn_is_bc_format(format)) {
        bcn_patch_format_properties(physicalDevice, format, pFormatProperties);
        return;
    }
    if (g_real_GetFmtProps) g_real_GetFmtProps(physicalDevice, format, pFormatProperties);
}

static VKAPI_ATTR void VKAPI_CALL icd_GetPhysicalDeviceFormatProperties2(
    VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2 *pFormatProperties)
{
    if (bcn_is_bc_format(format)) {
        bcn_patch_format_properties2(physicalDevice, format, pFormatProperties);
        return;
    }
    if (g_real_GetFmtProps2) {
        g_real_GetFmtProps2(physicalDevice, format, pFormatProperties);
        patch_linear_mod_features(pFormatProperties);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_GetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type, VkImageTiling tiling,
    VkImageUsageFlags usage, VkImageCreateFlags flags,
    VkImageFormatProperties *pImageFormatProperties)
{
    if (!g_real_GetImgFmtProps) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return bcn_get_image_format_props(physicalDevice, format, type, tiling, usage, flags,
                                      pImageFormatProperties, g_real_GetImgFmtProps);
}

static void patch_ext_img_fmt_props(VkImageFormatProperties2 *pProps) {
    if (!pProps) return;
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)pProps->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES) {
            VkExternalImageFormatProperties *ep = (VkExternalImageFormatProperties *)n;
            ep->externalMemoryProperties.externalMemoryFeatures |=
                VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT |
                VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT;
            ep->externalMemoryProperties.compatibleHandleTypes |=
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        }
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL icd_GetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physicalDevice,
    const VkPhysicalDeviceImageFormatInfo2 *pImageFormatInfo,
    VkImageFormatProperties2 *pImageFormatProperties)
{
    if (!g_real_GetImgFmtProps2) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (pImageFormatInfo && bcn_is_bc_format(pImageFormatInfo->format)) {
        return bcn_get_image_format_props2(physicalDevice, pImageFormatInfo,
                                           pImageFormatProperties, g_real_GetImgFmtProps2);
    }
    VkResult r = g_real_GetImgFmtProps2(physicalDevice, pImageFormatInfo, pImageFormatProperties);
    if (r == VK_SUCCESS && pImageFormatInfo &&
        pImageFormatInfo->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT) {
        patch_ext_img_fmt_props(pImageFormatProperties);
        return VK_SUCCESS;
    }
    if (r != VK_SUCCESS && pImageFormatInfo &&
        pImageFormatInfo->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT) {
        /* Retry with COLOR_ATTACHMENT_BIT for LINEAR DRM format modifier */
        VkPhysicalDeviceImageFormatInfo2 alt = *pImageFormatInfo;
        alt.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkResult r2 = g_real_GetImgFmtProps2(physicalDevice, &alt, pImageFormatProperties);
        if (r2 == VK_SUCCESS) {
            patch_ext_img_fmt_props(pImageFormatProperties);
            return VK_SUCCESS;
        }
        /* Fallback: query LINEAR tiling without DRM modifier struct */
        alt.tiling = VK_IMAGE_TILING_LINEAR;
        alt.usage = pImageFormatInfo->usage;
        alt.pNext = NULL;
        r2 = g_real_GetImgFmtProps2(physicalDevice, &alt, pImageFormatProperties);
        if (r2 == VK_SUCCESS) {
            patch_ext_img_fmt_props(pImageFormatProperties);
            return VK_SUCCESS;
        }
    }
    return r;
}

static PFN_vkVoidFunction lookup_wsi_instance_proc(VkInstance instance, const char *pName) {
    if (instance != VK_NULL_HANDLE) {
        bcn_register_instance(instance, g_vkdev->GetInstanceProcAddr);
    }
    if (!g_wsi_hooks.get_phys_mem_props && instance != VK_NULL_HANDLE) {
        g_wsi_hooks.get_phys_mem_props = (PFN_vkGetPhysicalDeviceMemoryProperties)
            g_vkdev->GetInstanceProcAddr(instance, "vkGetPhysicalDeviceMemoryProperties");
    }
    if (!g_real_GetDevProc && instance != VK_NULL_HANDLE) {
        g_real_GetDevProc = (PFN_vkGetDeviceProcAddr)
            g_vkdev->GetInstanceProcAddr(instance, "vkGetDeviceProcAddr");
        g_wsi_hooks.get_dev_proc = g_real_GetDevProc;
    }
    if (strcmp(pName, "vkCreateWaylandSurfaceKHR") == 0)
        return (PFN_vkVoidFunction)wsi_CreateWaylandSurfaceKHR;
    if (strcmp(pName, "vkCreateXcbSurfaceKHR") == 0)
        return (PFN_vkVoidFunction)wsi_CreateXcbSurfaceKHR;
    if (strcmp(pName, "vkCreateXlibSurfaceKHR") == 0)
        return (PFN_vkVoidFunction)wsi_CreateXlibSurfaceKHR;
    if (strcmp(pName, "vkDestroySurfaceKHR") == 0)
        return (PFN_vkVoidFunction)wsi_DestroySurfaceKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceWaylandPresentationSupportKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceWaylandPresentationSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceXcbPresentationSupportKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceXcbPresentationSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceXlibPresentationSupportKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceXlibPresentationSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfaceSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilities2KHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfaceCapabilities2KHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfaceFormatsKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormats2KHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfaceFormats2KHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetPhysicalDeviceSurfacePresentModesKHR;
    if (strcmp(pName, "vkEnumerateDeviceExtensionProperties") == 0) {
        PFN_vkEnumerateDeviceExtensionProperties real =
            (PFN_vkEnumerateDeviceExtensionProperties)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_EnumDevExts = real; return (PFN_vkVoidFunction)icd_EnumerateDeviceExtensionProperties; }
    }
    if (strcmp(pName, "vkCreateDevice") == 0) {
        PFN_vkCreateDevice real = (PFN_vkCreateDevice)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_CreateDevice = real; return (PFN_vkVoidFunction)icd_CreateDevice; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceFeatures") == 0) {
        PFN_vkGetPhysicalDeviceFeatures real =
            (PFN_vkGetPhysicalDeviceFeatures)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetPhysFeatures = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceFeatures; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceFeatures2") == 0 ||
        strcmp(pName, "vkGetPhysicalDeviceFeatures2KHR") == 0) {
        PFN_vkGetPhysicalDeviceFeatures2 real =
            (PFN_vkGetPhysicalDeviceFeatures2)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetPhysFeatures2 = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceFeatures2; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceProperties") == 0) {
        PFN_vkGetPhysicalDeviceProperties real =
            (PFN_vkGetPhysicalDeviceProperties)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetPhysProps = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceProperties; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceProperties2") == 0 ||
        strcmp(pName, "vkGetPhysicalDeviceProperties2KHR") == 0) {
        PFN_vkGetPhysicalDeviceProperties2 real =
            (PFN_vkGetPhysicalDeviceProperties2)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetPhysProps2 = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceProperties2; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceFormatProperties") == 0) {
        PFN_vkGetPhysicalDeviceFormatProperties real =
            (PFN_vkGetPhysicalDeviceFormatProperties)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetFmtProps = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceFormatProperties; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceFormatProperties2") == 0 ||
        strcmp(pName, "vkGetPhysicalDeviceFormatProperties2KHR") == 0) {
        PFN_vkGetPhysicalDeviceFormatProperties2 real =
            (PFN_vkGetPhysicalDeviceFormatProperties2)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetFmtProps2 = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceFormatProperties2; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceImageFormatProperties") == 0) {
        PFN_vkGetPhysicalDeviceImageFormatProperties real =
            (PFN_vkGetPhysicalDeviceImageFormatProperties)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetImgFmtProps = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceImageFormatProperties; }
    }
    if (strcmp(pName, "vkGetPhysicalDeviceImageFormatProperties2") == 0 ||
        strcmp(pName, "vkGetPhysicalDeviceImageFormatProperties2KHR") == 0) {
        PFN_vkGetPhysicalDeviceImageFormatProperties2 real =
            (PFN_vkGetPhysicalDeviceImageFormatProperties2)g_vkdev->GetInstanceProcAddr(instance, pName);
        if (real) { g_real_GetImgFmtProps2 = real; return (PFN_vkVoidFunction)icd_GetPhysicalDeviceImageFormatProperties2; }
    }
    /* Also allow device-level WSI functions to be queried via GetInstanceProcAddr */
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0)
        return (PFN_vkVoidFunction)wsi_CreateSwapchainKHR;
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0)
        return (PFN_vkVoidFunction)wsi_DestroySwapchainKHR;
    if (strcmp(pName, "vkGetSwapchainImagesKHR") == 0)
        return (PFN_vkVoidFunction)wsi_GetSwapchainImagesKHR;
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0)
        return (PFN_vkVoidFunction)wsi_AcquireNextImageKHR;
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0)
        return (PFN_vkVoidFunction)wsi_AcquireNextImage2KHR;
    if (strcmp(pName, "vkQueuePresentKHR") == 0)
        return (PFN_vkVoidFunction)wsi_QueuePresentKHR;
    return NULL;
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *pName) {
    if (!ensure_hal() || !pName) return NULL;
    if (instance == VK_NULL_HANDLE) {
        if (strcmp(pName, "vkCreateInstance") == 0)
            return (PFN_vkVoidFunction)icd_CreateInstance;
        if (strcmp(pName, "vkEnumerateInstanceExtensionProperties") == 0)
            return (PFN_vkVoidFunction)icd_EnumerateInstanceExtensionProperties;
        if (strcmp(pName, "vkEnumerateInstanceVersion") == 0)
            return (PFN_vkVoidFunction)icd_EnumerateInstanceVersion;
    } else {
        if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
            PFN_vkGetDeviceProcAddr real =
                (PFN_vkGetDeviceProcAddr)g_vkdev->GetInstanceProcAddr(instance, pName);
            if (real) {
                g_real_GetDevProc = real;
                g_wsi_hooks.get_dev_proc = real;
                return (PFN_vkVoidFunction)icd_GetDeviceProcAddr;
            }
        }
        PFN_vkVoidFunction wsi = lookup_wsi_instance_proc(instance, pName);
        if (wsi) return wsi;
    }
    return g_vkdev->GetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance instance, const char *pName) {
    if (!ensure_hal() || !pName) return NULL;
    PFN_vkVoidFunction wsi = lookup_wsi_instance_proc(instance, pName);
    if (wsi) return wsi;
    return g_vkdev->GetInstanceProcAddr(instance, pName);
}
