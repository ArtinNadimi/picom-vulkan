// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Picom Vulkan Backend Contributors

#include <stdlib.h>
#include <string.h>
#ifdef CONFIG_VULKAN_XSHM
#include <sys/ipc.h>
#include <sys/shm.h>
#endif

#include "common.h"
#include "compiler.h"
#include "config.h"
#include "log.h"
#include "utils/misc.h"
#include "utils/uthash_extra.h"
#include "x.h"

#include "vk_common.h"
#include "vk_shaders_spv.h"

uint32_t vk_find_memory_type(struct vk_data *vk, uint32_t type_filter,
                             VkMemoryPropertyFlags properties) {
	for (uint32_t i = 0; i < vk->mem_props.memoryTypeCount; i++) {
		if ((type_filter & (1U << i)) &&
		    (vk->mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
			return i;
		}
	}
	return UINT32_MAX;
}

bool vk_create_buffer(struct vk_data *vk, VkDeviceSize size, VkBufferUsageFlags usage,
                      VkMemoryPropertyFlags properties, VkBuffer *out_buf,
                      VkDeviceMemory *out_mem) {
	VkBufferCreateInfo bci = {
	    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
	    .size = size,
	    .usage = usage,
	    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	if (vkCreateBuffer(vk->device, &bci, NULL, out_buf) != VK_SUCCESS) {
		return false;
	}

	VkMemoryRequirements mem_reqs;
	vkGetBufferMemoryRequirements(vk->device, *out_buf, &mem_reqs);

	uint32_t mem_type = vk_find_memory_type(vk, mem_reqs.memoryTypeBits, properties);
	if (mem_type == UINT32_MAX) {
		vkDestroyBuffer(vk->device, *out_buf, NULL);
		*out_buf = VK_NULL_HANDLE;
		return false;
	}

	VkMemoryAllocateInfo mai = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .allocationSize = mem_reqs.size,
	    .memoryTypeIndex = mem_type,
	};
	if (vkAllocateMemory(vk->device, &mai, NULL, out_mem) != VK_SUCCESS) {
		vkDestroyBuffer(vk->device, *out_buf, NULL);
		*out_buf = VK_NULL_HANDLE;
		return false;
	}

	vkBindBufferMemory(vk->device, *out_buf, *out_mem, 0);
	return true;
}

void vk_end_active_rp(struct vk_data *vk) {
	if (vk->active_rp_target) {
		if (vk->cmd_recording) {
			vkCmdEndRenderPass(vk->frames[vk->cur_frame].cmd_buf);
		}
		vk->active_rp_target = NULL;
		vk->bound_pipe = VK_NULL_HANDLE;
		vk->buffers_bound = false;
	}
}

void vk_transition_image_cmd(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
                             VkImageLayout new_layout) {
	if (old_layout == new_layout) {
		return;
	}

	VkImageMemoryBarrier barrier = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
	    .oldLayout = old_layout,
	    .newLayout = new_layout,
	    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .image = image,
	    .subresourceRange = {
	        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	        .baseMipLevel = 0,
	        .levelCount = 1,
	        .baseArrayLayer = 0,
	        .layerCount = 1,
	    },
	};

	VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
	VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

	switch (old_layout) {
	case VK_IMAGE_LAYOUT_UNDEFINED:
		barrier.srcAccessMask = 0;
		src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		break;
	case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		break;
	case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		break;
	case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
		barrier.srcAccessMask =
		    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		break;
	case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
		barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		break;
	case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
		barrier.srcAccessMask = 0;
		src_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		break;
	default:
		barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		src_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		break;
	}

	switch (new_layout) {
	case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		break;
	case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		break;
	case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
		barrier.dstAccessMask =
		    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dst_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		break;
	case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		break;
	case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
		barrier.dstAccessMask = 0;
		dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		break;
	default:
		barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		dst_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		break;
	}

	vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
}

void vk_transition_vk_image(VkCommandBuffer cmd, struct vk_image *img,
                            VkImageLayout new_layout) {
	if (img->current_layout == new_layout) {
		return;
	}
	vk_transition_image_cmd(cmd, img->image, img->current_layout, new_layout);
	img->current_layout = new_layout;
}

/// Pick the frame slot whose fence is guaranteed to be waited on only AFTER the GPU is
/// done with every command that may still reference a resource being destroyed.
///
/// While a command buffer is being recorded, that is the current slot. Between frames
/// (nothing recording), the work that might still be executing was submitted by the
/// *previous* slot, so garbage must be parked there. Parking it in the "next" slot
/// (the old behaviour) made vk_ensure_cmd() free it right after waiting only for an
/// older frame -> use-after-free while the previous frame was still in flight.
uint64_t vk_st_fence_us, vk_st_acq_us, vk_st_pres_us, vk_st_frames, vk_st_binds,
    vk_st_undef;
void vk_stats_tick(void) {
	static uint64_t t0;
	uint64_t now = vk_clock_us();
	if (t0 == 0) {
		t0 = now;
	}
	if (now - t0 < 1000000u) {
		return;
	}
	log_debug("vk frames: %llu in %.1fs | fence wait %.1f ms, acquire %.1f ms, "
	          "submit+present %.1f ms | pixmap binds %llu, full-because-new %llu",
	          (unsigned long long)vk_st_frames, (double)(now - t0) / 1e6,
	          (double)vk_st_fence_us / 1000.0, (double)vk_st_acq_us / 1000.0,
	          (double)vk_st_pres_us / 1000.0, (unsigned long long)vk_st_binds,
	          (unsigned long long)vk_st_undef);
	t0 = now;
	vk_st_fence_us = vk_st_acq_us = vk_st_pres_us = vk_st_frames = vk_st_binds =
	    vk_st_undef = 0;
}

struct vk_frame_ctx *vk_garbage_frame(struct vk_data *vk) {
	uint32_t idx = vk->cur_frame;
	if (!vk->cmd_recording) {
		idx = (vk->cur_frame + VK_MAX_FRAMES_IN_FLIGHT - 1) % VK_MAX_FRAMES_IN_FLIGHT;
	}
	return &vk->frames[idx];
}

void vk_flush_frame_garbage(struct vk_data *vk, struct vk_frame_ctx *f) {
	struct vk_garbage_node *g = f->garbage;
	f->garbage = NULL;
	while (g) {
		struct vk_garbage_node *next = g->next;
		if (g->fb_bgra) vkDestroyFramebuffer(vk->device, g->fb_bgra, NULL);
		if (g->fb_r8) vkDestroyFramebuffer(vk->device, g->fb_r8, NULL);
		if (g->view) vkDestroyImageView(vk->device, g->view, NULL);
		if (g->image) vkDestroyImage(vk->device, g->image, NULL);
		if (g->mapped && g->memory) vkUnmapMemory(vk->device, g->memory);
		if (g->buffer) vkDestroyBuffer(vk->device, g->buffer, NULL);
		if (g->memory) vkFreeMemory(vk->device, g->memory, NULL);
		free(g);
		g = next;
	}
}

void *vk_alloc_frame_staging(struct vk_data *vk, size_t size, VkBuffer *out_buf,
                             VkDeviceSize *out_offset) {
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	size_t aligned_off = (f->staging_offset + 15U) & ~(size_t)15U;
	if (!f->staging_buf || aligned_off + size > f->staging_capacity) {
		size_t new_cap = f->staging_capacity ? f->staging_capacity * 2 : 4U * 1024U * 1024U;
		while (new_cap < size) {
			new_cap *= 2;
		}
		// Retire old staging buffer to garbage list of current frame
		if (f->staging_buf) {
			auto g = ccalloc(1, struct vk_garbage_node);
			g->buffer = f->staging_buf;
			g->memory = f->staging_mem;
			g->mapped = f->staging_mapped;
			g->next = f->garbage;
			f->garbage = g;
			f->staging_buf = VK_NULL_HANDLE;
			f->staging_mem = VK_NULL_HANDLE;
			f->staging_mapped = NULL;
		}
		if (!vk_create_buffer(vk, new_cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		                      &f->staging_buf, &f->staging_mem)) {
			return NULL;
		}
		vkMapMemory(vk->device, f->staging_mem, 0, new_cap, 0, &f->staging_mapped);
		f->staging_capacity = new_cap;
		aligned_off = 0;
	}
	f->staging_offset = aligned_off + size;
	*out_buf = f->staging_buf;
	*out_offset = (VkDeviceSize)aligned_off;
	return (uint8_t *)f->staging_mapped + aligned_off;
}

VkCommandBuffer vk_ensure_cmd(struct vk_data *vk) {
	struct vk_frame_ctx *f = &vk->frames[vk->cur_frame];
	if (!vk->cmd_recording) {
		uint64_t fw0 = vk_clock_us();
		vkWaitForFences(vk->device, 1, &f->in_flight_fence, VK_TRUE, UINT64_MAX);
		vk_st_fence_us += vk_clock_us() - fw0;
		vkResetFences(vk->device, 1, &f->in_flight_fence);
		vk_flush_frame_garbage(vk, f);
		vkResetCommandPool(vk->device, f->cmd_pool, 0);
		vkResetDescriptorPool(vk->device, f->desc_pool, 0);

		VkCommandBufferBeginInfo bi = {
		    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
		};
		vkBeginCommandBuffer(f->cmd_buf, &bi);
		vk->cmd_recording = true;
		vk->active_rp_target = NULL;
		f->vbo_offset = 0;
		f->ibo_offset = 0;
		f->staging_offset = 0;
	}
	return f->cmd_buf;
}

static void vk_destroy_swapchain(struct vk_data *vk) {
	if (vk->swapchain != VK_NULL_HANDLE) {
		vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
		vk->swapchain = VK_NULL_HANDLE;
	}
	free(vk->swapchain_images);
	vk->swapchain_images = NULL;
	free(vk->swapchain_layouts);
	vk->swapchain_layouts = NULL;
	free(vk->swapchain_ages);
	vk->swapchain_ages = NULL;
	vk->swapchain_image_count = 0;
	vk->swapchain_acquired = false;
}

bool vk_recreate_swapchain(struct vk_data *vk) {
	vkDeviceWaitIdle(vk->device);
	vk_destroy_swapchain(vk);

	// An image may have been acquired (semaphore signalled) without ever being
	// submitted. A signalled semaphore must not be signalled again, so recreate them.
	for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
		struct vk_frame_ctx *f = &vk->frames[i];
		VkSemaphoreCreateInfo sem_ci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		VkSemaphore new_a = VK_NULL_HANDLE, new_r = VK_NULL_HANDLE;
		if (vkCreateSemaphore(vk->device, &sem_ci, NULL, &new_a) == VK_SUCCESS &&
		    vkCreateSemaphore(vk->device, &sem_ci, NULL, &new_r) == VK_SUCCESS) {
			if (f->image_available_sem) vkDestroySemaphore(vk->device, f->image_available_sem, NULL);
			if (f->render_finished_sem) vkDestroySemaphore(vk->device, f->render_finished_sem, NULL);
			f->image_available_sem = new_a;
			f->render_finished_sem = new_r;
		} else {
			if (new_a) vkDestroySemaphore(vk->device, new_a, NULL);
			if (new_r) vkDestroySemaphore(vk->device, new_r, NULL);
		}
	}

	VkSurfaceCapabilitiesKHR caps;
	if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->physical_device, vk->surface, &caps) !=
	    VK_SUCCESS) {
		log_error("Failed to get Vulkan surface capabilities");
		return false;
	}

	uint32_t fmt_count = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, vk->surface, &fmt_count, NULL);
	if (fmt_count == 0) {
		log_error("No Vulkan surface formats available");
		return false;
	}
	auto fmts = ccalloc(fmt_count, VkSurfaceFormatKHR);
	vkGetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, vk->surface, &fmt_count, fmts);

	VkSurfaceFormatKHR chosen_fmt = fmts[0];
	for (uint32_t i = 0; i < fmt_count; i++) {
		if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) {
			chosen_fmt = fmts[i];
			break;
		}
	}
	free(fmts);

	VkExtent2D extent = caps.currentExtent;
	if (extent.width == UINT32_MAX || extent.width == 0 || extent.height == 0) {
		extent.width = (uint32_t)vk->root_size.width;
		extent.height = (uint32_t)vk->root_size.height;
	}
	if (extent.width < caps.minImageExtent.width) extent.width = caps.minImageExtent.width;
	if (extent.width > caps.maxImageExtent.width) extent.width = caps.maxImageExtent.width;
	if (extent.height < caps.minImageExtent.height) extent.height = caps.minImageExtent.height;
	if (extent.height > caps.maxImageExtent.height) extent.height = caps.maxImageExtent.height;

	uint32_t img_count = caps.minImageCount;
	if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
		img_count = caps.maxImageCount;
	}

	VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
	if (!vk->vsync_enabled) {
		uint32_t pm_count = 0;
		vkGetPhysicalDeviceSurfacePresentModesKHR(vk->physical_device, vk->surface, &pm_count, NULL);
		if (pm_count > 0) {
			auto pms = ccalloc(pm_count, VkPresentModeKHR);
			vkGetPhysicalDeviceSurfacePresentModesKHR(vk->physical_device, vk->surface, &pm_count, pms);
			for (uint32_t i = 0; i < pm_count; i++) {
				if (pms[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
					present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
					break;
				}
				if (pms[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) {
					present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
				}
			}
			free(pms);
		}
	}

	VkCompositeAlphaFlagBitsKHR comp_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	if (!(caps.supportedCompositeAlpha & comp_alpha)) {
		comp_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
	}

	VkSwapchainCreateInfoKHR sci = {
	    .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
	    .surface = vk->surface,
	    .minImageCount = img_count,
	    .imageFormat = chosen_fmt.format,
	    .imageColorSpace = chosen_fmt.colorSpace,
	    .imageExtent = extent,
	    .imageArrayLayers = 1,
	    .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
	    .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
	    .preTransform = caps.currentTransform,
	    .compositeAlpha = comp_alpha,
	    .presentMode = present_mode,
	    .clipped = VK_TRUE,
	    .oldSwapchain = VK_NULL_HANDLE,
	};

	if (vkCreateSwapchainKHR(vk->device, &sci, NULL, &vk->swapchain) != VK_SUCCESS) {
		log_error("Failed to create Vulkan swapchain");
		return false;
	}

	vk->swapchain_format = chosen_fmt.format;
	vk->swapchain_extent = extent;

	vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->swapchain_image_count, NULL);
	vk->swapchain_images = ccalloc(vk->swapchain_image_count, VkImage);
	vk->swapchain_layouts = ccalloc(vk->swapchain_image_count, VkImageLayout);
	vk->swapchain_ages = ccalloc(vk->swapchain_image_count, int);
	vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->swapchain_image_count,
	                        vk->swapchain_images);
	for (uint32_t i = 0; i < vk->swapchain_image_count; i++) {
		vk->swapchain_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
	}
	vk->swapchain_dirty = false;
	log_info("Vulkan swapchain created: %ux%u (%u images, present_mode=%d)",
	         extent.width, extent.height, vk->swapchain_image_count, (int)present_mode);
	return true;
}

static VkShaderModule vk_create_shader_module(VkDevice device, const uint32_t *code, size_t size) {
	VkShaderModuleCreateInfo ci = {
	    .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	    .codeSize = size,
	    .pCode = code,
	};
	VkShaderModule mod = VK_NULL_HANDLE;
	if (vkCreateShaderModule(device, &ci, NULL, &mod) != VK_SUCCESS) {
		return VK_NULL_HANDLE;
	}
	return mod;
}

static VkRenderPass vk_create_render_pass(VkDevice device, VkFormat fmt) {
	VkAttachmentDescription att = {
	    .format = fmt,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
	    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
	    .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	    .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	};
	VkAttachmentReference ref = {
	    .attachment = 0,
	    .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	};
	VkSubpassDescription subpass = {
	    .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
	    .colorAttachmentCount = 1,
	    .pColorAttachments = &ref,
	};
	VkSubpassDependency dep = {
	    .srcSubpass = VK_SUBPASS_EXTERNAL,
	    .dstSubpass = 0,
	    .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
	    .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
	    .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	    .dstAccessMask =
	        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	};
	VkRenderPassCreateInfo rpci = {
	    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
	    .attachmentCount = 1,
	    .pAttachments = &att,
	    .subpassCount = 1,
	    .pSubpasses = &subpass,
	    .dependencyCount = 1,
	    .pDependencies = &dep,
	};
	VkRenderPass rp = VK_NULL_HANDLE;
	vkCreateRenderPass(device, &rpci, NULL, &rp);
	return rp;
}

static VkPipeline vk_create_gfx_pipeline(VkDevice device, VkRenderPass rp,
                                         VkPipelineLayout layout, VkShaderModule vert,
                                         VkShaderModule frag, VkBlendFactor src_blend,
                                         VkBlendFactor dst_blend) {
	VkPipelineShaderStageCreateInfo stages[2] = {
	    {
	        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
	        .stage = VK_SHADER_STAGE_VERTEX_BIT,
	        .module = vert,
	        .pName = "main",
	    },
	    {
	        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
	        .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
	        .module = frag,
	        .pName = "main",
	    },
	};

	VkVertexInputBindingDescription binding = {
	    .binding = 0,
	    .stride = sizeof(struct vk_vertex),
	    .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
	};
	VkVertexInputAttributeDescription attrs[2] = {
	    {
	        .location = 0,
	        .binding = 0,
	        .format = VK_FORMAT_R32G32_SFLOAT,
	        .offset = offsetof(struct vk_vertex, pos),
	    },
	    {
	        .location = 1,
	        .binding = 0,
	        .format = VK_FORMAT_R32G32_SFLOAT,
	        .offset = offsetof(struct vk_vertex, texcoord),
	    },
	};
	VkPipelineVertexInputStateCreateInfo vi = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	    .vertexBindingDescriptionCount = 1,
	    .pVertexBindingDescriptions = &binding,
	    .vertexAttributeDescriptionCount = 2,
	    .pVertexAttributeDescriptions = attrs,
	};
	VkPipelineInputAssemblyStateCreateInfo ia = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	    .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	VkPipelineViewportStateCreateInfo vp = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
	    .viewportCount = 1,
	    .scissorCount = 1,
	};
	VkPipelineRasterizationStateCreateInfo rs = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
	    .polygonMode = VK_POLYGON_MODE_FILL,
	    .cullMode = VK_CULL_MODE_NONE,
	    .frontFace = VK_FRONT_FACE_CLOCKWISE,
	    .lineWidth = 1.0F,
	};
	VkPipelineMultisampleStateCreateInfo ms = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	    .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	VkPipelineColorBlendAttachmentState cb_att = {
	    .blendEnable = (src_blend == VK_BLEND_FACTOR_ONE && dst_blend == VK_BLEND_FACTOR_ZERO)
	                       ? VK_FALSE
	                       : VK_TRUE,
	    .srcColorBlendFactor = src_blend,
	    .dstColorBlendFactor = dst_blend,
	    .colorBlendOp = VK_BLEND_OP_ADD,
	    .srcAlphaBlendFactor = src_blend,
	    .dstAlphaBlendFactor = dst_blend,
	    .alphaBlendOp = VK_BLEND_OP_ADD,
	    .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
	                      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
	};
	VkPipelineColorBlendStateCreateInfo cb = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	    .attachmentCount = 1,
	    .pAttachments = &cb_att,
	};
	VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dyn = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
	    .dynamicStateCount = 2,
	    .pDynamicStates = dyn_states,
	};

	VkGraphicsPipelineCreateInfo gpci = {
	    .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
	    .stageCount = 2,
	    .pStages = stages,
	    .pVertexInputState = &vi,
	    .pInputAssemblyState = &ia,
	    .pViewportState = &vp,
	    .pRasterizationState = &rs,
	    .pMultisampleState = &ms,
	    .pColorBlendState = &cb,
	    .pDynamicState = &dyn,
	    .layout = layout,
	    .renderPass = rp,
	    .subpass = 0,
	};
	VkPipeline pipe = VK_NULL_HANDLE;
	vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe);
	return pipe;
}

static bool vk_init_pipelines_and_resources(struct vk_data *vk) {
	vk->rp_bgra = vk_create_render_pass(vk->device, VK_FORMAT_B8G8R8A8_UNORM);
	vk->rp_r8 = vk_create_render_pass(vk->device, VK_FORMAT_R8_UNORM);
	if (!vk->rp_bgra || !vk->rp_r8) {
		return false;
	}

	VkDescriptorSetLayoutBinding bindings[2] = {
	    {
	        .binding = 0,
	        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	        .descriptorCount = 1,
	        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
	    },
	    {
	        .binding = 1,
	        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	        .descriptorCount = 1,
	        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
	    },
	};
	VkDescriptorSetLayoutCreateInfo dsl_ci = {
	    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	    .bindingCount = 2,
	    .pBindings = bindings,
	};
	if (vkCreateDescriptorSetLayout(vk->device, &dsl_ci, NULL, &vk->desc_set_layout) !=
	    VK_SUCCESS) {
		return false;
	}

	VkPushConstantRange blit_pcr = {
	    .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
	    .offset = 0,
	    .size = sizeof(struct vk_blit_pc),
	};
	VkPipelineLayoutCreateInfo blit_pl_ci = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	    .setLayoutCount = 1,
	    .pSetLayouts = &vk->desc_set_layout,
	    .pushConstantRangeCount = 1,
	    .pPushConstantRanges = &blit_pcr,
	};
	if (vkCreatePipelineLayout(vk->device, &blit_pl_ci, NULL, &vk->blit_pipeline_layout) !=
	    VK_SUCCESS) {
		return false;
	}

	VkPushConstantRange alpha_pcr = {
	    .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
	    .offset = 0,
	    .size = sizeof(struct vk_alpha_pc),
	};
	VkPipelineLayoutCreateInfo alpha_pl_ci = {
	    .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	    .pushConstantRangeCount = 1,
	    .pPushConstantRanges = &alpha_pcr,
	};
	if (vkCreatePipelineLayout(vk->device, &alpha_pl_ci, NULL, &vk->alpha_pipeline_layout) !=
	    VK_SUCCESS) {
		return false;
	}

	VkShaderModule blit_vert =
	    vk_create_shader_module(vk->device, vk_blit_vert_spv, vk_blit_vert_spv_size);
	VkShaderModule blit_frag =
	    vk_create_shader_module(vk->device, vk_blit_frag_spv, vk_blit_frag_spv_size);
	VkShaderModule blit_fast_frag =
	    vk_create_shader_module(vk->device, vk_blit_fast_frag_spv, vk_blit_fast_frag_spv_size);
	VkShaderModule alpha_vert =
	    vk_create_shader_module(vk->device, vk_alpha_vert_spv, vk_alpha_vert_spv_size);
	VkShaderModule alpha_frag =
	    vk_create_shader_module(vk->device, vk_alpha_frag_spv, vk_alpha_frag_spv_size);

	if (!blit_vert || !blit_frag || !blit_fast_frag || !alpha_vert || !alpha_frag) {
		if (blit_vert) vkDestroyShaderModule(vk->device, blit_vert, NULL);
		if (blit_frag) vkDestroyShaderModule(vk->device, blit_frag, NULL);
		if (blit_fast_frag) vkDestroyShaderModule(vk->device, blit_fast_frag, NULL);
		if (alpha_vert) vkDestroyShaderModule(vk->device, alpha_vert, NULL);
		if (alpha_frag) vkDestroyShaderModule(vk->device, alpha_frag, NULL);
		return false;
	}

	vk->blit_pipeline_bgra =
	    vk_create_gfx_pipeline(vk->device, vk->rp_bgra, vk->blit_pipeline_layout, blit_vert,
	                           blit_frag, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
	vk->blit_pipeline_r8 =
	    vk_create_gfx_pipeline(vk->device, vk->rp_r8, vk->blit_pipeline_layout, blit_vert,
	                           blit_frag, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
	vk->blit_fast_blend_bgra =
	    vk_create_gfx_pipeline(vk->device, vk->rp_bgra, vk->blit_pipeline_layout, blit_vert,
	                           blit_fast_frag, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
	vk->blit_fast_opaque_bgra =
	    vk_create_gfx_pipeline(vk->device, vk->rp_bgra, vk->blit_pipeline_layout, blit_vert,
	                           blit_fast_frag, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO);
	vk->alpha_pipeline_bgra =
	    vk_create_gfx_pipeline(vk->device, vk->rp_bgra, vk->alpha_pipeline_layout, alpha_vert,
	                           alpha_frag, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_SRC_ALPHA);
	vk->alpha_pipeline_r8 =
	    vk_create_gfx_pipeline(vk->device, vk->rp_r8, vk->alpha_pipeline_layout, alpha_vert,
	                           alpha_frag, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_SRC_ALPHA);

	vkDestroyShaderModule(vk->device, blit_vert, NULL);
	vkDestroyShaderModule(vk->device, blit_frag, NULL);
	vkDestroyShaderModule(vk->device, blit_fast_frag, NULL);
	vkDestroyShaderModule(vk->device, alpha_vert, NULL);
	vkDestroyShaderModule(vk->device, alpha_frag, NULL);

	if (!vk->blit_pipeline_bgra || !vk->blit_pipeline_r8 || !vk->blit_fast_blend_bgra ||
	    !vk->blit_fast_opaque_bgra || !vk->alpha_pipeline_bgra || !vk->alpha_pipeline_r8) {
		return false;
	}

	VkSamplerCreateInfo sci_lin = {
	    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	    .magFilter = VK_FILTER_LINEAR,
	    .minFilter = VK_FILTER_LINEAR,
	    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	};
	VkSamplerCreateInfo sci_near = {
	    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	    .magFilter = VK_FILTER_NEAREST,
	    .minFilter = VK_FILTER_NEAREST,
	    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
	};
	if (vkCreateSampler(vk->device, &sci_lin, NULL, &vk->sampler_linear) != VK_SUCCESS ||
	    vkCreateSampler(vk->device, &sci_near, NULL, &vk->sampler_nearest) != VK_SUCCESS) {
		return false;
	}

	const uint8_t white = 255;
	vk->dummy_mask = (struct vk_image *)vk_new_image_from_pixels(
	    &vk->base, BACKEND_IMAGE_FORMAT_MASK, (ivec2){1, 1}, 1, &white);
	if (!vk->dummy_mask) {
		return false;
	}

	return true;
}

static struct backend_base *vk_init(session_t *ps, xcb_window_t target) {
	auto vk = ccalloc(1, struct vk_data);
	init_backend_base(&vk->base, ps);
	vk->base.ops = vk_ops;
	vk->target_win = target;
	vk->vsync_enabled = ps->o.vsync;
	vk->root_size = (ivec2){ps->root_width, ps->root_height};
	vk->back_buffer.is_back_buffer = true;
	vk->back_buffer.format = BACKEND_IMAGE_FORMAT_PIXMAP;
	vk->back_buffer.size = vk->root_size;
	list_init_head(&vk->non_pixmap_images);

	VkApplicationInfo app_info = {
	    .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
	    .pApplicationName = "picom",
	    .applicationVersion = VK_MAKE_VERSION(13, 0, 0),
	    .pEngineName = "picom-vulkan",
	    .engineVersion = VK_MAKE_VERSION(2, 0, 0),
	    .apiVersion = VK_API_VERSION_1_1,
	};
	const char *inst_exts[] = {
	    VK_KHR_SURFACE_EXTENSION_NAME,
	    VK_KHR_XCB_SURFACE_EXTENSION_NAME,
	};
	VkInstanceCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
	    .pApplicationInfo = &app_info,
	    .enabledExtensionCount = ARR_SIZE(inst_exts),
	    .ppEnabledExtensionNames = inst_exts,
	};
	if (vkCreateInstance(&ici, NULL, &vk->instance) != VK_SUCCESS) {
		log_error("Failed to create Vulkan instance");
		goto fail;
	}

	uint32_t gpu_count = 0;
	vkEnumeratePhysicalDevices(vk->instance, &gpu_count, NULL);
	if (gpu_count == 0) {
		log_error("No Vulkan physical devices found");
		goto fail;
	}
	auto gpus = ccalloc(gpu_count, VkPhysicalDevice);
	vkEnumeratePhysicalDevices(vk->instance, &gpu_count, gpus);

	uint32_t chosen_qf = UINT32_MAX;
	xcb_screen_t *scr = xcb_setup_roots_iterator(xcb_get_setup(ps->c.c)).data;
	for (uint32_t i = 0; i < gpu_count; i++) {
		uint32_t qf_count = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qf_count, NULL);
		auto qfs = ccalloc(qf_count, VkQueueFamilyProperties);
		vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qf_count, qfs);

		for (uint32_t q = 0; q < qf_count; q++) {
			if ((qfs[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
			    vkGetPhysicalDeviceXcbPresentationSupportKHR(
			        gpus[i], q, ps->c.c, scr->root_visual)) {
				vk->physical_device = gpus[i];
				chosen_qf = q;
				break;
			}
		}
		free(qfs);
		if (vk->physical_device != VK_NULL_HANDLE) {
			break;
		}
	}
	free(gpus);

	if (vk->physical_device == VK_NULL_HANDLE) {
		log_error("No Vulkan GPU supports XCB presentation");
		goto fail;
	}

	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(vk->physical_device, &props);
	vkGetPhysicalDeviceMemoryProperties(vk->physical_device, &vk->mem_props);
	log_info("Vulkan selected GPU: %s (queue family %u)", props.deviceName, chosen_qf);
	vk->graphics_queue_family = chosen_qf;

	float queue_prio = 1.0F;
	VkDeviceQueueCreateInfo dqci = {
	    .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
	    .queueFamilyIndex = chosen_qf,
	    .queueCount = 1,
	    .pQueuePriorities = &queue_prio,
	};
	const char *dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
	VkDeviceCreateInfo dci = {
	    .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
	    .queueCreateInfoCount = 1,
	    .pQueueCreateInfos = &dqci,
	    .enabledExtensionCount = ARR_SIZE(dev_exts),
	    .ppEnabledExtensionNames = dev_exts,
	};
	if (vkCreateDevice(vk->physical_device, &dci, NULL, &vk->device) != VK_SUCCESS) {
		log_error("Failed to create Vulkan logical device");
		goto fail;
	}
	vkGetDeviceQueue(vk->device, chosen_qf, 0, &vk->graphics_queue);

	VkXcbSurfaceCreateInfoKHR xsci = {
	    .sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR,
	    .connection = ps->c.c,
	    .window = target,
	};
	if (vkCreateXcbSurfaceKHR(vk->instance, &xsci, NULL, &vk->surface) != VK_SUCCESS) {
		log_error("Failed to create Vulkan XCB surface");
		goto fail;
	}

	for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
		struct vk_frame_ctx *f = &vk->frames[i];
		VkCommandPoolCreateInfo cpci = {
		    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		    .queueFamilyIndex = chosen_qf,
		};
		if (vkCreateCommandPool(vk->device, &cpci, NULL, &f->cmd_pool) != VK_SUCCESS) {
			goto fail;
		}

		VkCommandBufferAllocateInfo cbai = {
		    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		    .commandPool = f->cmd_pool,
		    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		    .commandBufferCount = 1,
		};
		if (vkAllocateCommandBuffers(vk->device, &cbai, &f->cmd_buf) != VK_SUCCESS) {
			goto fail;
		}

		VkFenceCreateInfo fci = {
		    .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
		    .flags = VK_FENCE_CREATE_SIGNALED_BIT,
		};
		VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		if (vkCreateFence(vk->device, &fci, NULL, &f->in_flight_fence) != VK_SUCCESS ||
		    vkCreateSemaphore(vk->device, &sci, NULL, &f->image_available_sem) != VK_SUCCESS ||
		    vkCreateSemaphore(vk->device, &sci, NULL, &f->render_finished_sem) != VK_SUCCESS) {
			goto fail;
		}

		VkDescriptorPoolSize pool_size = {
		    .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		    .descriptorCount = 4096,
		};
		VkDescriptorPoolCreateInfo dp_ci = {
		    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		    .maxSets = 2048,
		    .poolSizeCount = 1,
		    .pPoolSizes = &pool_size,
		};
		if (vkCreateDescriptorPool(vk->device, &dp_ci, NULL, &f->desc_pool) != VK_SUCCESS) {
			goto fail;
		}

		f->vbo_capacity = 1024 * 1024;
		f->ibo_capacity = 256 * 1024;
		if (!vk_create_buffer(vk, f->vbo_capacity, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		                      &f->vbo, &f->vbo_mem) ||
		    !vk_create_buffer(vk, f->ibo_capacity, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		                      &f->ibo, &f->ibo_mem)) {
			goto fail;
		}
		vkMapMemory(vk->device, f->vbo_mem, 0, f->vbo_capacity, 0, &f->vbo_mapped);
		vkMapMemory(vk->device, f->ibo_mem, 0, f->ibo_capacity, 0, &f->ibo_mapped);

		f->staging_capacity = 4U * 1024U * 1024U;
		if (!vk_create_buffer(vk, f->staging_capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		                      &f->staging_buf, &f->staging_mem)) {
			goto fail;
		}
		vkMapMemory(vk->device, f->staging_mem, 0, f->staging_capacity, 0, &f->staging_mapped);
	}

	if (!vk_recreate_swapchain(vk) || !vk_init_pipelines_and_resources(vk)) {
		goto fail;
	}

#ifdef CONFIG_VULKAN_XSHM
	auto shm_rep = xcb_shm_query_version_reply(
	    ps->c.c, xcb_shm_query_version(ps->c.c), NULL);
	if (shm_rep) {
		vk->shm_available = true;
		vk->shm_id = -1;
		log_info("Vulkan XShm pixmap capture enabled (MIT-SHM %u.%u)",
		         shm_rep->major_version, shm_rep->minor_version);
		free(shm_rep);
	}
#endif

	return &vk->base;

fail:
	vk_ops.deinit(&vk->base);
	return NULL;
}

static void vk_deinit(struct backend_base *base) {
	auto vk = (struct vk_data *)base;
	if (vk->device != VK_NULL_HANDLE) {
		vkDeviceWaitIdle(vk->device);
	}

	HASH_ITER2(vk->pixmap_images, img) {
		HASH_DEL(vk->pixmap_images, img);
		xcb_free_pixmap(base->c->c, img->pixmap);
		vk_destroy_image_resources(vk, img);
		free(img);
	}
	list_foreach_safe(struct vk_image, img, &vk->non_pixmap_images, siblings) {
		list_remove(&img->siblings);
		vk_destroy_image_resources(vk, img);
		free(img);
	}

#ifdef CONFIG_VULKAN_XSHM
	if (vk->shm_seg) {
		xcb_shm_detach(base->c->c, vk->shm_seg);
	}
	if (vk->shm_addr && vk->shm_addr != (void *)-1) {
		shmdt(vk->shm_addr);
	}
	if (vk->shm_id >= 0) {
		shmctl(vk->shm_id, IPC_RMID, NULL);
	}
#endif

	for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
		struct vk_frame_ctx *f = &vk->frames[i];
		vk_flush_frame_garbage(vk, f);
		if (f->staging_mapped) vkUnmapMemory(vk->device, f->staging_mem);
		if (f->staging_buf) vkDestroyBuffer(vk->device, f->staging_buf, NULL);
		if (f->staging_mem) vkFreeMemory(vk->device, f->staging_mem, NULL);
		if (f->vbo_mapped) vkUnmapMemory(vk->device, f->vbo_mem);
		if (f->ibo_mapped) vkUnmapMemory(vk->device, f->ibo_mem);
		if (f->vbo) vkDestroyBuffer(vk->device, f->vbo, NULL);
		if (f->vbo_mem) vkFreeMemory(vk->device, f->vbo_mem, NULL);
		if (f->ibo) vkDestroyBuffer(vk->device, f->ibo, NULL);
		if (f->ibo_mem) vkFreeMemory(vk->device, f->ibo_mem, NULL);
		if (f->desc_pool) vkDestroyDescriptorPool(vk->device, f->desc_pool, NULL);
		if (f->in_flight_fence) vkDestroyFence(vk->device, f->in_flight_fence, NULL);
		if (f->image_available_sem) vkDestroySemaphore(vk->device, f->image_available_sem, NULL);
		if (f->render_finished_sem) vkDestroySemaphore(vk->device, f->render_finished_sem, NULL);
		if (f->cmd_pool) vkDestroyCommandPool(vk->device, f->cmd_pool, NULL);
	}

	if (vk->sampler_linear) vkDestroySampler(vk->device, vk->sampler_linear, NULL);
	if (vk->sampler_nearest) vkDestroySampler(vk->device, vk->sampler_nearest, NULL);
	if (vk->blit_pipeline_bgra) vkDestroyPipeline(vk->device, vk->blit_pipeline_bgra, NULL);
	if (vk->blit_pipeline_r8) vkDestroyPipeline(vk->device, vk->blit_pipeline_r8, NULL);
	if (vk->blit_fast_blend_bgra) vkDestroyPipeline(vk->device, vk->blit_fast_blend_bgra, NULL);
	if (vk->blit_fast_opaque_bgra) vkDestroyPipeline(vk->device, vk->blit_fast_opaque_bgra, NULL);
	if (vk->alpha_pipeline_bgra) vkDestroyPipeline(vk->device, vk->alpha_pipeline_bgra, NULL);
	if (vk->alpha_pipeline_r8) vkDestroyPipeline(vk->device, vk->alpha_pipeline_r8, NULL);
	if (vk->blit_pipeline_layout) vkDestroyPipelineLayout(vk->device, vk->blit_pipeline_layout, NULL);
	if (vk->alpha_pipeline_layout) vkDestroyPipelineLayout(vk->device, vk->alpha_pipeline_layout, NULL);
	if (vk->desc_set_layout) vkDestroyDescriptorSetLayout(vk->device, vk->desc_set_layout, NULL);
	if (vk->rp_bgra) vkDestroyRenderPass(vk->device, vk->rp_bgra, NULL);
	if (vk->rp_r8) vkDestroyRenderPass(vk->device, vk->rp_r8, NULL);

	vk_destroy_swapchain(vk);
	if (vk->surface) vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
	if (vk->device) vkDestroyDevice(vk->device, NULL);
	if (vk->instance) vkDestroyInstance(vk->instance, NULL);
	free(vk);
}

static void vk_root_change(struct backend_base *base, session_t *ps) {
	auto vk = (struct vk_data *)base;
	vk->root_size = (ivec2){ps->root_width, ps->root_height};
	vk->back_buffer.size = vk->root_size;
	vk->swapchain_dirty = true;
}

static enum device_status vk_device_status(struct backend_base *base attr_unused) {
	return DEVICE_STATUS_NORMAL;
}

const struct backend_operations vk_ops = {
    .init = vk_init,
    .deinit = vk_deinit,
    .root_change = vk_root_change,
    .prepare = vk_prepare,
    .apply_alpha = vk_apply_alpha,
    .blit = vk_blit,
    .blur = vk_blur,
    .copy_area = vk_copy_area,
    .copy_area_quantize = vk_copy_area_quantize,
    .clear = vk_clear,
    .present = vk_present,
    .new_image = vk_new_image,
    .new_image_from_pixels = vk_new_image_from_pixels,
    .bind_pixmap = vk_bind_pixmap,
    .back_buffer = vk_back_buffer,
    .release_image = vk_release_image,
    .quirks = vk_quirks,
    .version = vk_version,
    .is_format_supported = vk_is_format_supported,
    .image_capabilities = vk_image_capabilities,
    .buffer_age = vk_buffer_age,
    .max_buffer_age = vk_max_buffer_age,
    .last_render_time = vk_last_render_time,
    .create_blur_context = vk_create_blur_context,
    .destroy_blur_context = vk_destroy_blur_context,
    .get_blur_size = vk_get_blur_size,
    .device_status = vk_device_status,
    .invalidate_image = vk_invalidate_image,
};

BACKEND_ENTRYPOINT(vk_register) {
	if (!backend_register(PICOM_BACKEND_MAJOR, PICOM_BACKEND_MINOR, "vulkan",
	                      vk_ops.init, true)) {
		log_error("Failed to register vulkan backend");
	}
}
