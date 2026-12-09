#ifndef BCN_EMU_H
#define BCN_EMU_H

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 1 if format is VK_FORMAT_BC1_* through VK_FORMAT_BC7_*, else 0. */
int bcn_is_bc_format(VkFormat fmt);

/* Maps a BC1..BC7 format to its uncompressed RGBA8/R8/RG8/RGBA16F target format. */
VkFormat bcn_map_format(VkFormat fmt);

/* Instance-level hooks */
void bcn_register_instance(VkInstance instance, PFN_vkGetInstanceProcAddr gipa);
void bcn_patch_features(VkPhysicalDeviceFeatures *f);
void bcn_patch_properties(VkPhysicalDeviceProperties *p);
void bcn_patch_format_properties(VkPhysicalDevice phys, VkFormat fmt, VkFormatProperties *props);
void bcn_patch_format_properties2(VkPhysicalDevice phys, VkFormat fmt, VkFormatProperties2 *props2);
VkResult bcn_get_image_format_props(
    VkPhysicalDevice phys, VkFormat format, VkImageType type, VkImageTiling tiling,
    VkImageUsageFlags usage, VkImageCreateFlags flags,
    VkImageFormatProperties *pImageFormatProperties,
    PFN_vkGetPhysicalDeviceImageFormatProperties real_fn);
VkResult bcn_get_image_format_props2(
    VkPhysicalDevice phys, const VkPhysicalDeviceImageFormatInfo2 *pInfo,
    VkImageFormatProperties2 *pProps,
    PFN_vkGetPhysicalDeviceImageFormatProperties2 real_fn);

/* Device creation / teardown hooks */
void bcn_strip_create_device_bc_feature(const VkDeviceCreateInfo *in,
                                        VkDeviceCreateInfo *out,
                                        VkPhysicalDeviceFeatures *out_feats,
                                        VkPhysicalDeviceFeatures2 *out_feats2_copy,
                                        void **out_pnext_storage);
void bcn_free_create_device_storage(void *pnext_storage);
void bcn_register_device(VkPhysicalDevice phys, VkDevice device, PFN_vkGetDeviceProcAddr gdpa);
void bcn_unregister_device(VkDevice device);

/* Image & ImageView hooks */
VkResult bcn_create_image(VkDevice device, const VkImageCreateInfo *pCreateInfo,
                          const VkAllocationCallbacks *pAllocator, VkImage *pImage,
                          PFN_vkCreateImage real_fn);
void bcn_destroy_image(VkDevice device, VkImage image);
VkResult bcn_create_image_view(VkDevice device, const VkImageViewCreateInfo *pCreateInfo,
                               const VkAllocationCallbacks *pAllocator, VkImageView *pView,
                               PFN_vkCreateImageView real_fn);
void bcn_get_device_image_mem_req(VkDevice device, const VkDeviceImageMemoryRequirements *pInfo,
                                  VkMemoryRequirements2 *pMemoryRequirements,
                                  PFN_vkGetDeviceImageMemoryRequirements real_fn);

/* Memory & Buffer tracking hooks */
void bcn_on_allocate_memory(VkDevice device, const VkMemoryAllocateInfo *pInfo, VkDeviceMemory mem);
void bcn_on_free_memory(VkDevice device, VkDeviceMemory mem);
void bcn_on_map_memory(VkDevice device, VkDeviceMemory mem, VkDeviceSize offset, VkDeviceSize size, void *ptr);
void bcn_on_unmap_memory(VkDevice device, VkDeviceMemory mem);
void bcn_on_create_buffer(VkDevice device, const VkBufferCreateInfo *pInfo, VkBuffer buf);
void bcn_on_destroy_buffer(VkDevice device, VkBuffer buf);
void bcn_on_bind_buffer_memory(VkDevice device, VkBuffer buf, VkDeviceMemory mem, VkDeviceSize offset);

/* Command pool / buffer lifecycle & copy hooks */
void bcn_on_allocate_cmd_bufs(VkDevice device, const VkCommandBufferAllocateInfo *pInfo, const VkCommandBuffer *pCmds);
void bcn_on_free_cmd_bufs(VkDevice device, uint32_t count, const VkCommandBuffer *pCmds);
void bcn_on_reset_cmd_buf(VkCommandBuffer cmd);
void bcn_on_reset_cmd_pool(VkDevice device, VkCommandPool pool);
void bcn_on_destroy_cmd_pool(VkDevice device, VkCommandPool pool);

/* Intercepted copy & submit hooks */
void bcn_cmd_copy_buffer_to_image(
    VkCommandBuffer cmd, VkBuffer srcBuffer, VkImage dstImage, VkImageLayout dstImageLayout,
    uint32_t regionCount, const VkBufferImageCopy *pRegions);
void bcn_cmd_copy_buffer_to_image2(
    VkCommandBuffer cmd, const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo);
void bcn_pre_queue_submit(uint32_t submitCount, const VkSubmitInfo *pSubmits);
void bcn_pre_queue_submit2(uint32_t submitCount, const VkSubmitInfo2 *pSubmits);

/* Device proc lookup for bcn-only hooks */
PFN_vkVoidFunction bcn_get_device_proc_addr(VkDevice device, const char *pName, PFN_vkGetDeviceProcAddr real_gdpa);

#ifdef __cplusplus
}
#endif

#endif /* BCN_EMU_H */
