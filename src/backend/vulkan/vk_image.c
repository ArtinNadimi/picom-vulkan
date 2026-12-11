// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Picom Vulkan Backend Contributors

#include <stdlib.h>
#include <string.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif
#ifdef CONFIG_VULKAN_XSHM
#include <sys/ipc.h>
#include <sys/shm.h>
#endif

#include "common.h"
#include "compiler.h"
#include "log.h"
#include "utils/misc.h"
#include "utils/uthash_extra.h"
#include "x.h"

#include "vk_common.h"

static bool vk_create_image_resources(struct vk_data *vk, struct vk_image *img,
                                      bool is_pixmap) {
	img->vk_format = (img->format == BACKEND_IMAGE_FORMAT_MASK)
	                     ? VK_FORMAT_R8_UNORM
	                     : VK_FORMAT_B8G8R8A8_UNORM;
	img->current_layout = VK_IMAGE_LAYOUT_UNDEFINED;

	VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT |
	                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
	                          VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if (!is_pixmap) {
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}

	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = img->vk_format,
	    .extent = {(uint32_t)img->size.width, (uint32_t)img->size.height, 1},
	    .mipLevels = 1,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = usage,
	    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vkCreateImage(vk->device, &ici, NULL, &img->image) != VK_SUCCESS) {
		log_error("vkCreateImage failed for %dx%d", img->size.width, img->size.height);
		return false;
	}

	VkMemoryRequirements mem_reqs;
	vkGetImageMemoryRequirements(vk->device, img->image, &mem_reqs);

	uint32_t mem_type = vk_find_memory_type(vk, mem_reqs.memoryTypeBits,
	                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (mem_type == UINT32_MAX) {
		mem_type = vk_find_memory_type(vk, mem_reqs.memoryTypeBits, 0);
	}
	if (mem_type == UINT32_MAX) {
		return false;
	}

	VkMemoryAllocateInfo mai = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .allocationSize = mem_reqs.size,
	    .memoryTypeIndex = mem_type,
	};
	if (vkAllocateMemory(vk->device, &mai, NULL, &img->memory) != VK_SUCCESS) {
		return false;
	}
	vkBindImageMemory(vk->device, img->image, img->memory, 0);

	VkImageViewCreateInfo ivci = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
	    .image = img->image,
	    .viewType = VK_IMAGE_VIEW_TYPE_2D,
	    .format = img->vk_format,
	    .subresourceRange = {
	        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	        .baseMipLevel = 0,
	        .levelCount = 1,
	        .baseArrayLayer = 0,
	        .layerCount = 1,
	    },
	};
	if (vkCreateImageView(vk->device, &ivci, NULL, &img->view) != VK_SUCCESS) {
		return false;
	}

	if (!is_pixmap) {
		VkRenderPass rp = (img->format == BACKEND_IMAGE_FORMAT_MASK)
		                      ? vk->rp_r8
		                      : vk->rp_bgra;
		VkFramebufferCreateInfo fbci = {
		    .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
		    .renderPass = rp,
		    .attachmentCount = 1,
		    .pAttachments = &img->view,
		    .width = (uint32_t)img->size.width,
		    .height = (uint32_t)img->size.height,
		    .layers = 1,
		};
		VkFramebuffer fb = VK_NULL_HANDLE;
		if (vkCreateFramebuffer(vk->device, &fbci, NULL, &fb) != VK_SUCCESS) {
			return false;
		}
		if (img->format == BACKEND_IMAGE_FORMAT_MASK) {
			img->framebuffer_r8 = fb;
		} else {
			img->framebuffer_bgra = fb;
		}
	}

	return true;
}

void vk_destroy_image_resources(struct vk_data *vk, struct vk_image *img) {
	if (img->is_back_buffer || vk->device == VK_NULL_HANDLE) {
		return;
	}
	// The image may be the target of the render pass currently being recorded. Close
	// it now: otherwise active_rp_target dangles, and if the allocator hands the same
	// address to a new image, vk_begin_rp_for_target() would believe that new image
	// already has an open render pass and draw into the destroyed framebuffer.
	if (vk->active_rp_target == img) {
		vk_end_active_rp(vk);
	}
	struct vk_frame_ctx *f = vk_garbage_frame(vk);
	if (f->cmd_pool != VK_NULL_HANDLE) {
		auto g = ccalloc(1, struct vk_garbage_node);
		g->fb_bgra = img->framebuffer_bgra;
		g->fb_r8 = img->framebuffer_r8;
		g->view = img->view;
		g->image = img->image;
		g->memory = img->memory;
		g->next = f->garbage;
		f->garbage = g;
	} else {
		if (img->framebuffer_bgra) vkDestroyFramebuffer(vk->device, img->framebuffer_bgra, NULL);
		if (img->framebuffer_r8) vkDestroyFramebuffer(vk->device, img->framebuffer_r8, NULL);
		if (img->view) vkDestroyImageView(vk->device, img->view, NULL);
		if (img->image) vkDestroyImage(vk->device, img->image, NULL);
		if (img->memory) vkFreeMemory(vk->device, img->memory, NULL);
	}
	img->framebuffer_bgra = VK_NULL_HANDLE;
	img->framebuffer_r8 = VK_NULL_HANDLE;
	img->view = VK_NULL_HANDLE;
	img->image = VK_NULL_HANDLE;
	img->memory = VK_NULL_HANDLE;
}

image_handle vk_new_image(struct backend_base *base, enum backend_image_format format,
                          ivec2 size) {
	auto vk = (struct vk_data *)base;
	if (size.width <= 0 || size.height <= 0) {
		size.width = 1;
		size.height = 1;
	}
	auto img = ccalloc(1, struct vk_image);
	img->format = format;
	img->size = size;
	if (!vk_create_image_resources(vk, img, false)) {
		vk_destroy_image_resources(vk, img);
		free(img);
		return NULL;
	}
	list_insert_after(&vk->non_pixmap_images, &img->siblings);
	return (image_handle)img;
}

image_handle vk_new_image_from_pixels(struct backend_base *base,
                                      enum backend_image_format format, ivec2 size,
                                      int stride, const uint8_t *pixels) {
	auto vk = (struct vk_data *)base;
	auto img = (struct vk_image *)vk_new_image(base, format, size);
	if (!img) {
		return NULL;
	}

	size_t bpp = (format == BACKEND_IMAGE_FORMAT_MASK) ? 1 : 4;
	size_t dst_stride = (size_t)size.width * bpp;
	size_t total_size = dst_stride * (size_t)size.height;

	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	VkBuffer stg_buf = VK_NULL_HANDLE;
	VkDeviceSize stg_off = 0;
	auto dst = (uint8_t *)vk_alloc_frame_staging(vk, total_size, &stg_buf, &stg_off);
	if (!dst) {
		vk_release_image(base, (image_handle)img);
		return NULL;
	}

	for (int y = 0; y < size.height; y++) {
		const uint8_t *src_row = pixels + (size_t)y * (size_t)stride;
		uint8_t *dst_row = dst + (size_t)y * dst_stride;
		if (bpp == 1) {
			memcpy(dst_row, src_row, dst_stride);
		} else {
			// Input is RGBA, Vulkan image is BGRA
			for (int x = 0; x < size.width; x++) {
				dst_row[x * 4 + 0] = src_row[x * 4 + 2];
				dst_row[x * 4 + 1] = src_row[x * 4 + 1];
				dst_row[x * 4 + 2] = src_row[x * 4 + 0];
				dst_row[x * 4 + 3] = src_row[x * 4 + 3];
			}
		}
	}

	vk_end_active_rp(vk);
	vk_transition_vk_image(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy region = {
	    .bufferOffset = stg_off,
	    .bufferRowLength = 0,
	    .bufferImageHeight = 0,
	    .imageSubresource = {
	        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	        .mipLevel = 0,
	        .baseArrayLayer = 0,
	        .layerCount = 1,
	    },
	    .imageOffset = {0, 0, 0},
	    .imageExtent = {(uint32_t)size.width, (uint32_t)size.height, 1},
	};
	vkCmdCopyBufferToImage(cmd, stg_buf, img->image,
	                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
	vk_transition_vk_image(cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

	return (image_handle)img;
}

image_handle vk_bind_pixmap(struct backend_base *base, xcb_pixmap_t pixmap,
                            struct xvisual_info fmt) {
	auto vk = (struct vk_data *)base;
	struct vk_image *existing = NULL;
	HASH_FIND_INT(vk->pixmap_images, &pixmap, existing);
	if (existing) {
		log_error("Pixmap %#010x is already bound to an image", pixmap);
		return NULL;
	}

	auto geom = xcb_get_geometry_reply(base->c->c, xcb_get_geometry(base->c->c, pixmap), NULL);
	if (!geom) {
		log_error("Failed to get geometry for pixmap %#010x", pixmap);
		return NULL;
	}

	auto img = ccalloc(1, struct vk_image);
	img->format = BACKEND_IMAGE_FORMAT_PIXMAP;
	img->pixmap = pixmap;
	img->size = (ivec2){geom->width, geom->height};
	img->depth = fmt.visual_depth > 0 ? fmt.visual_depth : geom->depth;
	img->dirty = true;
	img->dirty_x1 = 0;
	img->dirty_y1 = 0;
	img->dirty_x2 = img->size.width;
	img->dirty_y2 = img->size.height;
	free(geom);

	if (!vk_create_image_resources(vk, img, true)) {
		vk_destroy_image_resources(vk, img);
		free(img);
		return NULL;
	}

	HASH_ADD_INT(vk->pixmap_images, pixmap, img);
	return (image_handle)img;
}

void vk_invalidate_image(struct backend_base *base attr_unused, image_handle image,
                         int x, int y, int w, int h) {
	auto img = (struct vk_image *)image;
	if (!img || img->pixmap == XCB_NONE || w <= 0 || h <= 0) {
		return;
	}
	int x1 = x < 0 ? 0 : x;
	int y1 = y < 0 ? 0 : y;
	int x2 = x + w > img->size.width ? img->size.width : x + w;
	int y2 = y + h > img->size.height ? img->size.height : y + h;
	if (x1 >= x2 || y1 >= y2) {
		return;
	}
	if (!img->dirty) {
		img->dirty_x1 = x1;
		img->dirty_y1 = y1;
		img->dirty_x2 = x2;
		img->dirty_y2 = y2;
		img->dirty_rects[0] = (rect_t){x1, y1, x2, y2};
		img->num_dirty_rects = 1;
		img->dirty = true;
	} else {
		if (x1 < img->dirty_x1) img->dirty_x1 = x1;
		if (y1 < img->dirty_y1) img->dirty_y1 = y1;
		if (x2 > img->dirty_x2) img->dirty_x2 = x2;
		if (y2 > img->dirty_y2) img->dirty_y2 = y2;
		if (img->num_dirty_rects > 0) {
			bool merged = false;
			for (int i = 0; i < img->num_dirty_rects; i++) {
				rect_t *r = &img->dirty_rects[i];
				if (x1 <= r->x2 && x2 >= r->x1 && y1 <= r->y2 && y2 >= r->y1) {
					if (x1 < r->x1) r->x1 = x1;
					if (y1 < r->y1) r->y1 = y1;
					if (x2 > r->x2) r->x2 = x2;
					if (y2 > r->y2) r->y2 = y2;
					merged = true;
					break;
				}
			}
			if (!merged) {
				if (img->num_dirty_rects < VK_MAX_DIRTY_RECTS) {
					img->dirty_rects[img->num_dirty_rects++] = (rect_t){x1, y1, x2, y2};
				} else {
					// Coalesce into bounding box
					img->num_dirty_rects = 0;
				}
			}
		}
	}
}

xcb_pixmap_t vk_release_image(struct backend_base *base, image_handle image) {
	auto vk = (struct vk_data *)base;
	auto img = (struct vk_image *)image;
	if (img->is_back_buffer) {
		return XCB_NONE;
	}
	xcb_pixmap_t pixmap = XCB_NONE;
	if (img->pixmap) {
		HASH_DEL(vk->pixmap_images, img);
		pixmap = img->pixmap;
	} else {
		list_remove(&img->siblings);
	}
	vk_destroy_image_resources(vk, img);
	free(img);
	return pixmap;
}

image_handle vk_back_buffer(struct backend_base *base) {
	auto vk = (struct vk_data *)base;
	return (image_handle)&vk->back_buffer;
}

uint32_t vk_image_capabilities(struct backend_base *base attr_unused, image_handle image) {
	auto img = (struct vk_image *)image;
	if (img->is_back_buffer) {
		return BACKEND_IMAGE_CAP_DST;
	}
	if (img->pixmap != XCB_NONE) {
		return BACKEND_IMAGE_CAP_SRC;
	}
	return BACKEND_IMAGE_CAP_SRC | BACKEND_IMAGE_CAP_DST;
}

bool vk_is_format_supported(struct backend_base *base attr_unused,
                            enum backend_image_format format) {
	return format == BACKEND_IMAGE_FORMAT_PIXMAP || format == BACKEND_IMAGE_FORMAT_MASK;
}

static void copy_bgra_pixels(uint8_t * restrict dst, const uint8_t * restrict src,
                             size_t nbytes, int depth) {
	if (depth == 32) {
		memcpy(dst, src, nbytes);
		return;
	}

	// For 24-bit XRGB pixmaps, force alpha byte (index 3 in little-endian BGRA) to 0xFF
	size_t i = 0;
#ifdef __aarch64__
	uint8x16_t alpha_mask = vreinterpretq_u8_u32(vdupq_n_u32(0xFF000000U));
	for (; i + 64 <= nbytes; i += 64) {
		__builtin_prefetch(src + i + 256, 0, 0);
		uint8x16_t v0 = vorrq_u8(vld1q_u8(src + i + 0), alpha_mask);
		uint8x16_t v1 = vorrq_u8(vld1q_u8(src + i + 16), alpha_mask);
		uint8x16_t v2 = vorrq_u8(vld1q_u8(src + i + 32), alpha_mask);
		uint8x16_t v3 = vorrq_u8(vld1q_u8(src + i + 48), alpha_mask);
		vst1q_u8(dst + i + 0, v0);
		vst1q_u8(dst + i + 16, v1);
		vst1q_u8(dst + i + 32, v2);
		vst1q_u8(dst + i + 48, v3);
	}
	for (; i + 16 <= nbytes; i += 16) {
		uint8x16_t v = vorrq_u8(vld1q_u8(src + i), alpha_mask);
		vst1q_u8(dst + i, v);
	}
#endif
	for (; i + 4 <= nbytes; i += 4) {
		dst[i + 0] = src[i + 0];
		dst[i + 1] = src[i + 1];
		dst[i + 2] = src[i + 2];
		dst[i + 3] = 0xFF;
	}
}

#ifdef CONFIG_VULKAN_XSHM
static bool vk_ensure_shm(struct vk_data *vk, size_t needed) {
	if (vk->shm_size >= needed && vk->shm_seg != 0) {
		return true;
	}
	if (vk->shm_seg) {
		xcb_shm_detach(vk->base.c->c, vk->shm_seg);
		vk->shm_seg = 0;
	}
	if (vk->shm_addr && vk->shm_addr != (void *)-1) {
		shmdt(vk->shm_addr);
		vk->shm_addr = NULL;
	}
	if (vk->shm_id >= 0) {
		shmctl(vk->shm_id, IPC_RMID, NULL);
		vk->shm_id = -1;
	}

	size_t alloc_size = needed;
	if (alloc_size < 4 * 1024 * 1024) {
		alloc_size = 4 * 1024 * 1024;
	}
	int shmid = shmget(IPC_PRIVATE, alloc_size, IPC_CREAT | 0600);
	if (shmid < 0) {
		return false;
	}
	void *addr = shmat(shmid, NULL, 0);
	if (addr == (void *)-1) {
		shmctl(shmid, IPC_RMID, NULL);
		return false;
	}

	xcb_shm_seg_t seg = xcb_generate_id(vk->base.c->c);
	xcb_void_cookie_t cookie =
	    xcb_shm_attach_checked(vk->base.c->c, seg, (uint32_t)shmid, 0);
	xcb_generic_error_t *err = xcb_request_check(vk->base.c->c, cookie);
	if (err) {
		free(err);
		shmdt(addr);
		shmctl(shmid, IPC_RMID, NULL);
		return false;
	}

	vk->shm_id = shmid;
	vk->shm_addr = addr;
	vk->shm_size = alloc_size;
	vk->shm_seg = seg;
	return true;
}
#endif

static bool vk_sync_rect(struct vk_data *vk, VkCommandBuffer cmd, struct vk_image *img,
                         int dx, int dy, int dw, int dh) {
	size_t nbytes = (size_t)dw * (size_t)dh * 4;
	VkBuffer stg_buf = VK_NULL_HANDLE;
	VkDeviceSize stg_off = 0;
	auto stg_dst = (uint8_t *)vk_alloc_frame_staging(vk, nbytes, &stg_buf, &stg_off);
	if (!stg_dst) {
		return false;
	}

	bool copied = false;
#ifdef CONFIG_VULKAN_XSHM
	if (vk->shm_available && vk_ensure_shm(vk, nbytes)) {
		xcb_shm_get_image_cookie_t cookie = xcb_shm_get_image(
		    vk->base.c->c, img->pixmap, (int16_t)dx, (int16_t)dy,
		    (uint16_t)dw, (uint16_t)dh, ~0U, XCB_IMAGE_FORMAT_Z_PIXMAP,
		    vk->shm_seg, 0);
		xcb_shm_get_image_reply_t *rep =
		    xcb_shm_get_image_reply(vk->base.c->c, cookie, NULL);
		if (rep) {
			if (rep->size >= nbytes) {
				copy_bgra_pixels(stg_dst, (const uint8_t *)vk->shm_addr,
				                 nbytes, img->depth);
				copied = true;
			}
			free(rep);
		}
	}
#endif

	if (!copied) {
		xcb_get_image_cookie_t cookie = xcb_get_image(
		    vk->base.c->c, XCB_IMAGE_FORMAT_Z_PIXMAP, img->pixmap,
		    (int16_t)dx, (int16_t)dy, (uint16_t)dw, (uint16_t)dh, ~0U);
		xcb_get_image_reply_t *rep =
		    xcb_get_image_reply(vk->base.c->c, cookie, NULL);
		if (!rep) {
			return false;
		}
		int len = xcb_get_image_data_length(rep);
		if ((size_t)len >= nbytes) {
			copy_bgra_pixels(stg_dst, xcb_get_image_data(rep), nbytes,
			                 img->depth);
			copied = true;
		}
		free(rep);
	}

	if (!copied) {
		return false;
	}

	vk_transition_vk_image(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy region = {
	    .bufferOffset = stg_off,
	    .bufferRowLength = 0,
	    .bufferImageHeight = 0,
	    .imageSubresource = {
	        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	        .mipLevel = 0,
	        .baseArrayLayer = 0,
	        .layerCount = 1,
	    },
	    .imageOffset = {dx, dy, 0},
	    .imageExtent = {(uint32_t)dw, (uint32_t)dh, 1},
	};
	vkCmdCopyBufferToImage(cmd, stg_buf, img->image,
	                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
	return true;
}

bool vk_sync_pixmap(struct vk_data *vk, VkCommandBuffer cmd, struct vk_image *img) {
	if (img->pixmap == XCB_NONE || !img->dirty) {
		return true;
	}
	if (img->size.width <= 0 || img->size.height <= 0) {
		img->dirty = false;
		return true;
	}

	int bw = img->dirty_x2 - img->dirty_x1;
	int bh = img->dirty_y2 - img->dirty_y1;
	if (img->current_layout == VK_IMAGE_LAYOUT_UNDEFINED || bw <= 0 || bh <= 0) {
		if (!vk_sync_rect(vk, cmd, img, 0, 0, img->size.width, img->size.height)) {
			return false;
		}
	} else if (img->num_dirty_rects > 1) {
		uint64_t sum_area = 0;
		uint64_t bbox_area = (uint64_t)bw * (uint64_t)bh;
		for (int i = 0; i < img->num_dirty_rects; i++) {
			rect_t *r = &img->dirty_rects[i];
			sum_area += (uint64_t)(r->x2 - r->x1) * (uint64_t)(r->y2 - r->y1);
		}
		if (sum_area * 2 < bbox_area) {
#ifdef CONFIG_VULKAN_XSHM
			size_t total_shm = 0;
			size_t rect_offs[VK_MAX_DIRTY_RECTS];
			size_t rect_bytes[VK_MAX_DIRTY_RECTS];
			for (int i = 0; i < img->num_dirty_rects; i++) {
				rect_t *r = &img->dirty_rects[i];
				size_t nb = (size_t)(r->x2 - r->x1) * (size_t)(r->y2 - r->y1) * 4;
				rect_offs[i] = total_shm;
				rect_bytes[i] = nb;
				total_shm += (nb + 63U) & ~(size_t)63U;
			}
			if (vk->shm_available && total_shm > 0 && vk_ensure_shm(vk, total_shm)) {
				VkBuffer stg_buf = VK_NULL_HANDLE;
				VkDeviceSize stg_off = 0;
				auto stg_base = (uint8_t *)vk_alloc_frame_staging(
				    vk, total_shm, &stg_buf, &stg_off);
				if (stg_base) {
					xcb_shm_get_image_cookie_t cookies[VK_MAX_DIRTY_RECTS];
					for (int i = 0; i < img->num_dirty_rects; i++) {
						rect_t *r = &img->dirty_rects[i];
						cookies[i] = xcb_shm_get_image(
						    vk->base.c->c, img->pixmap, (int16_t)r->x1,
						    (int16_t)r->y1, (uint16_t)(r->x2 - r->x1),
						    (uint16_t)(r->y2 - r->y1), ~0U,
						    XCB_IMAGE_FORMAT_Z_PIXMAP, vk->shm_seg,
						    (uint32_t)rect_offs[i]);
					}
					xcb_flush(vk->base.c->c);
					VkBufferImageCopy regions[VK_MAX_DIRTY_RECTS];
					uint32_t nreg = 0;
					bool all_ok = true;
					for (int i = 0; i < img->num_dirty_rects; i++) {
						rect_t *r = &img->dirty_rects[i];
						xcb_shm_get_image_reply_t *rep = xcb_shm_get_image_reply(
						    vk->base.c->c, cookies[i], NULL);
						if (!rep || rep->size < rect_bytes[i]) {
							free(rep);
							all_ok = false;
							continue;
						}
						free(rep);
						copy_bgra_pixels(stg_base + rect_offs[i],
						                 (const uint8_t *)vk->shm_addr + rect_offs[i],
						                 rect_bytes[i], img->depth);
						regions[nreg++] = (VkBufferImageCopy){
						    .bufferOffset = stg_off + rect_offs[i],
						    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
						    .imageOffset = {r->x1, r->y1, 0},
						    .imageExtent = {(uint32_t)(r->x2 - r->x1),
						                    (uint32_t)(r->y2 - r->y1), 1},
						};
					}
					if (all_ok && nreg > 0) {
						vk_transition_vk_image(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
						vkCmdCopyBufferToImage(cmd, stg_buf, img->image,
						                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						                       nreg, regions);
						goto synced;
					}
				}
			}
#endif
			for (int i = 0; i < img->num_dirty_rects; i++) {
				rect_t *r = &img->dirty_rects[i];
				if (!vk_sync_rect(vk, cmd, img, r->x1, r->y1,
				                  r->x2 - r->x1, r->y2 - r->y1)) {
					return false;
				}
			}
		} else {
			if (!vk_sync_rect(vk, cmd, img, img->dirty_x1, img->dirty_y1, bw, bh)) {
				return false;
			}
		}
	} else {
		if (!vk_sync_rect(vk, cmd, img, img->dirty_x1, img->dirty_y1, bw, bh)) {
			return false;
		}
	}

synced:
	vk_transition_vk_image(cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	img->dirty = false;
	img->dirty_x1 = img->dirty_y1 = img->dirty_x2 = img->dirty_y2 = 0;
	img->num_dirty_rects = 0;
	return true;
}
