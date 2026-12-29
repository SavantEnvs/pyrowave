// Shared in-process Vulkan device + image helpers for the pyrowave harnesses.
// The device is created once (lavapipe software ICD) and is only ever used as a compute backend.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "device.hpp"
#include "context.hpp"
#include "pyrowave_config.hpp"
#include "pyrowave_common.hpp"
#include "pyrowave_decoder.hpp"
#include "pyrowave_encoder.hpp"

struct VkEnv
{
	Vulkan::Context ctx;
	Vulkan::Device dev;
};

static VkEnv *g_env;

static inline void vk_env_init()
{
	if (g_env)
		return;
	// lavapipe reports 8-wide subgroups by default; PyroWave's encoder needs a fixed subgroup size of
	// 16/32/64. A 512-bit native vector width makes llvmpipe expose size 16. Must be set before the
	// ICD is loaded.
	setenv("LP_NATIVE_VECTOR_WIDTH", "512", 1);
	if (!Vulkan::Context::init_loader(nullptr))
	{
		fprintf(stderr, "No Vulkan loader.\n");
		abort();
	}
	auto *env = new VkEnv;
	if (!env->ctx.init_instance_and_device(nullptr, 0, nullptr, 0, Vulkan::CONTEXT_CREATION_ENABLE_PUSH_DESCRIPTOR_BIT))
	{
		fprintf(stderr, "No Vulkan device (is lavapipe installed?).\n");
		abort();
	}
	env->dev.set_context(env->ctx);
	g_env = env;
}

struct YCbCrImages
{
	Vulkan::ImageHandle images[3];
	PyroWave::ViewBuffers views;
};

static inline YCbCrImages create_ycbcr_images(Vulkan::Device &device, int width, int height, VkFormat fmt,
                                              PyroWave::ChromaSubsampling chroma)
{
	YCbCrImages images;
	auto info = Vulkan::ImageCreateInfo::immutable_2d_image(width, height, fmt);
	info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
	             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
	images.images[0] = device.create_image(info);
	if (chroma == PyroWave::ChromaSubsampling::Chroma420)
	{
		info.width >>= 1;
		info.height >>= 1;
	}
	images.images[1] = device.create_image(info);
	images.images[2] = device.create_image(info);
	for (int i = 0; i < 3; i++)
		images.views.planes[i] = &images.images[i]->get_view();
	return images;
}

// Record a decode into a fresh command buffer, submit and wait. Mirrors decode.cpp.
static inline void decode_and_wait(Vulkan::Device &device, PyroWave::Decoder &dec, const YCbCrImages &outputs)
{
	auto cmd = device.request_command_buffer();
	for (auto &img : outputs.images)
	{
		cmd->image_barrier(*img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		                   VK_PIPELINE_STAGE_2_COPY_BIT, 0,
		                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
	}
	dec.decode(*cmd, outputs.views);
	Vulkan::Fence fence;
	device.submit(cmd, &fence);
	device.next_frame_context();
	if (fence)
		fence->wait();
}
