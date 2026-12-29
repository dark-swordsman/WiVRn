// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the server's own layer merging on a scene from a file, without a headset or a game. See docs/layer-depth.md
// squash SCENE.json    pictures: raw RGBA (sRGB), distances: raw float32. Usually called by test_depth.py
#include "main/comp_compositor.h" // first: it decides what the Vulkan headers offer

#include "compositor/layer_squasher.h"
#include "driver/wivrn_hmd.h"
#include "main/comp_frame.h"
#include "math/m_api.h"
#include "util/comp_layer_accum.h"
#include "util/comp_swapchain.h"
#include "utils/wivrn_vk_bundle.h"
#include <cstring>
#include <fstream>
#include <iostream>
#include <list>
#include <nlohmann/json.hpp>
using json = nlohmann::json;

// Only asked for its position when no game is there, which the scenes don't do
xrt_result_t wivrn::wivrn_hmd::get_view_poses(const xrt_vec3 *, int64_t, xrt_view_type, uint32_t, xrt_space_relation *, xrt_fov *, xrt_pose *)
{
	std::cerr << "a scene needs a projection layer\n";
	exit(2);
}

struct texture
{
	image_allocation image;
	vk::raii::ImageView alpha = nullptr, plain = nullptr;
	VkImageView views[2];
	struct comp_swapchain sc{};
};
static std::vector<char> load(const std::string & path)
{
	std::ifstream f(path, std::ios::binary);
	if (not f)
		throw std::runtime_error("no " + path);
	return {std::istreambuf_iterator<char>(f), {}};
}
static xrt_pose pose(const json & j)
{
	return {.orientation = {j[3], j[4], j[5], j[6]}, .position = {j[0], j[1], j[2]}};
}

int main(int argc, char ** argv)
{
	const auto scene = json::parse(std::ifstream(argv[1]));
	const std::string dir = scene["dir"];
	wivrn::vk_bundle vk;
	vk::raii::CommandPool pool(vk.device, vk::CommandPoolCreateInfo{.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer, .queueFamilyIndex = vk.queue.family_index});
	auto cmd = std::move(vk.device.allocateCommandBuffers({.commandPool = *pool, .commandBufferCount = 1})[0]);
	vk::raii::QueryPool times(vk.device, vk::QueryPoolCreateInfo{.queryType = vk::QueryType::eTimestamp, .queryCount = 2});
	auto run = [&](auto && f) {
		cmd.reset();
		cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
		f();
		cmd.end();
		vk::SubmitInfo info{.commandBufferCount = 1, .pCommandBuffers = &*cmd};
		vk.queue.queue.submit(info);
		vk.queue.queue.waitIdle();
	};
	auto buffer = [&](size_t size, vk::BufferUsageFlags usage) {
		return buffer_allocation(vk.device, vk::BufferCreateInfo{.size = size, .usage = usage}, VmaAllocationCreateInfo{.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, .usage = VMA_MEMORY_USAGE_AUTO}, "test");
	};

	std::map<std::string, texture> textures;
	auto get = [&](const json & j, bool distance = false) -> texture & {
		std::string name = j["file"];
		auto [it, made] = textures.try_emplace(name);
		if (not made)
			return it->second;
		auto & t = it->second;
		uint32_t w = j["size"][0], h = j["size"][1];
		auto format = distance ? vk::Format::eR32Sfloat : vk::Format::eR8G8B8A8Srgb;
		auto data = load(dir + "/" + name);
		if (data.size() != size_t(w) * h * 4)
			throw std::runtime_error("size of " + name);
		auto up = buffer(data.size(), vk::BufferUsageFlagBits::eTransferSrc);
		memcpy(up.map(), data.data(), data.size());
		up.unmap();
		t.image = image_allocation(vk.device, vk::ImageCreateInfo{.imageType = vk::ImageType::e2D, .format = format, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst}, VmaAllocationCreateInfo{.usage = VMA_MEMORY_USAGE_AUTO}, name);
		vk::ImageSubresourceRange range{.aspectMask = vk::ImageAspectFlagBits::eColor, .levelCount = 1, .layerCount = 1};
		run([&] {
			auto change = [&](vk::ImageLayout a, vk::ImageLayout b) { cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eAllCommands, {}, {}, {}, vk::ImageMemoryBarrier{.srcAccessMask = vk::AccessFlagBits::eMemoryWrite, .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite, .oldLayout = a, .newLayout = b, .image = vk::Image(t.image), .subresourceRange = range}); };
			change(vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
			cmd.copyBufferToImage(up, vk::Image(t.image), vk::ImageLayout::eTransferDstOptimal, vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1}, .imageExtent = {w, h, 1}});
			change(vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
		});
		vk::ImageViewCreateInfo info{.image = vk::Image(t.image), .viewType = vk::ImageViewType::e2D, .format = format, .subresourceRange = range};
		t.alpha = vk::raii::ImageView(vk.device, info);
		info.components.a = vk::ComponentSwizzle::eOne;
		t.plain = vk::raii::ImageView(vk.device, info);
		t.views[0] = *t.alpha;
		t.views[1] = *t.plain;
		t.sc.images[0].views = {&t.views[0], &t.views[1]};
		t.sc.images[0].array_size = 1;
		return t;
	};
	auto sub = [](const json & j) {
		const int w = j["size"][0], h = j["size"][1];
		auto r = j.value("rect", std::vector<int>{0, 0, w, h});
		return xrt_sub_image{.image_index = 0, .array_index = 0, .rect = {.offset = {r[0], r[1]}, .extent = {r[2], r[3]}}, .norm_rect = {float(r[0]) / w, float(r[1]) / h, float(r[2]) / w, float(r[3]) / h}};
	};

	const uint32_t W = scene["output"][0], H = scene["output"][1];
	wivrn::layer_squasher squasher(vk, {W, H, 1}, scene.value("settings", ""));
	auto down = buffer(size_t(W) * H * 4 * 2, vk::BufferUsageFlagBits::eTransferDst);
	json report = json::array();
	alignas(wivrn::wivrn_hmd) static char nobody[sizeof(wivrn::wivrn_hmd)];

	int n = 0;
	for (const auto & f: scene["frames"])
	{
		auto accum = std::make_unique<comp_layer_accum>();
		const int64_t time = int64_t(n + 1) * 13'888'889 + 1'000'000'000;
		for (const auto & l: f["layers"])
		{
			auto & c = accum->layers[accum->layer_count++];
			auto & d = c.data;
			d.timestamp = time;
			d.view_count = 2;
			d.flags = xrt_layer_composition_flags(l.value("flags", 0));
			d.flip_y = l.value("flip", false);
			if (l.contains("bias"))
			{
				d.flags = xrt_layer_composition_flags(d.flags | XRT_LAYER_COMPOSITION_COLOR_BIAS_SCALE);
				d.color_scale = {1, 1, 1, l.value("alpha", 1.f)};
				d.color_bias = {0, 0, 0, l["bias"]};
			}
			const std::string kind = l["kind"];
			if (kind == "game")
			{
				const bool sent = l["views"][0].contains("distance");
				d.type = sent ? XRT_LAYER_PROJECTION_DEPTH : XRT_LAYER_PROJECTION;
				for (int e = 0; e < 2; ++e)
				{
					const auto & v = l["views"][e];
					const auto & a = v["fov"];
					(sent ? d.depth.v : d.proj.v)[e] = {.sub = sub(v), .fov = {.angle_left = a[0], .angle_right = a[1], .angle_up = a[2], .angle_down = a[3]}, .pose = pose(v["pose"])};
					c.sc_array[e] = &get(v).sc.base.base;
					if (sent)
					{
						const auto & s = v["distance"];
						auto number = [&](const char * k) { return s[k].is_null() ? INFINITY : s[k].get<float>(); };
						d.depth.d[e] = {.sub = sub(s), .min_depth = 0, .max_depth = 1, .near_z = number("near"), .far_z = number("far")};
						c.sc_array[XRT_MAX_VIEWS + e] = &get(s, true).sc.base.base;
					}
				}
			}
			else if (kind == "quad")
			{
				d.type = XRT_LAYER_QUAD;
				d.quad = {.visibility = xrt_layer_eye_visibility(l.value("eyes", int(XRT_LAYER_EYE_VISIBILITY_BOTH))), .sub = sub(l), .pose = pose(l["pose"]), .size = {l["width"], l["height"]}};
				c.sc_array[0] = &get(l).sc.base.base;
			}
			else
			{
				d.type = XRT_LAYER_CYLINDER;
				d.cylinder = {.visibility = XRT_LAYER_EYE_VISIBILITY_BOTH, .sub = sub(l), .pose = pose(l["pose"]), .radius = l["radius"], .central_angle = l["angle"], .aspect_ratio = l["aspect"]};
				c.sc_array[0] = &get(l).sc.base.base;
			}
		}
		comp_frame frame{.id = n, .predicted_display_time_ns = time};
		std::array<xrt_rect, 2> rects;
		std::vector<double> us;
		const int repeat = f.value("repeat", 1);
		for (int i = 0; i < repeat; ++i)
		{
			run([&] {
				cmd.resetQueryPool(*times, 0, 2);
				cmd.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, *times, 0);
				std::tie(std::ignore, std::ignore, rects) = squasher.do_layers(vk.device, cmd, *reinterpret_cast<wivrn::wivrn_hmd *>(nobody), 13'888'889, frame, *accum, xrt_rect{.extent = {int(W), int(H)}});
				cmd.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *times, 1);
				if (i + 1 < repeat)
					return;
				cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, vk::MemoryBarrier{.srcAccessMask = vk::AccessFlagBits::eMemoryWrite, .dstAccessMask = vk::AccessFlagBits::eTransferRead}, {}, {});
				cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, vk::ImageMemoryBarrier{.srcAccessMask = vk::AccessFlagBits::eMemoryWrite, .dstAccessMask = vk::AccessFlagBits::eTransferRead, .oldLayout = vk::ImageLayout::eGeneral, .newLayout = vk::ImageLayout::eTransferSrcOptimal, .image = squasher.get_image(), .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor, .levelCount = 1, .layerCount = 2}});
				cmd.copyImageToBuffer(squasher.get_image(), vk::ImageLayout::eTransferSrcOptimal, down, vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 2}, .imageExtent = {W, H, 1}});
			});
			auto [res, ts] = times.getResults<uint64_t>(0, 2, 16, 8, vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
			us.push_back((ts[1] - ts[0]) * vk.physical_device.getProperties().limits.timestampPeriod / 1e3);
		}
		std::ranges::sort(us);
		if (f.value("save", true))
			std::ofstream(dir + "/out" + std::to_string(n) + ".raw", std::ios::binary).write((char *)down.map(), size_t(W) * H * 4 * 2);
		report.push_back({{"us", us[us.size() / 2]}, {"us_max", us.back()}, {"rect", {rects[0].extent.w, rects[0].extent.h}}});
		++n;
	}
	std::cout << report << std::endl;
	_exit(0); // the textures were never real swapchains
}
