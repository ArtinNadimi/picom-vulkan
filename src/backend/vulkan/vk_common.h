// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Picom Vulkan Backend Contributors

#pragma once

#define VK_USE_PLATFORM_XCB_KHR
#include <vulkan/vulkan.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <uthash.h>
#include <xcb/xcb.h>

#ifdef CONFIG_VULKAN_XSHM
#include <xcb/shm.h>
#endif

#include <picom/backend.h>
#include <picom/types.h>

#include "backend/backend.h"
#include "backend/backend_common.h"
#include "utils/list.h"

#define VK_MAX_FRAMES_IN_FLIGHT 2

struct vk_vertex {
	float pos[2];
	float texcoord[2];
};

struct vk_blit_pc {
	float target_size[2];
	float effective_size[2];
	float tint[4];
	float mask_offset[2];
	float inv_tex_size[2];
	float corner_radius;
	float border_width;
	float mask_corner_radius;
	int32_t invert_color;
	int32_t has_mask;
	int32_t mask_inverted;
	int32_t is_mask_target;
};

struct vk_alpha_pc {
	float target_size[2];
	float alpha;
};

struct vk_image {
	enum backend_image_format format;
	ivec2 size;
	xcb_pixmap_t pixmap;
	int depth;
	bool is_back_buffer;

	VkImage image;
	VkImageView view;
	VkDeviceMemory memory;
	VkFramebuffer framebuffer_bgra;
	VkFramebuffer framebuffer_r8;
	VkFormat vk_format;
	VkImageLayout current_layout;

	bool dirty;
	int dirty_x1, dirty_y1, dirty_x2, dirty_y2;

	struct list_node siblings;
	UT_hash_handle hh;
};

struct vk_garbage_node {
	VkFramebuffer fb_bgra;
	VkFramebuffer fb_r8;
	VkImageView view;
	VkImage image;
	VkBuffer buffer;
	VkDeviceMemory memory;
	void *mapped;
	struct vk_garbage_node *next;
};

struct vk_frame_ctx {
	VkCommandPool cmd_pool;
	VkCommandBuffer cmd_buf;
	VkFence in_flight_fence;
	VkSemaphore image_available_sem;
	VkSemaphore render_finished_sem;
	VkDescriptorPool desc_pool;

	VkBuffer vbo;
	VkDeviceMemory vbo_mem;
	void *vbo_mapped;
	size_t vbo_capacity;
	size_t vbo_offset;

	VkBuffer ibo;
	VkDeviceMemory ibo_mem;
	void *ibo_mapped;
	size_t ibo_capacity;
	size_t ibo_offset;

	VkBuffer staging_buf;
	VkDeviceMemory staging_mem;
	void *staging_mapped;
	size_t staging_capacity;
	size_t staging_offset;

	struct vk_garbage_node *garbage;
};

struct vk_data {
	struct backend_base base;
	xcb_window_t target_win;
	ivec2 root_size;

	VkInstance instance;
	VkPhysicalDevice physical_device;
	VkDevice device;
	VkQueue graphics_queue;
	uint32_t graphics_queue_family;
	VkPhysicalDeviceMemoryProperties mem_props;

	VkSurfaceKHR surface;
	VkSwapchainKHR swapchain;
	VkFormat swapchain_format;
	VkExtent2D swapchain_extent;
	uint32_t swapchain_image_count;
	VkImage *swapchain_images;
	VkImageLayout *swapchain_layouts;
	int *swapchain_ages;
	uint32_t current_swapchain_idx;
	bool swapchain_acquired;
	bool swapchain_dirty;
	bool vsync_enabled;

	struct vk_frame_ctx frames[VK_MAX_FRAMES_IN_FLIGHT];
	uint32_t cur_frame;
	bool cmd_recording;

	// Active batched render pass state (avoids GMEM flush/reload per window on Adreno)
	struct vk_image *active_rp_target;
	VkPipeline bound_pipe;
	bool buffers_bound;

	// Render passes (LOAD_OP_LOAD, keeping previous target contents)
	VkRenderPass rp_bgra;
	VkRenderPass rp_r8;

	// Descriptor & Pipeline layouts
	VkDescriptorSetLayout desc_set_layout;
	VkPipelineLayout blit_pipeline_layout;
	VkPipeline blit_pipeline_bgra;
	VkPipeline blit_pipeline_r8;
	VkPipeline blit_fast_blend_bgra;
	VkPipeline blit_fast_opaque_bgra;

	VkPipelineLayout alpha_pipeline_layout;
	VkPipeline alpha_pipeline_bgra;
	VkPipeline alpha_pipeline_r8;

	// Samplers
	VkSampler sampler_linear;
	VkSampler sampler_nearest;

	// 1x1 white dummy mask texture
	struct vk_image *dummy_mask;
	struct vk_image back_buffer;

	// Tracked images
	struct vk_image *pixmap_images;
	struct list_node non_pixmap_images;

	// Reusable XShm segment for fast pixmap capture
#ifdef CONFIG_VULKAN_XSHM
	bool shm_available;
	int shm_id;
	void *shm_addr;
	size_t shm_size;
	xcb_shm_seg_t shm_seg;
#endif

	uint64_t frame_id;
	struct timespec frame_start_ts;
	struct timespec last_render_ts;
	bool has_last_render_ts;
};

extern const struct backend_operations vk_ops;

// vk_core.c helpers
uint32_t vk_find_memory_type(struct vk_data *vk, uint32_t type_filter,
                             VkMemoryPropertyFlags properties);
bool vk_create_buffer(struct vk_data *vk, VkDeviceSize size, VkBufferUsageFlags usage,
                      VkMemoryPropertyFlags properties, VkBuffer *out_buf,
                      VkDeviceMemory *out_mem);
void vk_transition_image_cmd(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
                             VkImageLayout new_layout);
void vk_transition_vk_image(VkCommandBuffer cmd, struct vk_image *img,
                            VkImageLayout new_layout);
VkCommandBuffer vk_ensure_cmd(struct vk_data *vk);
bool vk_recreate_swapchain(struct vk_data *vk);
void vk_end_active_rp(struct vk_data *vk);
void *vk_alloc_frame_staging(struct vk_data *vk, size_t size, VkBuffer *out_buf,
                             VkDeviceSize *out_offset);
void vk_flush_frame_garbage(struct vk_data *vk, struct vk_frame_ctx *f);
struct vk_frame_ctx *vk_garbage_frame(struct vk_data *vk);

#include <time.h>
static inline uint64_t vk_clock_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
/// Debug statistics, logged once per second from vk_stats_tick().
extern uint64_t vk_st_fence_us, vk_st_acq_us, vk_st_pres_us, vk_st_frames,
    vk_st_binds, vk_st_undef;
void vk_stats_tick(void);

// vk_image.c
image_handle vk_new_image(struct backend_base *base, enum backend_image_format format,
                          ivec2 size);
image_handle vk_new_image_from_pixels(struct backend_base *base,
                                      enum backend_image_format format, ivec2 size,
                                      int stride, const uint8_t *pixels);
image_handle vk_bind_pixmap(struct backend_base *base, xcb_pixmap_t pixmap,
                            struct xvisual_info fmt);
xcb_pixmap_t vk_release_image(struct backend_base *base, image_handle image);
image_handle vk_back_buffer(struct backend_base *base);
uint32_t vk_image_capabilities(struct backend_base *base, image_handle image);
bool vk_is_format_supported(struct backend_base *base, enum backend_image_format format);
bool vk_sync_pixmap(struct vk_data *vk, VkCommandBuffer cmd, struct vk_image *img);
void vk_invalidate_image(struct backend_base *base, image_handle image, int x, int y,
                         int w, int h);
void vk_destroy_image_resources(struct vk_data *vk, struct vk_image *img);

// vk_render.c
void vk_prepare(struct backend_base *base, const region_t *reg_damage);
bool vk_blit(struct backend_base *base, ivec2 origin, image_handle target,
             const struct backend_blit_args *args);
bool vk_apply_alpha(struct backend_base *base, image_handle target, double alpha,
                    const region_t *region);
bool vk_copy_area(struct backend_base *base, ivec2 origin, image_handle target,
                  image_handle source, const region_t *region);
bool vk_copy_area_quantize(struct backend_base *base, ivec2 origin, image_handle target,
                           image_handle source, const region_t *region);
bool vk_clear(struct backend_base *base, image_handle target, struct color color);
bool vk_present(struct backend_base *base);
int vk_buffer_age(struct backend_base *base);
int vk_max_buffer_age(struct backend_base *base);
bool vk_last_render_time(struct backend_base *base, struct timespec *ts);
uint32_t vk_quirks(struct backend_base *base);
void vk_version(struct backend_base *base, uint64_t *major, uint64_t *minor);
void *vk_create_blur_context(struct backend_base *base, enum blur_method method,
                             enum backend_image_format format, struct blur_args *args);
void vk_destroy_blur_context(struct backend_base *base, void *ctx);
void vk_get_blur_size(void *blur_context, int *width, int *height);
bool vk_blur(struct backend_base *base, ivec2 origin, image_handle target,
             const struct backend_blur_args *args);
