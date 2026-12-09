#define _GNU_SOURCE
#include "bcn_emu.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BCDEC_IMPLEMENTATION
#define BCDEC_STATIC
#define BCDEC_BC4BC5_PRECISE
#include "bcdec.h"

static pthread_mutex_t g_bcn_lock = PTHREAD_MUTEX_INITIALIZER;
static PFN_vkGetPhysicalDeviceFormatProperties g_real_GetFmtProps = NULL;
static PFN_vkGetPhysicalDeviceFormatProperties2 g_real_GetFmtProps2 = NULL;
static PFN_vkGetPhysicalDeviceMemoryProperties g_real_GetMemProps = NULL;

int bcn_is_bc_format(VkFormat fmt) {
    return fmt >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && fmt <= VK_FORMAT_BC7_SRGB_BLOCK;
}

VkFormat bcn_map_format(VkFormat fmt) {
    switch (fmt) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC2_SRGB_BLOCK:
        case VK_FORMAT_BC3_SRGB_BLOCK:
        case VK_FORMAT_BC7_SRGB_BLOCK:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case VK_FORMAT_BC4_UNORM_BLOCK:
            return VK_FORMAT_R8_UNORM;
        case VK_FORMAT_BC4_SNORM_BLOCK:
            return VK_FORMAT_R8_SNORM;
        case VK_FORMAT_BC5_UNORM_BLOCK:
            return VK_FORMAT_R8G8_UNORM;
        case VK_FORMAT_BC5_SNORM_BLOCK:
            return VK_FORMAT_R8G8_SNORM;
        case VK_FORMAT_BC6H_UFLOAT_BLOCK:
        case VK_FORMAT_BC6H_SFLOAT_BLOCK:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        default:
            return fmt;
    }
}

static uint32_t bcn_block_bytes(VkFormat fmt) {
    switch (fmt) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:
        case VK_FORMAT_BC4_SNORM_BLOCK:
            return 8;
        default:
            return 16;
    }
}

static uint32_t bcn_pixel_bytes(VkFormat fmt) {
    switch (fmt) {
        case VK_FORMAT_BC4_UNORM_BLOCK:
        case VK_FORMAT_BC4_SNORM_BLOCK:
            return 1;
        case VK_FORMAT_BC5_UNORM_BLOCK:
        case VK_FORMAT_BC5_SNORM_BLOCK:
            return 2;
        case VK_FORMAT_BC6H_UFLOAT_BLOCK:
        case VK_FORMAT_BC6H_SFLOAT_BLOCK:
            return 8;
        default:
            return 4;
    }
}

/* ---------- Generic open-addressing pointer hash map ---------- */
typedef struct {
    uintptr_t *keys;
    void **vals;
    size_t cap;
    size_t count;
} PtrMap;

static inline size_t ptr_hash(uintptr_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return (size_t)k;
}

static void ptrmap_grow(PtrMap *m) {
    size_t ncap = m->cap ? m->cap * 2 : 256;
    uintptr_t *nk = (uintptr_t *)calloc(ncap, sizeof(uintptr_t));
    void **nv = (void **)calloc(ncap, sizeof(void *));
    if (!nk || !nv) {
        free(nk);
        free(nv);
        return;
    }
    size_t mask = ncap - 1;
    for (size_t i = 0; i < m->cap; i++) {
        uintptr_t k = m->keys[i];
        if (k && k != (uintptr_t)-1) {
            size_t idx = ptr_hash(k) & mask;
            while (nk[idx]) idx = (idx + 1) & mask;
            nk[idx] = k;
            nv[idx] = m->vals[i];
        }
    }
    free(m->keys);
    free(m->vals);
    m->keys = nk;
    m->vals = nv;
    m->cap = ncap;
}

static void *ptrmap_get(const PtrMap *m, uintptr_t key) {
    if (!m->cap || !key) return NULL;
    size_t mask = m->cap - 1;
    size_t idx = ptr_hash(key) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        uintptr_t k = m->keys[idx];
        if (k == 0) return NULL;
        if (k == key) return m->vals[idx];
        idx = (idx + 1) & mask;
    }
    return NULL;
}

static void ptrmap_put(PtrMap *m, uintptr_t key, void *val) {
    if (!key) return;
    if ((m->count + 1) * 10 >= m->cap * 7) ptrmap_grow(m);
    if (!m->cap) return;
    size_t mask = m->cap - 1;
    size_t idx = ptr_hash(key) & mask;
    size_t tomb = (size_t)-1;
    for (size_t n = 0; n < m->cap; n++) {
        uintptr_t k = m->keys[idx];
        if (k == key) {
            m->vals[idx] = val;
            return;
        }
        if (k == (uintptr_t)-1 && tomb == (size_t)-1) tomb = idx;
        if (k == 0) {
            size_t dst = (tomb != (size_t)-1) ? tomb : idx;
            m->keys[dst] = key;
            m->vals[dst] = val;
            m->count++;
            return;
        }
        idx = (idx + 1) & mask;
    }
    if (tomb != (size_t)-1) {
        m->keys[tomb] = key;
        m->vals[tomb] = val;
        m->count++;
    }
}

static void *ptrmap_del(PtrMap *m, uintptr_t key) {
    if (!m->cap || !key) return NULL;
    size_t mask = m->cap - 1;
    size_t idx = ptr_hash(key) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        uintptr_t k = m->keys[idx];
        if (k == 0) return NULL;
        if (k == key) {
            void *v = m->vals[idx];
            m->keys[idx] = (uintptr_t)-1;
            m->vals[idx] = NULL;
            if (m->count > 0) m->count--;
            return v;
        }
        idx = (idx + 1) & mask;
    }
    return NULL;
}

/* ---------- Tracked Vulkan Objects ---------- */
#define BCN_SLAB_SIZE (32ULL * 1024ULL * 1024ULL)

typedef struct BcnSlab {
    VkBuffer buf;
    VkDeviceMemory mem;
    uint8_t *mapped;
    VkDeviceSize size;
    VkDeviceSize used;
    uint32_t refs;
    int dedicated;
    int coherent;
    struct BcnSlab *next;
} BcnSlab;

typedef struct BcnDevice {
    VkDevice dev;
    VkPhysicalDevice phys;
    VkPhysicalDeviceMemoryProperties mem_props;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkGetBufferMemoryRequirements2 GetBufferMemoryRequirements2;
    PFN_vkGetDeviceBufferMemoryRequirements GetDeviceBufferMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkBindBufferMemory2 BindBufferMemory2;
    PFN_vkMapMemory MapMemory;
    PFN_vkUnmapMemory UnmapMemory;
    PFN_vkMapMemory2KHR MapMemory2;
    PFN_vkUnmapMemory2KHR UnmapMemory2;
    PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges;
    PFN_vkCreateImageView CreateImageView;
    PFN_vkGetDeviceImageMemoryRequirements GetDeviceImageMemoryRequirements;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
    PFN_vkFreeCommandBuffers FreeCommandBuffers;
    PFN_vkBeginCommandBuffer BeginCommandBuffer;
    PFN_vkResetCommandBuffer ResetCommandBuffer;
    PFN_vkResetCommandPool ResetCommandPool;
    PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkCmdExecuteCommands CmdExecuteCommands;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
    PFN_vkCmdPipelineBarrier2 CmdPipelineBarrier2;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkCmdCopyBufferToImage2 CmdCopyBufferToImage2;
    BcnSlab *slabs;
    struct BcnDevice *next;
} BcnDevice;

typedef struct {
    VkDeviceMemory mem;
    VkDevice dev;
    void *mapped_ptr;
    VkDeviceSize mapped_off;
    VkDeviceSize mapped_size;
    VkDeviceSize size;
} BcnMem;

typedef struct {
    VkBuffer buf;
    VkDevice dev;
    VkDeviceMemory mem;
    VkDeviceSize mem_off;
    VkDeviceSize size;
} BcnBuf;

typedef struct {
    VkImage img;
    VkDevice dev;
    VkFormat orig_fmt;
    VkFormat real_fmt;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t array_layers;
    uint32_t real_mip_levels;
    int drop_mip0;
} BcnImg;

static int bcn_half_res_enabled(void) {
    static int g_hr = -1;
    if (g_hr < 0) {
        const char *e = getenv("PVR_BCN_HALF_RES");
        g_hr = (e && e[0] == '1' && e[1] == '\0') ? 1 : 0;
    }
    return g_hr;
}

static int should_drop_mip0(const VkImageCreateInfo *ci) {
    if (!ci || !bcn_half_res_enabled()) return 0;
    if (ci->imageType != VK_IMAGE_TYPE_2D || ci->samples != VK_SAMPLE_COUNT_1_BIT) return 0;
    if (ci->mipLevels <= 1) return 0;
    if (ci->extent.width < 512 && ci->extent.height < 512) return 0;
    if (ci->usage & (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
        return 0;
    return 1;
}

static void remap_dropped_mip_range(uint32_t real_mips, uint32_t *base, uint32_t *cnt) {
    if (!real_mips) return;
    if (*base > 0) {
        (*base)--;
    } else if (*cnt != VK_REMAINING_MIP_LEVELS && *cnt > 1) {
        (*cnt)--;
    }
    if (*base >= real_mips) *base = real_mips - 1;
    if (*cnt != VK_REMAINING_MIP_LEVELS) {
        if (*cnt == 0) *cnt = 1;
        if (*base + *cnt > real_mips) *cnt = real_mips - *base;
    }
}

typedef struct {
    VkBuffer src_buf;
    VkDeviceSize src_buf_off;
    uint8_t *dst_ptr;
    BcnSlab *slab;
    VkDeviceSize slab_off;
    VkDeviceSize dst_bytes;
    VkFormat bc_fmt;
    uint32_t width;
    uint32_t height;
    uint32_t slices;
    uint32_t src_row_blocks;
    uint32_t src_slice_blocks_y;
} BcnPendingCopy;

typedef struct {
    VkCommandBuffer cmd;
    VkDevice dev;
    VkCommandPool pool;
    VkCommandBufferLevel level;
    VkCommandBufferUsageFlags begin_flags;
    VkRenderPass inh_rp;
    VkStructureType inh_stype;
    BcnPendingCopy *copies;
    uint32_t copy_cnt;
    uint32_t copy_cap;
    BcnSlab **slabs;
    uint32_t slab_cnt;
    uint32_t slab_cap;
} BcnCmdBuf;

static uint32_t g_sec_alloc_cnt = 0;
static uint32_t g_sec_end_ok_cnt = 0;

static BcnDevice *g_devs = NULL;
static PtrMap g_mem_map = {0};
static PtrMap g_buf_map = {0};
static PtrMap g_img_map = {0};
static PtrMap g_cmd_map = {0};

static BcnDevice *find_dev_locked(VkDevice dev) {
    for (BcnDevice *d = g_devs; d; d = d->next) {
        if (d->dev == dev) return d;
    }
    return NULL;
}

static uint32_t find_host_mem_type(const VkPhysicalDeviceMemoryProperties *mp,
                                   uint32_t type_bits, int *out_coherent) {
    VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want) {
            if (out_coherent) *out_coherent = 1;
            return i;
        }
    }
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
            if (out_coherent) *out_coherent = 0;
            return i;
        }
    }
    if (out_coherent) *out_coherent = 0;
    return UINT32_MAX;
}

static void destroy_slab_locked(BcnDevice *d, BcnSlab *s) {
    if (!s) return;
    if (s->mapped && d->UnmapMemory) d->UnmapMemory(d->dev, s->mem);
    if (s->buf && d->DestroyBuffer) d->DestroyBuffer(d->dev, s->buf, NULL);
    if (s->mem && d->FreeMemory) d->FreeMemory(d->dev, s->mem, NULL);
    free(s);
}

static BcnSlab *alloc_slab_locked(BcnDevice *d, VkDeviceSize min_size, int dedicated) {
    if (!d->CreateBuffer || !d->GetBufferMemoryRequirements || !d->AllocateMemory ||
        !d->BindBufferMemory || !d->MapMemory)
        return NULL;
    VkDeviceSize sz = dedicated ? min_size : (min_size > BCN_SLAB_SIZE ? min_size : BCN_SLAB_SIZE);
    VkBufferCreateInfo bci = {0};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = sz;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buf = VK_NULL_HANDLE;
    if (d->CreateBuffer(d->dev, &bci, NULL, &buf) != VK_SUCCESS) return NULL;

    VkMemoryRequirements mr = {0};
    d->GetBufferMemoryRequirements(d->dev, buf, &mr);
    int coherent = 0;
    uint32_t mt = find_host_mem_type(&d->mem_props, mr.memoryTypeBits, &coherent);
    if (mt == UINT32_MAX) {
        d->DestroyBuffer(d->dev, buf, NULL);
        return NULL;
    }
    VkMemoryAllocateInfo mai = {0};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = mt;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (d->AllocateMemory(d->dev, &mai, NULL, &mem) != VK_SUCCESS) {
        d->DestroyBuffer(d->dev, buf, NULL);
        return NULL;
    }
    if (d->BindBufferMemory(d->dev, buf, mem, 0) != VK_SUCCESS) {
        d->FreeMemory(d->dev, mem, NULL);
        d->DestroyBuffer(d->dev, buf, NULL);
        return NULL;
    }
    void *ptr = NULL;
    if (d->MapMemory(d->dev, mem, 0, sz, 0, &ptr) != VK_SUCCESS || !ptr) {
        d->FreeMemory(d->dev, mem, NULL);
        d->DestroyBuffer(d->dev, buf, NULL);
        return NULL;
    }
    BcnSlab *s = (BcnSlab *)calloc(1, sizeof(BcnSlab));
    if (!s) {
        d->UnmapMemory(d->dev, mem);
        d->FreeMemory(d->dev, mem, NULL);
        d->DestroyBuffer(d->dev, buf, NULL);
        return NULL;
    }
    s->buf = buf;
    s->mem = mem;
    s->mapped = (uint8_t *)ptr;
    s->size = sz;
    s->used = 0;
    s->refs = 0;
    s->dedicated = dedicated;
    s->coherent = coherent;
    if (!dedicated) {
        s->next = d->slabs;
        d->slabs = s;
    }
    return s;
}

static BcnSlab *slab_suballoc_locked(BcnDevice *d, VkDeviceSize need, VkDeviceSize *out_off) {
    VkDeviceSize aligned_need = (need + 255ULL) & ~255ULL;
    if (aligned_need > BCN_SLAB_SIZE) {
        BcnSlab *s = alloc_slab_locked(d, aligned_need, 1);
        if (!s) return NULL;
        *out_off = 0;
        s->used = aligned_need;
        return s;
    }
    for (BcnSlab *s = d->slabs; s; s = s->next) {
        if (s->refs == 0) s->used = 0;
        if (s->size - s->used >= aligned_need) {
            *out_off = s->used;
            s->used += aligned_need;
            return s;
        }
    }
    BcnSlab *s = alloc_slab_locked(d, BCN_SLAB_SIZE, 0);
    if (!s) return NULL;
    *out_off = 0;
    s->used = aligned_need;
    return s;
}

static void cmdbuf_hold_slab_locked(BcnCmdBuf *cb, BcnSlab *s) {
    for (uint32_t i = 0; i < cb->slab_cnt; i++) {
        if (cb->slabs[i] == s) return;
    }
    if (cb->slab_cnt == cb->slab_cap) {
        uint32_t ncap = cb->slab_cap ? cb->slab_cap * 2 : 8;
        BcnSlab **ns = (BcnSlab **)realloc(cb->slabs, ncap * sizeof(BcnSlab *));
        if (!ns) return;
        cb->slabs = ns;
        cb->slab_cap = ncap;
    }
    cb->slabs[cb->slab_cnt++] = s;
    s->refs++;
}

static void trim_idle_slabs_locked(BcnDevice *d, uint32_t max_idle) {
    if (!d) return;
    uint32_t idle = 0;
    BcnSlab **pp = &d->slabs;
    while (*pp) {
        BcnSlab *s = *pp;
        if (s->refs == 0) {
            if (idle >= max_idle) {
                *pp = s->next;
                destroy_slab_locked(d, s);
                continue;
            }
            idle++;
        }
        pp = &(*pp)->next;
    }
}

static void cmdbuf_clear_locked(BcnCmdBuf *cb) {
    if (!cb) return;
    BcnDevice *d = find_dev_locked(cb->dev);
    int freed_any = 0;
    for (uint32_t i = 0; i < cb->slab_cnt; i++) {
        BcnSlab *s = cb->slabs[i];
        if (s->refs > 0) s->refs--;
        if (s->refs == 0) {
            if (s->dedicated) {
                if (d) destroy_slab_locked(d, s);
            } else {
                s->used = 0;
                freed_any = 1;
            }
        }
    }
    cb->slab_cnt = 0;
    cb->copy_cnt = 0;
    if (freed_any && d) trim_idle_slabs_locked(d, 2);
}

/* ---------- BC1..BC7 Block Decompression ---------- */
static void decode_bcn_region(VkFormat fmt, const uint8_t *src, uint8_t *dst,
                              uint32_t w, uint32_t h, uint32_t slices,
                              uint32_t src_row_blocks, uint32_t src_slice_blocks_y) {
    const uint32_t blk_bytes = bcn_block_bytes(fmt);
    const uint32_t px_bytes = bcn_pixel_bytes(fmt);
    const uint32_t bx_cnt = (w + 3u) >> 2;
    const uint32_t by_cnt = (h + 3u) >> 2;
    const size_t src_row_stride = (size_t)src_row_blocks * blk_bytes;
    const size_t src_slice_stride = src_row_stride * src_slice_blocks_y;
    const size_t dst_row_stride = (size_t)w * px_bytes;
    const size_t dst_slice_stride = dst_row_stride * h;

    for (uint32_t z = 0; z < slices; z++) {
        const uint8_t *s_slice = src + (size_t)z * src_slice_stride;
        uint8_t *d_slice = dst + (size_t)z * dst_slice_stride;
        for (uint32_t by = 0; by < by_cnt; by++) {
            const uint8_t *s_row = s_slice + (size_t)by * src_row_stride;
            uint32_t py0 = by << 2;
            uint32_t rows = (h - py0 < 4u) ? (h - py0) : 4u;
            for (uint32_t bx = 0; bx < bx_cnt; bx++) {
                const uint8_t *blk = s_row + (size_t)bx * blk_bytes;
                uint32_t px0 = bx << 2;
                uint32_t cols = (w - px0 < 4u) ? (w - px0) : 4u;

                if (fmt == VK_FORMAT_BC6H_UFLOAT_BLOCK || fmt == VK_FORMAT_BC6H_SFLOAT_BLOCK) {
                    uint16_t tmp_rgb[4 * 4 * 3];
                    bcdec_bc6h_half(blk, tmp_rgb, 4 * 3, fmt == VK_FORMAT_BC6H_SFLOAT_BLOCK);
                    for (uint32_t r = 0; r < rows; r++) {
                        uint16_t *out = (uint16_t *)(d_slice + (size_t)(py0 + r) * dst_row_stride + (size_t)px0 * 8u);
                        const uint16_t *in = tmp_rgb + r * 12;
                        for (uint32_t c = 0; c < cols; c++) {
                            out[c * 4 + 0] = in[c * 3 + 0];
                            out[c * 4 + 1] = in[c * 3 + 1];
                            out[c * 4 + 2] = in[c * 3 + 2];
                            out[c * 4 + 3] = 0x3C00u; /* 1.0h */
                        }
                    }
                } else {
                    uint8_t tmp[4 * 4 * 4];
                    int pitch = (int)(4u * px_bytes);
                    switch (fmt) {
                        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
                        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
                        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
                        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
                            bcdec_bc1(blk, tmp, pitch);
                            break;
                        case VK_FORMAT_BC2_UNORM_BLOCK:
                        case VK_FORMAT_BC2_SRGB_BLOCK:
                            bcdec_bc2(blk, tmp, pitch);
                            break;
                        case VK_FORMAT_BC3_UNORM_BLOCK:
                        case VK_FORMAT_BC3_SRGB_BLOCK:
                            bcdec_bc3(blk, tmp, pitch);
                            break;
                        case VK_FORMAT_BC4_UNORM_BLOCK:
                            bcdec_bc4(blk, tmp, pitch, 0);
                            break;
                        case VK_FORMAT_BC4_SNORM_BLOCK:
                            bcdec_bc4(blk, tmp, pitch, 1);
                            break;
                        case VK_FORMAT_BC5_UNORM_BLOCK:
                            bcdec_bc5(blk, tmp, pitch, 0);
                            break;
                        case VK_FORMAT_BC5_SNORM_BLOCK:
                            bcdec_bc5(blk, tmp, pitch, 1);
                            break;
                        case VK_FORMAT_BC7_UNORM_BLOCK:
                        case VK_FORMAT_BC7_SRGB_BLOCK:
                            bcdec_bc7(blk, tmp, pitch);
                            break;
                        default:
                            memset(tmp, 0, sizeof(tmp));
                            break;
                    }
                    if (fmt == VK_FORMAT_BC1_RGB_UNORM_BLOCK || fmt == VK_FORMAT_BC1_RGB_SRGB_BLOCK) {
                        for (uint32_t i = 0; i < 16; i++) tmp[i * 4 + 3] = 255;
                    }
                    for (uint32_t r = 0; r < rows; r++) {
                        uint8_t *out = d_slice + (size_t)(py0 + r) * dst_row_stride + (size_t)px0 * px_bytes;
                        memcpy(out, tmp + (size_t)r * pitch, (size_t)cols * px_bytes);
                    }
                }
            }
        }
    }
}

/* ---------- Instance-level hooks ---------- */
void bcn_register_instance(VkInstance instance, PFN_vkGetInstanceProcAddr gipa) {
    if (!instance || !gipa) return;
    pthread_mutex_lock(&g_bcn_lock);
    if (!g_real_GetFmtProps)
        g_real_GetFmtProps = (PFN_vkGetPhysicalDeviceFormatProperties)gipa(instance, "vkGetPhysicalDeviceFormatProperties");
    if (!g_real_GetFmtProps2)
        g_real_GetFmtProps2 = (PFN_vkGetPhysicalDeviceFormatProperties2)gipa(instance, "vkGetPhysicalDeviceFormatProperties2");
    if (!g_real_GetMemProps)
        g_real_GetMemProps = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(instance, "vkGetPhysicalDeviceMemoryProperties");
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_patch_features(VkPhysicalDeviceFeatures *f) {
    if (f) f->textureCompressionBC = VK_TRUE;
}

void bcn_patch_properties(VkPhysicalDeviceProperties *p) {
    if (p && p->limits.viewportSubPixelBits < 4) {
        p->limits.viewportSubPixelBits = 4;
    }
}

static void mask_bc_format_props(VkFormatProperties *props) {
    VkFormatFeatureFlags allow =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_MINMAX_BIT;
    props->optimalTilingFeatures &= allow;
    props->linearTilingFeatures = 0;
    props->bufferFeatures = 0;
}

void bcn_patch_format_properties(VkPhysicalDevice phys, VkFormat fmt, VkFormatProperties *props) {
    if (!props || !bcn_is_bc_format(fmt) || !g_real_GetFmtProps) return;
    g_real_GetFmtProps(phys, bcn_map_format(fmt), props);
    mask_bc_format_props(props);
}

void bcn_patch_format_properties2(VkPhysicalDevice phys, VkFormat fmt, VkFormatProperties2 *props2) {
    if (!props2 || !bcn_is_bc_format(fmt) || !g_real_GetFmtProps2) return;
    g_real_GetFmtProps2(phys, bcn_map_format(fmt), props2);
    mask_bc_format_props(&props2->formatProperties);
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)props2->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3) {
            VkFormatProperties3 *p3 = (VkFormatProperties3 *)n;
            VkFormatFeatureFlags2 allow2 =
                VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT |
                VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                VK_FORMAT_FEATURE_2_TRANSFER_SRC_BIT |
                VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT |
                VK_FORMAT_FEATURE_2_BLIT_SRC_BIT |
                VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_MINMAX_BIT;
            p3->optimalTilingFeatures &= allow2;
            p3->linearTilingFeatures = 0;
            p3->bufferFeatures = 0;
        }
    }
}

VkResult bcn_get_image_format_props(
    VkPhysicalDevice phys, VkFormat format, VkImageType type, VkImageTiling tiling,
    VkImageUsageFlags usage, VkImageCreateFlags flags,
    VkImageFormatProperties *pImageFormatProperties,
    PFN_vkGetPhysicalDeviceImageFormatProperties real_fn) {
    if (bcn_is_bc_format(format)) {
        if (tiling == VK_IMAGE_TILING_LINEAR) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        format = bcn_map_format(format);
        flags &= ~VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT;
    }
    return real_fn(phys, format, type, tiling, usage, flags, pImageFormatProperties);
}

VkResult bcn_get_image_format_props2(
    VkPhysicalDevice phys, const VkPhysicalDeviceImageFormatInfo2 *pInfo,
    VkImageFormatProperties2 *pProps,
    PFN_vkGetPhysicalDeviceImageFormatProperties2 real_fn) {
    if (pInfo && bcn_is_bc_format(pInfo->format)) {
        if (pInfo->tiling == VK_IMAGE_TILING_LINEAR) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        VkPhysicalDeviceImageFormatInfo2 alt = *pInfo;
        alt.format = bcn_map_format(pInfo->format);
        alt.flags &= ~VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT;
        return real_fn(phys, &alt, pProps);
    }
    return real_fn(phys, pInfo, pProps);
}

/* ---------- Device creation / teardown ---------- */
typedef struct {
    VkPhysicalDeviceFeatures2 *feats2_node;
    VkBaseOutStructure *prev_node;
    const void *orig_next;
} BcnDevCreatePatch;

void bcn_strip_create_device_bc_feature(const VkDeviceCreateInfo *in,
                                        VkDeviceCreateInfo *out,
                                        VkPhysicalDeviceFeatures *out_feats,
                                        VkPhysicalDeviceFeatures2 *out_feats2_copy,
                                        void **out_pnext_storage) {
    *out = *in;
    *out_pnext_storage = NULL;
    if (in->pEnabledFeatures) {
        *out_feats = *in->pEnabledFeatures;
        out_feats->textureCompressionBC = VK_FALSE;
        out->pEnabledFeatures = out_feats;
    }
    /* Check if pNext contains VkPhysicalDeviceFeatures2 with textureCompressionBC=TRUE */
    for (const VkBaseInStructure *n = (const VkBaseInStructure *)in->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            const VkPhysicalDeviceFeatures2 *f2 = (const VkPhysicalDeviceFeatures2 *)n;
            if (f2->features.textureCompressionBC) {
                /* Shallow-patch in place safely by restoring after real vkCreateDevice */
                BcnDevCreatePatch *patch = (BcnDevCreatePatch *)calloc(1, sizeof(BcnDevCreatePatch));
                if (patch) {
                    patch->feats2_node = (VkPhysicalDeviceFeatures2 *)f2;
                    patch->feats2_node->features.textureCompressionBC = VK_FALSE;
                    *out_pnext_storage = patch;
                }
            }
            break;
        }
    }
    (void)out_feats2_copy;
}

void bcn_free_create_device_storage(void *pnext_storage) {
    if (!pnext_storage) return;
    BcnDevCreatePatch *patch = (BcnDevCreatePatch *)pnext_storage;
    if (patch->feats2_node) {
        patch->feats2_node->features.textureCompressionBC = VK_TRUE;
    }
    free(patch);
}

void bcn_register_device(VkPhysicalDevice phys, VkDevice device, PFN_vkGetDeviceProcAddr gdpa) {
    if (!device || !gdpa) return;
    BcnDevice *d = (BcnDevice *)calloc(1, sizeof(BcnDevice));
    if (!d) return;
    d->dev = device;
    d->phys = phys;
    if (g_real_GetMemProps && phys) g_real_GetMemProps(phys, &d->mem_props);
    d->CreateBuffer = (PFN_vkCreateBuffer)gdpa(device, "vkCreateBuffer");
    d->DestroyBuffer = (PFN_vkDestroyBuffer)gdpa(device, "vkDestroyBuffer");
    d->GetBufferMemoryRequirements = (PFN_vkGetBufferMemoryRequirements)gdpa(device, "vkGetBufferMemoryRequirements");
    d->GetBufferMemoryRequirements2 = (PFN_vkGetBufferMemoryRequirements2)gdpa(device, "vkGetBufferMemoryRequirements2");
    if (!d->GetBufferMemoryRequirements2)
        d->GetBufferMemoryRequirements2 = (PFN_vkGetBufferMemoryRequirements2)gdpa(device, "vkGetBufferMemoryRequirements2KHR");
    d->GetDeviceBufferMemoryRequirements = (PFN_vkGetDeviceBufferMemoryRequirements)gdpa(device, "vkGetDeviceBufferMemoryRequirements");
    if (!d->GetDeviceBufferMemoryRequirements)
        d->GetDeviceBufferMemoryRequirements = (PFN_vkGetDeviceBufferMemoryRequirements)gdpa(device, "vkGetDeviceBufferMemoryRequirementsKHR");
    d->AllocateMemory = (PFN_vkAllocateMemory)gdpa(device, "vkAllocateMemory");
    d->FreeMemory = (PFN_vkFreeMemory)gdpa(device, "vkFreeMemory");
    d->BindBufferMemory = (PFN_vkBindBufferMemory)gdpa(device, "vkBindBufferMemory");
    d->BindBufferMemory2 = (PFN_vkBindBufferMemory2)gdpa(device, "vkBindBufferMemory2");
    if (!d->BindBufferMemory2) d->BindBufferMemory2 = (PFN_vkBindBufferMemory2)gdpa(device, "vkBindBufferMemory2KHR");
    d->MapMemory = (PFN_vkMapMemory)gdpa(device, "vkMapMemory");
    d->UnmapMemory = (PFN_vkUnmapMemory)gdpa(device, "vkUnmapMemory");
    d->MapMemory2 = (PFN_vkMapMemory2KHR)gdpa(device, "vkMapMemory2KHR");
    if (!d->MapMemory2) d->MapMemory2 = (PFN_vkMapMemory2KHR)gdpa(device, "vkMapMemory2");
    d->UnmapMemory2 = (PFN_vkUnmapMemory2KHR)gdpa(device, "vkUnmapMemory2KHR");
    if (!d->UnmapMemory2) d->UnmapMemory2 = (PFN_vkUnmapMemory2KHR)gdpa(device, "vkUnmapMemory2");
    d->FlushMappedMemoryRanges = (PFN_vkFlushMappedMemoryRanges)gdpa(device, "vkFlushMappedMemoryRanges");
    d->CreateImageView = (PFN_vkCreateImageView)gdpa(device, "vkCreateImageView");
    d->GetDeviceImageMemoryRequirements = (PFN_vkGetDeviceImageMemoryRequirements)gdpa(device, "vkGetDeviceImageMemoryRequirements");
    if (!d->GetDeviceImageMemoryRequirements)
        d->GetDeviceImageMemoryRequirements = (PFN_vkGetDeviceImageMemoryRequirements)gdpa(device, "vkGetDeviceImageMemoryRequirementsKHR");
    d->AllocateCommandBuffers = (PFN_vkAllocateCommandBuffers)gdpa(device, "vkAllocateCommandBuffers");
    d->FreeCommandBuffers = (PFN_vkFreeCommandBuffers)gdpa(device, "vkFreeCommandBuffers");
    d->BeginCommandBuffer = (PFN_vkBeginCommandBuffer)gdpa(device, "vkBeginCommandBuffer");
    d->ResetCommandBuffer = (PFN_vkResetCommandBuffer)gdpa(device, "vkResetCommandBuffer");
    d->ResetCommandPool = (PFN_vkResetCommandPool)gdpa(device, "vkResetCommandPool");
    d->DestroyCommandPool = (PFN_vkDestroyCommandPool)gdpa(device, "vkDestroyCommandPool");
    d->EndCommandBuffer = (PFN_vkEndCommandBuffer)gdpa(device, "vkEndCommandBuffer");
    d->CmdExecuteCommands = (PFN_vkCmdExecuteCommands)gdpa(device, "vkCmdExecuteCommands");
    d->CmdPipelineBarrier = (PFN_vkCmdPipelineBarrier)gdpa(device, "vkCmdPipelineBarrier");
    d->CmdPipelineBarrier2 = (PFN_vkCmdPipelineBarrier2)gdpa(device, "vkCmdPipelineBarrier2");
    if (!d->CmdPipelineBarrier2)
        d->CmdPipelineBarrier2 = (PFN_vkCmdPipelineBarrier2)gdpa(device, "vkCmdPipelineBarrier2KHR");
    d->CmdCopyBufferToImage = (PFN_vkCmdCopyBufferToImage)gdpa(device, "vkCmdCopyBufferToImage");
    d->CmdCopyBufferToImage2 = (PFN_vkCmdCopyBufferToImage2)gdpa(device, "vkCmdCopyBufferToImage2");
    if (!d->CmdCopyBufferToImage2)
        d->CmdCopyBufferToImage2 = (PFN_vkCmdCopyBufferToImage2)gdpa(device, "vkCmdCopyBufferToImage2KHR");

    pthread_mutex_lock(&g_bcn_lock);
    d->next = g_devs;
    g_devs = d;
    pthread_mutex_unlock(&g_bcn_lock);
    fprintf(stderr, "[pvr_icd] bcn_emu registered for device=%p (BC1-BC7 SW decode active)\n", (void *)device);
}

void bcn_unregister_device(VkDevice device) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice **pp = &g_devs;
    while (*pp) {
        if ((*pp)->dev == device) {
            BcnDevice *d = *pp;
            *pp = d->next;
            BcnSlab *s = d->slabs;
            while (s) {
                BcnSlab *nxt = s->next;
                destroy_slab_locked(d, s);
                s = nxt;
            }
            free(d);
            break;
        }
        pp = &(*pp)->next;
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

/* ---------- Image & ImageView ---------- */
static void rewrite_format_list(const VkImageCreateInfo *in, VkImageCreateInfo *out,
                                VkImageFormatListCreateInfo *fmt_list_copy,
                                VkFormat *fmt_buf, uint32_t fmt_buf_cap) {
    *out = *in;
    out->format = bcn_map_format(in->format);
    out->flags &= ~VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT;
    /* Check if pNext starts with or contains VkImageFormatListCreateInfo */
    const VkBaseInStructure *head = (const VkBaseInStructure *)in->pNext;
    if (head && head->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
        const VkImageFormatListCreateInfo *fl = (const VkImageFormatListCreateInfo *)head;
        uint32_t cnt = fl->viewFormatCount < fmt_buf_cap ? fl->viewFormatCount : fmt_buf_cap;
        for (uint32_t i = 0; i < cnt; i++) fmt_buf[i] = bcn_map_format(fl->pViewFormats[i]);
        *fmt_list_copy = *fl;
        fmt_list_copy->viewFormatCount = cnt;
        fmt_list_copy->pViewFormats = fmt_buf;
        out->pNext = fmt_list_copy;
    }
}

VkResult bcn_create_image(VkDevice device, const VkImageCreateInfo *pCreateInfo,
                          const VkAllocationCallbacks *pAllocator, VkImage *pImage,
                          PFN_vkCreateImage real_fn) {
    if (!pCreateInfo || !bcn_is_bc_format(pCreateInfo->format)) {
        return real_fn(device, pCreateInfo, pAllocator, pImage);
    }
    VkImageCreateInfo alt;
    VkImageFormatListCreateInfo fl_copy;
    VkFormat fmt_buf[16];
    rewrite_format_list(pCreateInfo, &alt, &fl_copy, fmt_buf, 16);
    int drop0 = should_drop_mip0(pCreateInfo);
    if (drop0) {
        alt.extent.width = alt.extent.width > 1 ? (alt.extent.width >> 1) : 1;
        alt.extent.height = alt.extent.height > 1 ? (alt.extent.height >> 1) : 1;
        alt.mipLevels = pCreateInfo->mipLevels - 1;
    }
    VkResult r = real_fn(device, &alt, pAllocator, pImage);
    if (r == VK_SUCCESS && pImage && *pImage) {
        BcnImg *rec = (BcnImg *)calloc(1, sizeof(BcnImg));
        if (rec) {
            rec->img = *pImage;
            rec->dev = device;
            rec->orig_fmt = pCreateInfo->format;
            rec->real_fmt = alt.format;
            rec->width = alt.extent.width;
            rec->height = alt.extent.height;
            rec->depth = alt.extent.depth;
            rec->array_layers = pCreateInfo->arrayLayers ? pCreateInfo->arrayLayers : 1;
            rec->real_mip_levels = alt.mipLevels ? alt.mipLevels : 1;
            rec->drop_mip0 = drop0;
            pthread_mutex_lock(&g_bcn_lock);
            ptrmap_put(&g_img_map, (uintptr_t)(*pImage), rec);
            static uint32_t s_bc_img_cnt = 0;
            s_bc_img_cnt++;
            if (s_bc_img_cnt <= 5 || s_bc_img_cnt == 50 || s_bc_img_cnt == 200) {
                fprintf(stderr, "[pvr_icd] bcn img#%u fmt=%d->%d %ux%ux%u layers=%u\n",
                        s_bc_img_cnt, pCreateInfo->format, alt.format,
                        rec->width, rec->height, rec->depth, rec->array_layers);
            }
            pthread_mutex_unlock(&g_bcn_lock);
        }
    }
    return r;
}

void bcn_destroy_image(VkDevice device, VkImage image) {
    (void)device;
    if (!image) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnImg *rec = (BcnImg *)ptrmap_del(&g_img_map, (uintptr_t)image);
    pthread_mutex_unlock(&g_bcn_lock);
    free(rec);
}

VkResult bcn_create_image_view(VkDevice device, const VkImageViewCreateInfo *pCreateInfo,
                               const VkAllocationCallbacks *pAllocator, VkImageView *pView,
                               PFN_vkCreateImageView real_fn) {
    if (!pCreateInfo) return real_fn(device, pCreateInfo, pAllocator, pView);
    VkFormat fmt = pCreateInfo->format;
    int need_rewrite = bcn_is_bc_format(fmt);
    VkFormat mapped = need_rewrite ? bcn_map_format(fmt) : fmt;
    int drop0 = 0;
    uint32_t real_mips = 0;
    if (pCreateInfo->image) {
        pthread_mutex_lock(&g_bcn_lock);
        BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)pCreateInfo->image);
        if (img) {
            drop0 = img->drop_mip0;
            real_mips = img->real_mip_levels;
            if (!need_rewrite && fmt != img->real_fmt) {
                /* Keep sRGB/UNORM compatibility for mutable BC views; remap raw uint block views */
                if (!(img->real_fmt == VK_FORMAT_R8G8B8A8_UNORM && fmt == VK_FORMAT_R8G8B8A8_SRGB) &&
                    !(img->real_fmt == VK_FORMAT_R8G8B8A8_SRGB && fmt == VK_FORMAT_R8G8B8A8_UNORM)) {
                    mapped = img->real_fmt;
                    need_rewrite = 1;
                }
            }
        }
        pthread_mutex_unlock(&g_bcn_lock);
    }
    if (need_rewrite || drop0) {
        VkImageViewCreateInfo alt = *pCreateInfo;
        if (need_rewrite) alt.format = mapped;
        if (drop0) remap_dropped_mip_range(real_mips, &alt.subresourceRange.baseMipLevel, &alt.subresourceRange.levelCount);
        return real_fn(device, &alt, pAllocator, pView);
    }
    return real_fn(device, pCreateInfo, pAllocator, pView);
}

void bcn_get_device_image_mem_req(VkDevice device, const VkDeviceImageMemoryRequirements *pInfo,
                                  VkMemoryRequirements2 *pMemoryRequirements,
                                  PFN_vkGetDeviceImageMemoryRequirements real_fn) {
    if (pInfo && pInfo->pCreateInfo && bcn_is_bc_format(pInfo->pCreateInfo->format)) {
        VkImageCreateInfo alt_ci;
        VkImageFormatListCreateInfo fl_copy;
        VkFormat fmt_buf[16];
        rewrite_format_list(pInfo->pCreateInfo, &alt_ci, &fl_copy, fmt_buf, 16);
        if (should_drop_mip0(pInfo->pCreateInfo)) {
            alt_ci.extent.width = alt_ci.extent.width > 1 ? (alt_ci.extent.width >> 1) : 1;
            alt_ci.extent.height = alt_ci.extent.height > 1 ? (alt_ci.extent.height >> 1) : 1;
            alt_ci.mipLevels = pInfo->pCreateInfo->mipLevels - 1;
        }
        VkDeviceImageMemoryRequirements alt_info = *pInfo;
        alt_info.pCreateInfo = &alt_ci;
        real_fn(device, &alt_info, pMemoryRequirements);
        if (pMemoryRequirements && pMemoryRequirements->memoryRequirements.size > 0) {
            pMemoryRequirements->memoryRequirements.size =
                (pMemoryRequirements->memoryRequirements.size + 4095ULL) & ~4095ULL;
        }
        return;
    }
    real_fn(device, pInfo, pMemoryRequirements);
    if (pMemoryRequirements && pMemoryRequirements->memoryRequirements.size > 0) {
        pMemoryRequirements->memoryRequirements.size =
            (pMemoryRequirements->memoryRequirements.size + 4095ULL) & ~4095ULL;
    }
}

/* ---------- Memory & Buffer tracking ---------- */
void bcn_on_allocate_memory(VkDevice device, const VkMemoryAllocateInfo *pInfo, VkDeviceMemory mem) {
    if (!mem || !pInfo) return;
    BcnMem *m = (BcnMem *)calloc(1, sizeof(BcnMem));
    if (!m) return;
    m->mem = mem;
    m->dev = device;
    m->size = pInfo->allocationSize;
    pthread_mutex_lock(&g_bcn_lock);
    ptrmap_put(&g_mem_map, (uintptr_t)mem, m);
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_free_memory(VkDevice device, VkDeviceMemory mem) {
    (void)device;
    if (!mem) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnMem *m = (BcnMem *)ptrmap_del(&g_mem_map, (uintptr_t)mem);
    pthread_mutex_unlock(&g_bcn_lock);
    free(m);
}

void bcn_on_map_memory(VkDevice device, VkDeviceMemory mem, VkDeviceSize offset, VkDeviceSize size, void *ptr) {
    (void)device;
    if (!mem) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnMem *m = (BcnMem *)ptrmap_get(&g_mem_map, (uintptr_t)mem);
    if (m) {
        m->mapped_ptr = ptr;
        m->mapped_off = offset;
        m->mapped_size = (size == VK_WHOLE_SIZE) ? (m->size - offset) : size;
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_unmap_memory(VkDevice device, VkDeviceMemory mem) {
    (void)device;
    if (!mem) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnMem *m = (BcnMem *)ptrmap_get(&g_mem_map, (uintptr_t)mem);
    if (m) {
        m->mapped_ptr = NULL;
        m->mapped_off = 0;
        m->mapped_size = 0;
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_create_buffer(VkDevice device, const VkBufferCreateInfo *pInfo, VkBuffer buf) {
    if (!buf || !pInfo) return;
    BcnBuf *b = (BcnBuf *)calloc(1, sizeof(BcnBuf));
    if (!b) return;
    b->buf = buf;
    b->dev = device;
    b->size = pInfo->size;
    pthread_mutex_lock(&g_bcn_lock);
    ptrmap_put(&g_buf_map, (uintptr_t)buf, b);
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_destroy_buffer(VkDevice device, VkBuffer buf) {
    (void)device;
    if (!buf) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnBuf *b = (BcnBuf *)ptrmap_del(&g_buf_map, (uintptr_t)buf);
    pthread_mutex_unlock(&g_bcn_lock);
    free(b);
}

void bcn_on_bind_buffer_memory(VkDevice device, VkBuffer buf, VkDeviceMemory mem, VkDeviceSize offset) {
    (void)device;
    if (!buf) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnBuf *b = (BcnBuf *)ptrmap_get(&g_buf_map, (uintptr_t)buf);
    if (b) {
        b->mem = mem;
        b->mem_off = offset;
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

/* ---------- Command buffer lifecycle ---------- */
void bcn_on_allocate_cmd_bufs(VkDevice device, const VkCommandBufferAllocateInfo *pInfo, const VkCommandBuffer *pCmds) {
    if (!pInfo || !pCmds) return;
    pthread_mutex_lock(&g_bcn_lock);
    for (uint32_t i = 0; i < pInfo->commandBufferCount; i++) {
        BcnCmdBuf *cb = (BcnCmdBuf *)calloc(1, sizeof(BcnCmdBuf));
        if (!cb) continue;
        cb->cmd = pCmds[i];
        cb->dev = device;
        cb->pool = pInfo->commandPool;
        cb->level = pInfo->level;
        if (pInfo->level == VK_COMMAND_BUFFER_LEVEL_SECONDARY) g_sec_alloc_cnt++;
        ptrmap_put(&g_cmd_map, (uintptr_t)pCmds[i], cb);
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_free_cmd_bufs(VkDevice device, uint32_t count, const VkCommandBuffer *pCmds) {
    (void)device;
    if (!pCmds) return;
    pthread_mutex_lock(&g_bcn_lock);
    for (uint32_t i = 0; i < count; i++) {
        BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_del(&g_cmd_map, (uintptr_t)pCmds[i]);
        if (cb) {
            cmdbuf_clear_locked(cb);
            free(cb->copies);
            free(cb->slabs);
            free(cb);
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_reset_cmd_buf(VkCommandBuffer cmd) {
    if (!cmd) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    if (cb) cmdbuf_clear_locked(cb);
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_reset_cmd_pool(VkDevice device, VkCommandPool pool) {
    (void)device;
    pthread_mutex_lock(&g_bcn_lock);
    for (size_t i = 0; i < g_cmd_map.cap; i++) {
        uintptr_t k = g_cmd_map.keys[i];
        if (k && k != (uintptr_t)-1) {
            BcnCmdBuf *cb = (BcnCmdBuf *)g_cmd_map.vals[i];
            if (cb && cb->pool == pool) cmdbuf_clear_locked(cb);
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

void bcn_on_destroy_cmd_pool(VkDevice device, VkCommandPool pool) {
    (void)device;
    pthread_mutex_lock(&g_bcn_lock);
    for (size_t i = 0; i < g_cmd_map.cap; i++) {
        uintptr_t k = g_cmd_map.keys[i];
        if (k && k != (uintptr_t)-1) {
            BcnCmdBuf *cb = (BcnCmdBuf *)g_cmd_map.vals[i];
            if (cb && cb->pool == pool) {
                g_cmd_map.keys[i] = (uintptr_t)-1;
                g_cmd_map.vals[i] = NULL;
                if (g_cmd_map.count > 0) g_cmd_map.count--;
                cmdbuf_clear_locked(cb);
                free(cb->copies);
                free(cb->slabs);
                free(cb);
            }
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);
}

/* ---------- CopyBufferToImage interception ---------- */
static void record_bcn_copies_common(VkCommandBuffer cmd, VkBuffer srcBuffer, VkImage dstImage,
                                     VkImageLayout dstImageLayout, uint32_t regionCount,
                                     const VkBufferImageCopy *pRegions) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)dstImage);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : (img ? find_dev_locked(img->dev) : g_devs);
    if (!img || !d || !d->CmdCopyBufferToImage) {
        PFN_vkCmdCopyBufferToImage real_fn = d ? d->CmdCopyBufferToImage : NULL;
        pthread_mutex_unlock(&g_bcn_lock);
        if (real_fn) real_fn(cmd, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions);
        return;
    }

    uint32_t px_bytes = bcn_pixel_bytes(img->orig_fmt);
    int drop0 = img->drop_mip0;
    VkDeviceSize total_bytes = 0;
    uint32_t out_cnt = 0;
    for (uint32_t i = 0; i < regionCount; i++) {
        if (drop0 && pRegions[i].imageSubresource.mipLevel == 0) continue;
        out_cnt++;
        uint32_t w = pRegions[i].imageExtent.width ? pRegions[i].imageExtent.width : 1;
        uint32_t h = pRegions[i].imageExtent.height ? pRegions[i].imageExtent.height : 1;
        uint32_t depth = pRegions[i].imageExtent.depth ? pRegions[i].imageExtent.depth : 1;
        uint32_t layers = pRegions[i].imageSubresource.layerCount;
        if (layers == VK_REMAINING_ARRAY_LAYERS)
            layers = (img->array_layers > pRegions[i].imageSubresource.baseArrayLayer)
                         ? (img->array_layers - pRegions[i].imageSubresource.baseArrayLayer) : 1;
        else if (!layers) layers = 1;
        VkDeviceSize rsz = (VkDeviceSize)w * h * depth * layers * px_bytes;
        rsz = (rsz + 15ULL) & ~15ULL;
        total_bytes += rsz;
    }
    if (out_cnt == 0) {
        pthread_mutex_unlock(&g_bcn_lock);
        return;
    }

    VkDeviceSize slab_base = 0;
    BcnSlab *slab = slab_suballoc_locked(d, total_bytes, &slab_base);
    if (!slab) {
        fprintf(stderr, "[pvr_icd] bcn slab alloc FAILED need=%llu\n", (unsigned long long)total_bytes);
        PFN_vkCmdCopyBufferToImage real_fn = d->CmdCopyBufferToImage;
        pthread_mutex_unlock(&g_bcn_lock);
        real_fn(cmd, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions);
        return;
    }

    if (cb) cmdbuf_hold_slab_locked(cb, slab);

    VkBufferImageCopy *new_regions = (VkBufferImageCopy *)malloc(out_cnt * sizeof(VkBufferImageCopy));
    if (!new_regions) {
        pthread_mutex_unlock(&g_bcn_lock);
        return;
    }

    VkDeviceSize cur_off = slab_base;
    uint32_t oi = 0;
    for (uint32_t i = 0; i < regionCount; i++) {
        const VkBufferImageCopy *r = &pRegions[i];
        if (drop0 && r->imageSubresource.mipLevel == 0) continue;
        uint32_t w = r->imageExtent.width ? r->imageExtent.width : 1;
        uint32_t h = r->imageExtent.height ? r->imageExtent.height : 1;
        uint32_t depth = r->imageExtent.depth ? r->imageExtent.depth : 1;
        uint32_t layers = r->imageSubresource.layerCount;
        if (layers == VK_REMAINING_ARRAY_LAYERS)
            layers = (img->array_layers > r->imageSubresource.baseArrayLayer)
                         ? (img->array_layers - r->imageSubresource.baseArrayLayer) : 1;
        else if (!layers) layers = 1;
        uint32_t slices = depth * layers;
        uint32_t row_tex = r->bufferRowLength ? r->bufferRowLength : w;
        uint32_t img_h = r->bufferImageHeight ? r->bufferImageHeight : h;
        uint32_t row_blocks = (row_tex + 3u) >> 2;
        uint32_t slice_blocks_y = (img_h + 3u) >> 2;
        VkDeviceSize rsz = (VkDeviceSize)w * h * slices * px_bytes;

        new_regions[oi] = *r;
        if (drop0) new_regions[oi].imageSubresource.mipLevel = r->imageSubresource.mipLevel - 1;
        new_regions[oi].bufferOffset = cur_off;
        new_regions[oi].bufferRowLength = 0;
        new_regions[oi].bufferImageHeight = 0;
        oi++;

        if (cb) {
            if (cb->copy_cnt == cb->copy_cap) {
                uint32_t ncap = cb->copy_cap ? cb->copy_cap * 2 : 16;
                BcnPendingCopy *nc = (BcnPendingCopy *)realloc(cb->copies, ncap * sizeof(BcnPendingCopy));
                if (nc) { cb->copies = nc; cb->copy_cap = ncap; }
            }
            if (cb->copy_cnt < cb->copy_cap) {
                BcnPendingCopy *pc = &cb->copies[cb->copy_cnt++];
                pc->src_buf = srcBuffer;
                pc->src_buf_off = r->bufferOffset;
                pc->dst_ptr = slab->mapped + cur_off;
                pc->slab = slab;
                pc->slab_off = cur_off;
                pc->dst_bytes = rsz;
                pc->bc_fmt = img->orig_fmt;
                pc->width = w;
                pc->height = h;
                pc->slices = slices;
                pc->src_row_blocks = row_blocks;
                pc->src_slice_blocks_y = slice_blocks_y;
            }
        }
        cur_off += (rsz + 15ULL) & ~15ULL;
    }

    VkBuffer tmp_buf = slab->buf;
    PFN_vkCmdCopyBufferToImage real_fn = d->CmdCopyBufferToImage;
    pthread_mutex_unlock(&g_bcn_lock);

    real_fn(cmd, tmp_buf, dstImage, dstImageLayout, out_cnt, new_regions);
    free(new_regions);
}

void bcn_cmd_copy_buffer_to_image(
    VkCommandBuffer cmd, VkBuffer srcBuffer, VkImage dstImage, VkImageLayout dstImageLayout,
    uint32_t regionCount, const VkBufferImageCopy *pRegions) {
    record_bcn_copies_common(cmd, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions);
}

void bcn_cmd_copy_buffer_to_image2(
    VkCommandBuffer cmd, const VkCopyBufferToImageInfo2 *pInfo) {
    if (!pInfo) return;
    pthread_mutex_lock(&g_bcn_lock);
    BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)pInfo->dstImage);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkCmdCopyBufferToImage2 real_fn2 = d ? d->CmdCopyBufferToImage2 : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!img) {
        if (real_fn2) real_fn2(cmd, pInfo);
        return;
    }
    VkBufferImageCopy *regs = (VkBufferImageCopy *)malloc(pInfo->regionCount * sizeof(VkBufferImageCopy));
    if (!regs) return;
    for (uint32_t i = 0; i < pInfo->regionCount; i++) {
        regs[i].bufferOffset = pInfo->pRegions[i].bufferOffset;
        regs[i].bufferRowLength = pInfo->pRegions[i].bufferRowLength;
        regs[i].bufferImageHeight = pInfo->pRegions[i].bufferImageHeight;
        regs[i].imageSubresource = pInfo->pRegions[i].imageSubresource;
        regs[i].imageOffset = pInfo->pRegions[i].imageOffset;
        regs[i].imageExtent = pInfo->pRegions[i].imageExtent;
    }
    record_bcn_copies_common(cmd, pInfo->srcBuffer, pInfo->dstImage, pInfo->dstImageLayout,
                             pInfo->regionCount, regs);
    free(regs);
}

/* ---------- Execute pending BCn decodes right before QueueSubmit ---------- */
static void execute_cmdbuf_decodes(VkCommandBuffer cmd) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    if (!cb || cb->copy_cnt == 0) {
        pthread_mutex_unlock(&g_bcn_lock);
        return;
    }
    BcnDevice *d = find_dev_locked(cb->dev);
    if (!d) {
        cb->copy_cnt = 0;
        pthread_mutex_unlock(&g_bcn_lock);
        return;
    }
    /* Detach pending copies so each copy is decoded ONCE and decode runs without holding g_bcn_lock */
    BcnPendingCopy *copies = cb->copies;
    uint32_t cnt = cb->copy_cnt;
    cb->copies = NULL;
    cb->copy_cnt = 0;
    cb->copy_cap = 0;

    typedef struct {
        const uint8_t *src_ptr;
        VkDeviceMemory temp_mem;
        VkDeviceSize total_off;
        VkDeviceSize src_bytes;
    } ResolvedSrc;
    ResolvedSrc *srcs = (ResolvedSrc *)calloc(cnt, sizeof(ResolvedSrc));
    PFN_vkMapMemory map_fn = d->MapMemory;
    PFN_vkUnmapMemory unmap_fn = d->UnmapMemory;
    PFN_vkFlushMappedMemoryRanges flush_fn = d->FlushMappedMemoryRanges;
    VkDevice dev = d->dev;

    if (srcs) {
        for (uint32_t i = 0; i < cnt; i++) {
            BcnPendingCopy *pc = &copies[i];
            BcnBuf *b = (BcnBuf *)ptrmap_get(&g_buf_map, (uintptr_t)pc->src_buf);
            if (!b || !b->mem) continue;
            BcnMem *m = (BcnMem *)ptrmap_get(&g_mem_map, (uintptr_t)b->mem);
            if (!m) continue;
            VkDeviceSize total_off = b->mem_off + pc->src_buf_off;
            if (m->mapped_ptr && total_off >= m->mapped_off && total_off < m->mapped_off + m->mapped_size) {
                srcs[i].src_ptr = (const uint8_t *)m->mapped_ptr + (total_off - m->mapped_off);
            } else {
                srcs[i].temp_mem = m->mem;
                srcs[i].total_off = total_off;
                srcs[i].src_bytes = (VkDeviceSize)pc->src_row_blocks * pc->src_slice_blocks_y *
                                    pc->slices * bcn_block_bytes(pc->bc_fmt);
            }
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);

    if (srcs) {
        for (uint32_t i = 0; i < cnt; i++) {
            BcnPendingCopy *pc = &copies[i];
            const uint8_t *src_ptr = srcs[i].src_ptr;
            int temp_mapped = 0;
            if (!src_ptr && srcs[i].temp_mem && map_fn && unmap_fn) {
                void *p = NULL;
                if (map_fn(dev, srcs[i].temp_mem, srcs[i].total_off, srcs[i].src_bytes, 0, &p) == VK_SUCCESS && p) {
                    src_ptr = (const uint8_t *)p;
                    temp_mapped = 1;
                }
            }
            if (src_ptr && pc->dst_ptr) {
                decode_bcn_region(pc->bc_fmt, src_ptr, pc->dst_ptr,
                                  pc->width, pc->height, pc->slices,
                                  pc->src_row_blocks, pc->src_slice_blocks_y);
                if (pc->slab && !pc->slab->coherent && flush_fn) {
                    VkMappedMemoryRange rng = {0};
                    rng.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                    rng.memory = pc->slab->mem;
                    rng.offset = pc->slab_off & ~255ULL;
                    rng.size = VK_WHOLE_SIZE;
                    flush_fn(dev, 1, &rng);
                }
            }
            if (temp_mapped) unmap_fn(dev, srcs[i].temp_mem);
        }
        free(srcs);
    }
    free(copies);
}

void bcn_pre_queue_submit(uint32_t submitCount, const VkSubmitInfo *pSubmits) {
    if (!pSubmits) return;
    for (uint32_t i = 0; i < submitCount; i++) {
        for (uint32_t j = 0; j < pSubmits[i].commandBufferCount; j++) {
            execute_cmdbuf_decodes(pSubmits[i].pCommandBuffers[j]);
        }
    }
}

void bcn_pre_queue_submit2(uint32_t submitCount, const VkSubmitInfo2 *pSubmits) {
    if (!pSubmits) return;
    for (uint32_t i = 0; i < submitCount; i++) {
        for (uint32_t j = 0; j < pSubmits[i].commandBufferInfoCount; j++) {
            execute_cmdbuf_decodes(pSubmits[i].pCommandBufferInfos[j].commandBuffer);
        }
    }
}

/* ---------- Device proc wrappers owned by bcn_emu ---------- */
static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkCreateImageView(
    VkDevice dev, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *alloc, VkImageView *view) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkCreateImageView fn = d ? d->CreateImageView : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    return fn ? bcn_create_image_view(dev, ci, alloc, view, fn) : VK_ERROR_INITIALIZATION_FAILED;
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkGetDeviceImageMemoryRequirements(
    VkDevice dev, const VkDeviceImageMemoryRequirements *info, VkMemoryRequirements2 *reqs) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkGetDeviceImageMemoryRequirements fn = d ? d->GetDeviceImageMemoryRequirements : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) bcn_get_device_image_mem_req(dev, info, reqs, fn);
}

static void clamp_big_buf_mem_req(VkDeviceSize req_size, VkMemoryRequirements *mr) {
    if (!mr || req_size < (16ULL << 20)) return;
    VkDeviceSize aligned = (req_size + 4095ULL) & ~4095ULL;
    if (mr->size > req_size && mr->size <= aligned) {
        mr->size = req_size;
    }
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkGetBufferMemoryRequirements(
    VkDevice dev, VkBuffer buf, VkMemoryRequirements *mr) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkGetBufferMemoryRequirements fn = d ? d->GetBufferMemoryRequirements : NULL;
    BcnBuf *b = (BcnBuf *)ptrmap_get(&g_buf_map, (uintptr_t)buf);
    VkDeviceSize bsz = b ? b->size : 0;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return;
    fn(dev, buf, mr);
    clamp_big_buf_mem_req(bsz, mr);
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkGetBufferMemoryRequirements2(
    VkDevice dev, const VkBufferMemoryRequirementsInfo2 *info, VkMemoryRequirements2 *mr) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkGetBufferMemoryRequirements2 fn = d ? d->GetBufferMemoryRequirements2 : NULL;
    BcnBuf *b = (info && info->buffer) ? (BcnBuf *)ptrmap_get(&g_buf_map, (uintptr_t)info->buffer) : NULL;
    VkDeviceSize bsz = b ? b->size : 0;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return;
    fn(dev, info, mr);
    if (mr) clamp_big_buf_mem_req(bsz, &mr->memoryRequirements);
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkGetDeviceBufferMemoryRequirements(
    VkDevice dev, const VkDeviceBufferMemoryRequirements *info, VkMemoryRequirements2 *mr) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkGetDeviceBufferMemoryRequirements fn = d ? d->GetDeviceBufferMemoryRequirements : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return;
    fn(dev, info, mr);
    if (mr && info && info->pCreateInfo) clamp_big_buf_mem_req(info->pCreateInfo->size, &mr->memoryRequirements);
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkCreateBuffer(
    VkDevice dev, const VkBufferCreateInfo *ci, const VkAllocationCallbacks *alloc, VkBuffer *buf) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkCreateBuffer fn = d ? d->CreateBuffer : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, ci, alloc, buf);
    if (r != VK_SUCCESS && ci) {
        fprintf(stderr, "[pvr_icd] CreateBuffer FAILED r=%d size=%llu usage=0x%x flags=0x%x\n",
                r, (unsigned long long)ci->size, ci->usage, ci->flags);
    } else if (r == VK_SUCCESS && buf && *buf) {
        bcn_on_create_buffer(dev, ci, *buf);
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkDestroyBuffer(
    VkDevice dev, VkBuffer buf, const VkAllocationCallbacks *alloc) {
    bcn_on_destroy_buffer(dev, buf);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkDestroyBuffer fn = d ? d->DestroyBuffer : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(dev, buf, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkBindBufferMemory(
    VkDevice dev, VkBuffer buf, VkDeviceMemory mem, VkDeviceSize off) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkBindBufferMemory fn = d ? d->BindBufferMemory : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, buf, mem, off);
    if (r == VK_SUCCESS) bcn_on_bind_buffer_memory(dev, buf, mem, off);
    else fprintf(stderr, "[pvr_icd] BindBufferMemory FAILED r=%d buf=%p mem=%p off=%llu\n",
                 r, (void *)buf, (void *)mem, (unsigned long long)off);
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkBindBufferMemory2(
    VkDevice dev, uint32_t count, const VkBindBufferMemoryInfo *infos) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkBindBufferMemory2 fn = d ? d->BindBufferMemory2 : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, count, infos);
    if (r == VK_SUCCESS && infos) {
        for (uint32_t i = 0; i < count; i++)
            bcn_on_bind_buffer_memory(dev, infos[i].buffer, infos[i].memory, infos[i].memoryOffset);
    } else if (r != VK_SUCCESS) {
        fprintf(stderr, "[pvr_icd] BindBufferMemory2 FAILED r=%d cnt=%u\n", r, count);
    }
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkMapMemory(
    VkDevice dev, VkDeviceMemory mem, VkDeviceSize off, VkDeviceSize sz, VkMemoryMapFlags flags, void **pp) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkMapMemory fn = d ? d->MapMemory : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, mem, off, sz, flags, pp);
    if (r == VK_SUCCESS && pp) bcn_on_map_memory(dev, mem, off, sz, *pp);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkUnmapMemory(VkDevice dev, VkDeviceMemory mem) {
    bcn_on_unmap_memory(dev, mem);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkUnmapMemory fn = d ? d->UnmapMemory : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(dev, mem);
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkMapMemory2(
    VkDevice dev, const VkMemoryMapInfoKHR *info, void **pp) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkMapMemory2KHR fn = d ? d->MapMemory2 : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, info, pp);
    if (r == VK_SUCCESS && info && pp) bcn_on_map_memory(dev, info->memory, info->offset, info->size, *pp);
    return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkUnmapMemory2(
    VkDevice dev, const VkMemoryUnmapInfoKHR *info) {
    if (info) bcn_on_unmap_memory(dev, info->memory);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkUnmapMemory2KHR fn = d ? d->UnmapMemory2 : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    return fn ? fn(dev, info) : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkAllocateCommandBuffers(
    VkDevice dev, const VkCommandBufferAllocateInfo *info, VkCommandBuffer *cmds) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkAllocateCommandBuffers fn = d ? d->AllocateCommandBuffers : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = fn(dev, info, cmds);
    if (r == VK_SUCCESS && info && cmds) bcn_on_allocate_cmd_bufs(dev, info, cmds);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkFreeCommandBuffers(
    VkDevice dev, VkCommandPool pool, uint32_t count, const VkCommandBuffer *cmds) {
    bcn_on_free_cmd_bufs(dev, count, cmds);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkFreeCommandBuffers fn = d ? d->FreeCommandBuffers : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(dev, pool, count, cmds);
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkBeginCommandBuffer(
    VkCommandBuffer cmd, const VkCommandBufferBeginInfo *info) {
    bcn_on_reset_cmd_buf(cmd);
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    if (cb && info) {
        cb->begin_flags = info->flags;
        cb->inh_rp = info->pInheritanceInfo ? info->pInheritanceInfo->renderPass : VK_NULL_HANDLE;
        const VkBaseInStructure *pn = (info->pInheritanceInfo) ? (const VkBaseInStructure *)info->pInheritanceInfo->pNext : NULL;
        cb->inh_stype = pn ? pn->sType : 0;
    }
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkBeginCommandBuffer fn = d ? d->BeginCommandBuffer : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    return fn ? fn(cmd, info) : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkResetCommandBuffer(
    VkCommandBuffer cmd, VkCommandBufferResetFlags flags) {
    bcn_on_reset_cmd_buf(cmd);
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkResetCommandBuffer fn = d ? d->ResetCommandBuffer : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    return fn ? fn(cmd, flags | VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT) : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkResetCommandPool(
    VkDevice dev, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    bcn_on_reset_cmd_pool(dev, pool);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkResetCommandPool fn = d ? d->ResetCommandPool : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    return fn ? fn(dev, pool, flags | VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT) : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL bcn_vkEndCommandBuffer(VkCommandBuffer cmd) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkEndCommandBuffer fn = d ? d->EndCommandBuffer : NULL;
    uint32_t copy_cnt = cb ? cb->copy_cnt : 0;
    int lvl = cb ? (int)cb->level : -1;
    uint32_t bflags = cb ? (uint32_t)cb->begin_flags : 0;
    void *rp = cb ? (void *)cb->inh_rp : NULL;
    int stype = cb ? (int)cb->inh_stype : 0;
    pthread_mutex_unlock(&g_bcn_lock);
    if (!fn) return VK_SUCCESS;
    VkResult r = fn(cmd);
    if (r == VK_SUCCESS) {
        if (lvl == VK_COMMAND_BUFFER_LEVEL_SECONDARY) {
            pthread_mutex_lock(&g_bcn_lock);
            g_sec_end_ok_cnt++;
            pthread_mutex_unlock(&g_bcn_lock);
        }
    } else {
        fprintf(stderr, "[pvr_icd] EndCommandBuffer FAILED r=%d cmd=%p lvl=%d flags=0x%x rp=%p stype=%d sec_alloc=%u sec_ok=%u bcn_copies=%u\n",
                r, (void *)cmd, lvl, bflags, rp, stype, g_sec_alloc_cnt, g_sec_end_ok_cnt, copy_cnt);
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkCmdExecuteCommands(
    VkCommandBuffer primary, uint32_t count, const VkCommandBuffer *secondaries) {
    for (uint32_t i = 0; i < count; i++) {
        execute_cmdbuf_decodes(secondaries[i]);
    }
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)primary);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkCmdExecuteCommands fn = d ? d->CmdExecuteCommands : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(primary, count, secondaries);
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkCmdPipelineBarrier(
    VkCommandBuffer cmd, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
    VkDependencyFlags depFlags, uint32_t memCnt, const VkMemoryBarrier *pMem,
    uint32_t bufCnt, const VkBufferMemoryBarrier *pBuf,
    uint32_t imgCnt, const VkImageMemoryBarrier *pImg) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkCmdPipelineBarrier fn = d ? d->CmdPipelineBarrier : NULL;
    int need_patch = 0;
    if (bcn_half_res_enabled() && imgCnt > 0 && pImg) {
        for (uint32_t i = 0; i < imgCnt; i++) {
            BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)pImg[i].image);
            if (img && img->drop_mip0) { need_patch = 1; break; }
        }
    }
    VkImageMemoryBarrier stack_b[16];
    VkImageMemoryBarrier *patched = NULL;
    if (need_patch) {
        patched = imgCnt <= 16 ? stack_b : (VkImageMemoryBarrier *)malloc(imgCnt * sizeof(VkImageMemoryBarrier));
        if (patched) {
            memcpy(patched, pImg, imgCnt * sizeof(VkImageMemoryBarrier));
            for (uint32_t i = 0; i < imgCnt; i++) {
                BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)patched[i].image);
                if (img && img->drop_mip0) {
                    remap_dropped_mip_range(img->real_mip_levels,
                                            &patched[i].subresourceRange.baseMipLevel,
                                            &patched[i].subresourceRange.levelCount);
                }
            }
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(cmd, srcStage, dstStage, depFlags, memCnt, pMem, bufCnt, pBuf, imgCnt, patched ? patched : pImg);
    if (patched && patched != stack_b) free(patched);
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkCmdPipelineBarrier2(
    VkCommandBuffer cmd, const VkDependencyInfo *pDep) {
    pthread_mutex_lock(&g_bcn_lock);
    BcnCmdBuf *cb = (BcnCmdBuf *)ptrmap_get(&g_cmd_map, (uintptr_t)cmd);
    BcnDevice *d = cb ? find_dev_locked(cb->dev) : g_devs;
    PFN_vkCmdPipelineBarrier2 fn = d ? d->CmdPipelineBarrier2 : NULL;
    int need_patch = 0;
    uint32_t imgCnt = pDep ? pDep->imageMemoryBarrierCount : 0;
    if (bcn_half_res_enabled() && imgCnt > 0 && pDep->pImageMemoryBarriers) {
        for (uint32_t i = 0; i < imgCnt; i++) {
            BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)pDep->pImageMemoryBarriers[i].image);
            if (img && img->drop_mip0) { need_patch = 1; break; }
        }
    }
    VkDependencyInfo dep_copy;
    VkImageMemoryBarrier2 stack_b[16];
    VkImageMemoryBarrier2 *patched = NULL;
    if (need_patch) {
        dep_copy = *pDep;
        patched = imgCnt <= 16 ? stack_b : (VkImageMemoryBarrier2 *)malloc(imgCnt * sizeof(VkImageMemoryBarrier2));
        if (patched) {
            memcpy(patched, pDep->pImageMemoryBarriers, imgCnt * sizeof(VkImageMemoryBarrier2));
            for (uint32_t i = 0; i < imgCnt; i++) {
                BcnImg *img = (BcnImg *)ptrmap_get(&g_img_map, (uintptr_t)patched[i].image);
                if (img && img->drop_mip0) {
                    remap_dropped_mip_range(img->real_mip_levels,
                                            &patched[i].subresourceRange.baseMipLevel,
                                            &patched[i].subresourceRange.levelCount);
                }
            }
            dep_copy.pImageMemoryBarriers = patched;
        }
    }
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(cmd, patched ? &dep_copy : pDep);
    if (patched && patched != stack_b) free(patched);
}

static VKAPI_ATTR void VKAPI_CALL bcn_vkDestroyCommandPool(
    VkDevice dev, VkCommandPool pool, const VkAllocationCallbacks *alloc) {
    bcn_on_destroy_cmd_pool(dev, pool);
    pthread_mutex_lock(&g_bcn_lock);
    BcnDevice *d = find_dev_locked(dev);
    PFN_vkDestroyCommandPool fn = d ? d->DestroyCommandPool : NULL;
    pthread_mutex_unlock(&g_bcn_lock);
    if (fn) fn(dev, pool, alloc);
}

PFN_vkVoidFunction bcn_get_device_proc_addr(VkDevice device, const char *pName, PFN_vkGetDeviceProcAddr real_gdpa) {
    if (!pName || !real_gdpa) return NULL;
    if (strcmp(pName, "vkCreateImageView") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkCreateImageView;
    if ((strcmp(pName, "vkGetDeviceImageMemoryRequirements") == 0 ||
         strcmp(pName, "vkGetDeviceImageMemoryRequirementsKHR") == 0) && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkGetDeviceImageMemoryRequirements;
    if (strcmp(pName, "vkCreateBuffer") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkCreateBuffer;
    if (strcmp(pName, "vkDestroyBuffer") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkDestroyBuffer;
    if (strcmp(pName, "vkGetBufferMemoryRequirements") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkGetBufferMemoryRequirements;
    if ((strcmp(pName, "vkGetBufferMemoryRequirements2") == 0 ||
         strcmp(pName, "vkGetBufferMemoryRequirements2KHR") == 0) && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkGetBufferMemoryRequirements2;
    if ((strcmp(pName, "vkGetDeviceBufferMemoryRequirements") == 0 ||
         strcmp(pName, "vkGetDeviceBufferMemoryRequirementsKHR") == 0) && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkGetDeviceBufferMemoryRequirements;
    if (strcmp(pName, "vkBindBufferMemory") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkBindBufferMemory;
    if ((strcmp(pName, "vkBindBufferMemory2") == 0 || strcmp(pName, "vkBindBufferMemory2KHR") == 0) &&
        real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkBindBufferMemory2;
    if (strcmp(pName, "vkMapMemory") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkMapMemory;
    if (strcmp(pName, "vkUnmapMemory") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkUnmapMemory;
    if ((strcmp(pName, "vkMapMemory2") == 0 || strcmp(pName, "vkMapMemory2KHR") == 0) &&
        real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkMapMemory2;
    if ((strcmp(pName, "vkUnmapMemory2") == 0 || strcmp(pName, "vkUnmapMemory2KHR") == 0) &&
        real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkUnmapMemory2;
    if (strcmp(pName, "vkAllocateCommandBuffers") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkAllocateCommandBuffers;
    if (strcmp(pName, "vkFreeCommandBuffers") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkFreeCommandBuffers;
    if (strcmp(pName, "vkBeginCommandBuffer") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkBeginCommandBuffer;
    if (strcmp(pName, "vkResetCommandBuffer") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkResetCommandBuffer;
    if (strcmp(pName, "vkResetCommandPool") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkResetCommandPool;
    if (strcmp(pName, "vkDestroyCommandPool") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkDestroyCommandPool;
    if (strcmp(pName, "vkEndCommandBuffer") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkEndCommandBuffer;
    if (strcmp(pName, "vkCmdExecuteCommands") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkCmdExecuteCommands;
    if (strcmp(pName, "vkCmdPipelineBarrier") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkCmdPipelineBarrier;
    if ((strcmp(pName, "vkCmdPipelineBarrier2") == 0 || strcmp(pName, "vkCmdPipelineBarrier2KHR") == 0) &&
        real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_vkCmdPipelineBarrier2;
    if (strcmp(pName, "vkCmdCopyBufferToImage") == 0 && real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_cmd_copy_buffer_to_image;
    if ((strcmp(pName, "vkCmdCopyBufferToImage2") == 0 || strcmp(pName, "vkCmdCopyBufferToImage2KHR") == 0) &&
        real_gdpa(device, pName))
        return (PFN_vkVoidFunction)bcn_cmd_copy_buffer_to_image2;
    return NULL;
}
