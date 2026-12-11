// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Picom Vulkan Backend Contributors

#include <string.h>

#include "common.h"
#include "compiler.h"
#include "log.h"
#include "region.h"
#include "utils/misc.h"

#include "vk_common.h"

void vk_prepare(struct backend_base *base, const region_t *reg_damage) {
	auto vk = (struct vk_data *)base;
	vk->frame_id++;
	clock_gettime(CLOCK_MONOTONIC, &vk->frame_start_ts);
	vk->has_frame_damage = false;
	if (reg_damage) {
		const rect_t *ext = pixman_region32_extents((region_t *)reg_damage);
		int x1 = ext->x1 < 0 ? 0 : ext->x1;
		int y1 = ext->y1 < 0 ? 0 : ext->y1;
		int x2 = ext->x2 > vk->root_size.width ? vk->root_size.width : ext->x2;
		int y2 = ext->y2 > vk->root_size.height ? vk->root_size.height : ext->y2;
		if (x1 < x2 && y1 < y2) {
			vk->frame_damage = (VkRect2D){
			    .offset = {x1, y1},
			    .extent = {(uint32_t)(x2 - x1), (uint32_t)(y2 - y1)},
			};
			vk->has_frame_damage = true;
		}
	}
	if (vk->swapchain_dirty && !vk->swapchain_acquired) {
		vk_recreate_swapchain(vk);
	}
	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	struct vk_image *img, *tmp;
	HASH_ITER(hh, vk->pixmap_images, img, tmp) {
		if (img->dirty) {
			vk_sync_pixmap(vk, cmd, img);
		}
	}
}

static bool vk_acquire_swapchain_image(struct vk_data *vk) {
	if (vk->swapchain_acquired) {
		return true;
	}
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	VkResult res = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX,
	                                     f->image_available_sem, VK_NULL_HANDLE,
	                                     &vk->current_swapchain_idx);
	if (res == VK_ERROR_OUT_OF_DATE_KHR) {
		if (!vk_recreate_swapchain(vk)) {
			return false;
		}
		res = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX,
		                            f->image_available_sem, VK_NULL_HANDLE,
		                            &vk->current_swapchain_idx);
	}
	if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
		log_error("vkAcquireNextImageKHR failed: %d", res);
		return false;
	}
	if (res == VK_SUBOPTIMAL_KHR) {
		vk->swapchain_dirty = true;
	}
	vk->swapchain_acquired = true;
	return true;
}

static void vk_begin_rp_for_target(struct vk_data *vk, VkCommandBuffer cmd,
                                   struct vk_image *target) {
	if (vk->active_rp_target == target) {
		return;
	}
	vk_end_active_rp(vk);
	vk_transition_vk_image(cmd, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

	bool is_r8 = (target->format == BACKEND_IMAGE_FORMAT_MASK);
	VkRenderPass rp = is_r8 ? vk->rp_r8 : vk->rp_bgra;
	VkFramebuffer fb = is_r8 ? target->framebuffer_r8 : target->framebuffer_bgra;

	VkRect2D area = {{0, 0}, {(uint32_t)target->size.width, (uint32_t)target->size.height}};
	if (target->is_back_buffer && vk->has_frame_damage) {
		int32_t x1 = vk->frame_damage.offset.x;
		int32_t y1 = vk->frame_damage.offset.y;
		int32_t x2 = x1 + (int32_t)vk->frame_damage.extent.width;
		int32_t y2 = y1 + (int32_t)vk->frame_damage.extent.height;
		if (x1 < 0) x1 = 0;
		if (y1 < 0) y1 = 0;
		if (x2 > target->size.width) x2 = target->size.width;
		if (y2 > target->size.height) y2 = target->size.height;
		if (x1 < x2 && y1 < y2) {
			area = (VkRect2D){{x1, y1}, {(uint32_t)(x2 - x1), (uint32_t)(y2 - y1)}};
		}
	}
	VkRenderPassBeginInfo rpbi = {
	    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
	    .renderPass = rp,
	    .framebuffer = fb,
	    .renderArea = area,
	};
	vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

	VkViewport vp = {
	    .x = 0.0F,
	    .y = 0.0F,
	    .width = (float)target->size.width,
	    .height = (float)target->size.height,
	    .minDepth = 0.0F,
	    .maxDepth = 1.0F,
	};
	VkRect2D scissor = area;
	vkCmdSetViewport(cmd, 0, 1, &vp);
	vkCmdSetScissor(cmd, 0, 1, &scissor);

	vk->active_rp_target = target;
	vk->bound_pipe = VK_NULL_HANDLE;
	vk->buffers_bound = false;
}

bool vk_clear(struct backend_base *base, image_handle target_handle, struct color color) {
	auto vk = (struct vk_data *)base;
	auto target = (struct vk_image *)target_handle;
	if (target->is_back_buffer) {
		return true;
	}
	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	vk_end_active_rp(vk);
	vk_transition_vk_image(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	VkClearColorValue cv = {};
	if (target->format == BACKEND_IMAGE_FORMAT_MASK) {
		cv.float32[0] = (float)color.alpha;
	} else {
		cv.float32[0] = (float)color.red;
		cv.float32[1] = (float)color.green;
		cv.float32[2] = (float)color.blue;
		cv.float32[3] = (float)color.alpha;
	}
	VkImageSubresourceRange range = {
	    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	    .baseMipLevel = 0,
	    .levelCount = 1,
	    .baseArrayLayer = 0,
	    .layerCount = 1,
	};
	vkCmdClearColorImage(cmd, target->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv,
	                     1, &range);
	return true;
}

bool vk_copy_area(struct backend_base *base, ivec2 origin, image_handle target_handle,
                  image_handle source_handle, const region_t *region) {
	auto vk = (struct vk_data *)base;
	auto target = (struct vk_image *)target_handle;
	auto source = (struct vk_image *)source_handle;

	if (source->is_back_buffer) {
		log_error("Cannot copy_area from Vulkan back_buffer");
		return false;
	}

	int nrects = 0;
	const rect_t *rects = pixman_region32_rectangles(region, &nrects);
	if (nrects == 0) {
		return true;
	}

	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	vk_end_active_rp(vk);

	if (!vk_sync_pixmap(vk, cmd, source)) {
		return false;
	}
	vk_transition_vk_image(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkImage dst_img = VK_NULL_HANDLE;
	ivec2 dst_size = target->size;
	bool use_blit = false;

	if (target->is_back_buffer) {
		if (!vk_acquire_swapchain_image(vk)) {
			return false;
		}
		uint32_t idx = vk->current_swapchain_idx;
		dst_img = vk->swapchain_images[idx];
		vk_transition_image_cmd(cmd, dst_img, vk->swapchain_layouts[idx],
		                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		vk->swapchain_layouts[idx] = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		dst_size = (ivec2){(int)vk->swapchain_extent.width,
		                   (int)vk->swapchain_extent.height};
		use_blit = (vk->swapchain_format != source->vk_format);
	} else {
		dst_img = target->image;
		vk_transition_vk_image(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		use_blit = (target->vk_format != source->vk_format);
	}

	bool is_1x1_fill = (source->size.width == 1 && source->size.height == 1);
	for (int i = 0; i < nrects; i++) {
		int dx1 = rects[i].x1;
		int dy1 = rects[i].y1;
		int dx2 = rects[i].x2;
		int dy2 = rects[i].y2;
		if (is_1x1_fill) {
			if (dx1 < 0) dx1 = 0;
			if (dy1 < 0) dy1 = 0;
			if (dx2 > dst_size.width) dx2 = dst_size.width;
			if (dy2 > dst_size.height) dy2 = dst_size.height;
			if (dx2 <= dx1 || dy2 <= dy1) {
				continue;
			}
			VkImageBlit blit = {
			    .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .srcOffsets = {{0, 0, 0}, {1, 1, 1}},
			    .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .dstOffsets = {{dx1, dy1, 0}, {dx2, dy2, 1}},
			};
			vkCmdBlitImage(cmd, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			               dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
			               VK_FILTER_NEAREST);
			continue;
		}
		int sx1 = dx1 - origin.x;
		int sy1 = dy1 - origin.y;
		int sx2 = dx2 - origin.x;
		int sy2 = dy2 - origin.y;

		if (sx1 < 0) { dx1 -= sx1; sx1 = 0; }
		if (sy1 < 0) { dy1 -= sy1; sy1 = 0; }
		if (dx1 < 0) { sx1 -= dx1; dx1 = 0; }
		if (dy1 < 0) { sy1 -= dy1; dy1 = 0; }
		if (sx2 > source->size.width) { dx2 -= (sx2 - source->size.width); sx2 = source->size.width; }
		if (sy2 > source->size.height) { dy2 -= (sy2 - source->size.height); sy2 = source->size.height; }
		if (dx2 > dst_size.width) { sx2 -= (dx2 - dst_size.width); dx2 = dst_size.width; }
		if (dy2 > dst_size.height) { sy2 -= (dy2 - dst_size.height); dy2 = dst_size.height; }

		int w = dx2 - dx1;
		int h = dy2 - dy1;
		if (w <= 0 || h <= 0) {
			continue;
		}

		if (use_blit) {
			VkImageBlit blit = {
			    .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .srcOffsets = {{sx1, sy1, 0}, {sx2, sy2, 1}},
			    .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .dstOffsets = {{dx1, dy1, 0}, {dx2, dy2, 1}},
			};
			vkCmdBlitImage(cmd, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			               dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
			               VK_FILTER_NEAREST);
		} else {
			VkImageCopy copy = {
			    .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .srcOffset = {sx1, sy1, 0},
			    .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
			    .dstOffset = {dx1, dy1, 0},
			    .extent = {(uint32_t)w, (uint32_t)h, 1},
			};
			vkCmdCopyImage(cmd, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			               dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		}
	}

	return true;
}

bool vk_copy_area_quantize(struct backend_base *base, ivec2 origin, image_handle target,
                           image_handle source, const region_t *region) {
	return vk_copy_area(base, origin, target, source, region);
}

static bool vk_push_quads(struct vk_data *vk, ivec2 origin, vec2 scale, int nrects,
                          const rect_t *rects, VkDeviceSize *out_vbo_off,
                          VkDeviceSize *out_ibo_off) {
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	size_t vbytes = (size_t)nrects * 4 * sizeof(struct vk_vertex);
	size_t ibytes = (size_t)nrects * 6 * sizeof(uint32_t);
	if (f->vbo_offset + vbytes > f->vbo_capacity ||
	    f->ibo_offset + ibytes > f->ibo_capacity) {
		log_error("Vulkan dynamic vertex/index buffer overflow");
		return false;
	}

	auto verts = (struct vk_vertex *)((uint8_t *)f->vbo_mapped + f->vbo_offset);
	auto idxs = (uint32_t *)((uint8_t *)f->ibo_mapped + f->ibo_offset);

	float sx = (float)(scale.x != 0.0 ? scale.x : 1.0);
	float sy = (float)(scale.y != 0.0 ? scale.y : 1.0);

	for (int i = 0; i < nrects; i++) {
		rect_t dst = rects[i];
		rect_t src = region_translate_rect(dst, ivec2_neg(origin));

		float dx1 = (float)dst.x1;
		float dy1 = (float)dst.y1;
		float dx2 = (float)dst.x2;
		float dy2 = (float)dst.y2;

		float sx1 = (float)src.x1 / sx;
		float sy1 = (float)src.y1 / sy;
		float sx2 = (float)src.x2 / sx;
		float sy2 = (float)src.y2 / sy;

		verts[i * 4 + 0] = (struct vk_vertex){{dx1, dy1}, {sx1, sy1}};
		verts[i * 4 + 1] = (struct vk_vertex){{dx2, dy1}, {sx2, sy1}};
		verts[i * 4 + 2] = (struct vk_vertex){{dx2, dy2}, {sx2, sy2}};
		verts[i * 4 + 3] = (struct vk_vertex){{dx1, dy2}, {sx1, sy2}};

		uint32_t base_v = (uint32_t)(i * 4);
		idxs[i * 6 + 0] = base_v + 0;
		idxs[i * 6 + 1] = base_v + 1;
		idxs[i * 6 + 2] = base_v + 2;
		idxs[i * 6 + 3] = base_v + 2;
		idxs[i * 6 + 4] = base_v + 3;
		idxs[i * 6 + 5] = base_v + 0;
	}

	*out_vbo_off = f->vbo_offset;
	*out_ibo_off = f->ibo_offset;
	f->vbo_offset += vbytes;
	f->ibo_offset += ibytes;
	return true;
}

bool vk_blit(struct backend_base *base, ivec2 origin, image_handle target_handle,
             const struct backend_blit_args *args) {
	auto vk = (struct vk_data *)base;
	auto target = (struct vk_image *)target_handle;
	auto source = (struct vk_image *)args->source_image;

	if (!source || source->is_back_buffer || target->is_back_buffer) {
		return false;
	}

	int nrects = 0;
	const rect_t *rects = pixman_region32_rectangles(args->target_mask, &nrects);
	if (nrects == 0) {
		return true;
	}

	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	struct vk_image *mask = vk->dummy_mask;
	if (args->source_mask && args->source_mask->image) {
		mask = (struct vk_image *)args->source_mask->image;
	}

	// Only break the active render pass if a source/mask image needs a layout transition or XShm upload
	bool need_barrier = (source->pixmap != XCB_NONE && source->dirty) ||
	                    (mask->pixmap != XCB_NONE && mask->dirty) ||
	                    (source->current_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ||
	                    (mask->current_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	if (need_barrier) {
		vk_end_active_rp(vk);
		if (!vk_sync_pixmap(vk, cmd, source)) {
			return false;
		}
		if (mask != vk->dummy_mask && !vk_sync_pixmap(vk, cmd, mask)) {
			return false;
		}
		vk_transition_vk_image(cmd, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		vk_transition_vk_image(cmd, mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	VkDeviceSize vbo_off = 0;
	VkDeviceSize ibo_off = 0;
	if (!vk_push_quads(vk, origin, args->scale, nrects, rects, &vbo_off, &ibo_off)) {
		return false;
	}

	vk_begin_rp_for_target(vk, cmd, target);

	VkDescriptorSet desc_set = VK_NULL_HANDLE;
	VkDescriptorSetAllocateInfo dsai = {
	    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	    .descriptorPool = f->desc_pool,
	    .descriptorSetCount = 1,
	    .pSetLayouts = &vk->desc_set_layout,
	};
	if (vkAllocateDescriptorSets(vk->device, &dsai, &desc_set) != VK_SUCCESS) {
		log_error("vkAllocateDescriptorSets failed");
		return false;
	}

	bool is_unscaled = (args->scale.x > 0.9999 && args->scale.x < 1.0001 &&
	                    args->scale.y > 0.9999 && args->scale.y < 1.0001);
	VkDescriptorImageInfo img_infos[2] = {
	    {
	        .sampler = is_unscaled ? vk->sampler_nearest : vk->sampler_linear,
	        .imageView = source->view,
	        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	    },
	    {
	        .sampler = vk->sampler_nearest,
	        .imageView = mask->view,
	        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	    },
	};
	VkWriteDescriptorSet writes[2] = {
	    {
	        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	        .dstSet = desc_set,
	        .dstBinding = 0,
	        .descriptorCount = 1,
	        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	        .pImageInfo = &img_infos[0],
	    },
	    {
	        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	        .dstSet = desc_set,
	        .dstBinding = 1,
	        .descriptorCount = 1,
	        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	        .pImageInfo = &img_infos[1],
	    },
	};
	vkUpdateDescriptorSets(vk->device, 2, writes, 0, NULL);

	double border_width = args->border_width;
	if (border_width > args->corner_radius) {
		border_width = 0.0;
	}

	bool has_mask = (args->source_mask && args->source_mask->image);
	struct vk_blit_pc pc = {
	    .target_size = {(float)target->size.width, (float)target->size.height},
	    .effective_size = {(float)args->effective_size.width,
	                       (float)args->effective_size.height},
	    .tint = {(float)args->tint.red, (float)args->tint.green,
	             (float)args->tint.blue, (float)args->tint.alpha},
	    .mask_offset = {0.0F, 0.0F},
	    .inv_tex_size = {source->size.width > 0 ? 1.0F / (float)source->size.width : 1.0F,
	                     source->size.height > 0 ? 1.0F / (float)source->size.height : 1.0F},
	    .corner_radius = (float)args->corner_radius,
	    .border_width = (float)border_width,
	    .mask_corner_radius = 0.0F,
	    .invert_color = args->color_inverted ? 1 : 0,
	    .has_mask = has_mask ? 1 : 0,
	    .mask_inverted = 0,
	    .is_mask_target = (target->format == BACKEND_IMAGE_FORMAT_MASK) ? 1 : 0,
	};
	if (args->source_mask) {
		pc.mask_offset[0] = (float)args->source_mask->origin.x;
		pc.mask_offset[1] = (float)args->source_mask->origin.y;
		pc.mask_corner_radius = (float)args->source_mask->corner_radius;
		pc.mask_inverted = args->source_mask->inverted ? 1 : 0;
	}

	VkPipeline pipe;
	if (target->format == BACKEND_IMAGE_FORMAT_MASK) {
		pipe = vk->blit_pipeline_r8;
	} else if (args->corner_radius == 0.0 && !args->color_inverted && !has_mask) {
		bool is_opaque = (source->pixmap != XCB_NONE && source->depth == 24 &&
		                  args->tint.alpha >= 0.9999);
		pipe = is_opaque ? vk->blit_fast_opaque_bgra : vk->blit_fast_blend_bgra;
	} else {
		pipe = vk->blit_pipeline_bgra;
	}
	if (pipe != vk->bound_pipe) {
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		vk->bound_pipe = pipe;
	}
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->blit_pipeline_layout,
	                        0, 1, &desc_set, 0, NULL);
	vkCmdPushConstants(cmd, vk->blit_pipeline_layout,
	                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
	                   sizeof(pc), &pc);
	if (!vk->buffers_bound) {
		VkDeviceSize zero_off = 0;
		vkCmdBindVertexBuffers(cmd, 0, 1, &f->vbo, &zero_off);
		vkCmdBindIndexBuffer(cmd, f->ibo, 0, VK_INDEX_TYPE_UINT32);
		vk->buffers_bound = true;
	}
	uint32_t first_index = (uint32_t)(ibo_off / sizeof(uint32_t));
	int32_t vertex_offset = (int32_t)(vbo_off / sizeof(struct vk_vertex));
	vkCmdDrawIndexed(cmd, (uint32_t)(nrects * 6), 1, first_index, vertex_offset, 0);

	return true;
}

bool vk_apply_alpha(struct backend_base *base, image_handle target_handle, double alpha,
                    const region_t *region) {
	auto vk = (struct vk_data *)base;
	auto target = (struct vk_image *)target_handle;
	if (target->is_back_buffer) {
		return false;
	}

	int nrects = 0;
	const rect_t *rects = pixman_region32_rectangles(region, &nrects);
	if (nrects == 0) {
		return true;
	}

	VkCommandBuffer cmd = vk_ensure_cmd(vk);
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	VkDeviceSize vbo_off = 0;
	VkDeviceSize ibo_off = 0;
	if (!vk_push_quads(vk, (ivec2){0, 0}, SCALE_IDENTITY, nrects, rects, &vbo_off,
	                   &ibo_off)) {
		return false;
	}

	vk_begin_rp_for_target(vk, cmd, target);

	struct vk_alpha_pc pc = {
	    .target_size = {(float)target->size.width, (float)target->size.height},
	    .alpha = (float)alpha,
	};
	VkPipeline pipe = (target->format == BACKEND_IMAGE_FORMAT_MASK)
	                      ? vk->alpha_pipeline_r8
	                      : vk->alpha_pipeline_bgra;
	if (pipe != vk->bound_pipe) {
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		vk->bound_pipe = pipe;
	}
	vkCmdPushConstants(cmd, vk->alpha_pipeline_layout,
	                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
	                   sizeof(pc), &pc);
	if (!vk->buffers_bound) {
		VkDeviceSize zero_off = 0;
		vkCmdBindVertexBuffers(cmd, 0, 1, &f->vbo, &zero_off);
		vkCmdBindIndexBuffer(cmd, f->ibo, 0, VK_INDEX_TYPE_UINT32);
		vk->buffers_bound = true;
	}
	uint32_t first_index = (uint32_t)(ibo_off / sizeof(uint32_t));
	int32_t vertex_offset = (int32_t)(vbo_off / sizeof(struct vk_vertex));
	vkCmdDrawIndexed(cmd, (uint32_t)(nrects * 6), 1, first_index, vertex_offset, 0);

	return true;
}

bool vk_present(struct backend_base *base) {
	auto vk = (struct vk_data *)base;
	if (!vk->cmd_recording) {
		return true;
	}

	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	vk_end_active_rp(vk);

	if (vk->swapchain_acquired) {
		uint32_t idx = vk->current_swapchain_idx;
		vk_transition_image_cmd(f->cmd_buf, vk->swapchain_images[idx],
		                        vk->swapchain_layouts[idx],
		                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
		vk->swapchain_layouts[idx] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	}

	if (vkEndCommandBuffer(f->cmd_buf) != VK_SUCCESS) {
		log_error("vkEndCommandBuffer failed");
		vk->cmd_recording = false;
		vk->swapchain_acquired = false;
		return false;
	}

	VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSubmitInfo si = {
	    .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
	    .commandBufferCount = 1,
	    .pCommandBuffers = &f->cmd_buf,
	};
	if (vk->swapchain_acquired) {
		si.waitSemaphoreCount = 1;
		si.pWaitSemaphores = &f->image_available_sem;
		si.pWaitDstStageMask = &wait_stage;
		si.signalSemaphoreCount = 1;
		si.pSignalSemaphores = &f->render_finished_sem;
	}

	if (vkQueueSubmit(vk->graphics_queue, 1, &si, f->in_flight_fence) != VK_SUCCESS) {
		log_error("vkQueueSubmit failed");
		vk->cmd_recording = false;
		vk->swapchain_acquired = false;
		return false;
	}

	bool ok = true;
	if (vk->swapchain_acquired) {
		VkPresentInfoKHR pi = {
		    .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
		    .waitSemaphoreCount = 1,
		    .pWaitSemaphores = &f->render_finished_sem,
		    .swapchainCount = 1,
		    .pSwapchains = &vk->swapchain,
		    .pImageIndices = &vk->current_swapchain_idx,
		};
		VkResult res = vkQueuePresentKHR(vk->graphics_queue, &pi);
		if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
			vk->swapchain_dirty = true;
		} else if (res != VK_SUCCESS) {
			log_error("vkQueuePresentKHR failed: %d", res);
			ok = false;
		}

		if (vk->swapchain_ages) {
			for (uint32_t i = 0; i < vk->swapchain_image_count; i++) {
				if (i == vk->current_swapchain_idx) {
					vk->swapchain_ages[i] = 1;
				} else if (vk->swapchain_ages[i] > 0) {
					vk->swapchain_ages[i]++;
				}
			}
		}
	}

	vk->cmd_recording = false;
	vk->swapchain_acquired = false;
	vk->cur_frame = (vk->cur_frame + 1) % VK_MAX_FRAMES_IN_FLIGHT;

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	vk->last_render_ts.tv_sec = now.tv_sec - vk->frame_start_ts.tv_sec;
	vk->last_render_ts.tv_nsec = now.tv_nsec - vk->frame_start_ts.tv_nsec;
	if (vk->last_render_ts.tv_nsec < 0) {
		vk->last_render_ts.tv_sec -= 1;
		vk->last_render_ts.tv_nsec += 1000000000L;
	}
	vk->has_last_render_ts = true;

	return ok;
}

int vk_buffer_age(struct backend_base *base) {
	auto vk = (struct vk_data *)base;
	if (vk->swapchain_dirty) {
		vk_recreate_swapchain(vk);
	}
	vk_ensure_cmd(vk);
	if (!vk_acquire_swapchain_image(vk) || !vk->swapchain_ages) {
		return -1;
	}
	int age = vk->swapchain_ages[vk->current_swapchain_idx];
	return age > 0 ? age : -1;
}

int vk_max_buffer_age(struct backend_base *base) {
	auto vk = (struct vk_data *)base;
	return vk->swapchain_image_count > 0 ? (int)vk->swapchain_image_count : 4;
}

bool vk_last_render_time(struct backend_base *base, struct timespec *ts) {
	auto vk = (struct vk_data *)base;
	if (!vk->has_last_render_ts) {
		return false;
	}
	*ts = vk->last_render_ts;
	return true;
}

uint32_t vk_quirks(struct backend_base *base attr_unused) {
	return BACKEND_QUIRK_SLOW_BLUR;
}

void vk_version(struct backend_base *base attr_unused, uint64_t *major, uint64_t *minor) {
	*major = 2;
	*minor = 0;
}

void *vk_create_blur_context(struct backend_base *base attr_unused,
                             enum blur_method method attr_unused,
                             enum backend_image_format format attr_unused,
                             struct blur_args *args attr_unused) {
	static int dummy_blur_ctx;
	return &dummy_blur_ctx;
}

void vk_destroy_blur_context(struct backend_base *base attr_unused, void *ctx attr_unused) {
}

void vk_get_blur_size(void *blur_context attr_unused, int *width, int *height) {
	*width = 0;
	*height = 0;
}

bool vk_blur(struct backend_base *base attr_unused, ivec2 origin attr_unused,
             image_handle target attr_unused,
             const struct backend_blur_args *args attr_unused) {
	return true;
}
