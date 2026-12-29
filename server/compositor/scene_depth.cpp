/*
 * WiVRn VR streaming, changed: part of WiVRn Piano, an unofficial fork
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "scene_depth.h"

#include "math/m_api.h"
#include "util/u_logging.h"
#include "utils/wivrn_vk_bundle.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace
{
// as in scene_common.glsl
struct eye_data
{
	std::array<float, 4> tangents;
	xrt_normalized_rect image;
	xrt_matrix_4x4 to_other;
	std::array<float, 4> past_tangents;
	xrt_matrix_4x4 to_past;
};
struct ubo_data
{
	std::array<eye_data, 2> eyes;
	float nearness_step;
	int32_t steps;
	int32_t has_past;
	int32_t unused;
};
struct push_data
{
	int32_t eye;
	int32_t stride;
};
const int max_steps = 64;
const float nearest = 0.3; // m. Closer things are taken to be here

std::array<float, 4> tangents(const xrt_fov & f)
{
	return {tanf(f.angle_left), tanf(f.angle_up), tanf(f.angle_right) - tanf(f.angle_left), tanf(f.angle_down) - tanf(f.angle_up)};
}

xrt_matrix_4x4 from_to(const xrt_pose & from, const xrt_pose & to)
{
	xrt_matrix_4x4 a, b, res;
	math_matrix_4x4_isometry_from_pose(&from, &a);
	math_matrix_4x4_view_from_pose(&to, &b);
	math_matrix_4x4_multiply(&b, &a, &res);
	return res;
}

vk::raii::DescriptorSetLayout make_ds_layout(wivrn::vk_bundle & vk)
{
	std::array<vk::DescriptorSetLayoutBinding, 6> bindings;
	for (uint32_t i = 0; i < bindings.size(); ++i)
		bindings[i] = {
		        .binding = i,
		        .descriptorType = i == 0 ? vk::DescriptorType::eUniformBuffer : i == 5 ? vk::DescriptorType::eStorageImage
		                                                                               : vk::DescriptorType::eCombinedImageSampler,
		        .descriptorCount = 1,
		        .stageFlags = vk::ShaderStageFlagBits::eCompute,
		};
	return {vk.device, vk::DescriptorSetLayoutCreateInfo{.bindingCount = bindings.size(), .pBindings = bindings.data()}};
}

vk::raii::PipelineLayout make_layout(wivrn::vk_bundle & vk, vk::DescriptorSetLayout ds)
{
	vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eCompute, .size = sizeof(push_data)};
	return {vk.device, vk::PipelineLayoutCreateInfo{.setLayoutCount = 1, .pSetLayouts = &ds, .pushConstantRangeCount = 1, .pPushConstantRanges = &push}};
}

vk::raii::Pipeline make_pipeline(wivrn::vk_bundle & vk, vk::PipelineLayout layout, const char * shader)
{
	auto module = vk.load_shader(shader);
	vk::raii::Pipeline res(vk.device, nullptr, vk::ComputePipelineCreateInfo{
	                                                   .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *module, .pName = "main"},
	                                                   .layout = layout,
	                                           });
	vk.name(*res, shader);
	return res;
}

vk::raii::DescriptorPool make_pool(wivrn::vk_bundle & vk, uint32_t sets)
{
	std::array sizes{
	        vk::DescriptorPoolSize{.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = sets},
	        vk::DescriptorPoolSize{.type = vk::DescriptorType::eStorageImage, .descriptorCount = sets},
	        vk::DescriptorPoolSize{.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = sets * 4},
	};
	return {vk.device, vk::DescriptorPoolCreateInfo{.maxSets = sets, .poolSizeCount = sizes.size(), .pPoolSizes = sizes.data()}};
}
} // namespace

namespace wivrn
{
const depth_settings & depth_config::get()
{
	auto now = std::chrono::steady_clock::now();
	if (now < next)
		return current;
	next = now + std::chrono::milliseconds(500);

	std::error_code ec;
	auto time = std::filesystem::last_write_time(path, ec);
	if (ec)
		time = {};
	if (time == changed)
		return current;
	changed = time;

	depth_settings res;
	try
	{
		if (not ec)
		{
			auto json = nlohmann::json::parse(std::ifstream(path));
			res.overlays = json.value("overlays", false);
			auto game = json.value("game", "off");
			if (game == "estimate")
				res.game = depth_settings::game_depth::estimate;
			else if (game == "exact")
				res.game = depth_settings::game_depth::exact;
			else if (game != "off")
				throw std::runtime_error("\"game\" must be off, exact or estimate");
			res.tolerance = std::clamp(json.value("tolerance", res.tolerance), 0.f, 1.f);
			res.sure = std::clamp(json.value("sure", res.sure), 0.01f, 1.f);
			res.shrink = std::clamp(json.value("shrink", res.shrink), 4, 16);
			res.show = json.value("show", false);
		}
	}
	catch (std::exception & e)
	{
		U_LOG_W("Layer depth: %s is not usable, keeping what was set: %s", path.c_str(), e.what());
		return current;
	}
	if (not(res == current))
		U_LOG_I("Layer depth: overlays %s, game %s", res.overlays ? "on" : "off", res.game == depth_settings::game_depth::off ? "off" : res.game == depth_settings::game_depth::exact ? "exact only"
		                                                                                                                                                                            : "estimated");
	return current = res;
}

scene_depth::scene_depth(vk_bundle & vk) :
        vk(vk),
        sampler{vk.device, vk::SamplerCreateInfo{
                                   .magFilter = vk::Filter::eLinear,
                                   .minFilter = vk::Filter::eLinear,
                                   .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                   .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                   .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                           }},
        ds_layout{make_ds_layout(vk)},
        layout{make_layout(vk, *ds_layout)},
        shrink{make_pipeline(vk, *layout, "scene_shrink")},
        match{make_pipeline(vk, *layout, "scene_match")},
        check{make_pipeline(vk, *layout, "scene_check")},
        fill{make_pipeline(vk, *layout, "scene_fill")},
        pool{make_pool(vk, sets.size())},
        ubo{vk.device,
            vk::BufferCreateInfo{.size = sizeof(ubo_data), .usage = vk::BufferUsageFlagBits::eUniformBuffer},
            VmaAllocationCreateInfo{.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, .usage = VMA_MEMORY_USAGE_AUTO},
            "scene depth UBO"}
{
	std::vector<vk::DescriptorSetLayout> layouts(sets.size(), *ds_layout);
	auto made = vk.device.allocateDescriptorSets({.descriptorPool = *pool, .descriptorSetCount = uint32_t(layouts.size()), .pSetLayouts = layouts.data()});
	for (size_t i = 0; i < sets.size(); ++i)
		sets[i] = made[i].release();
}

scene_depth::picture scene_depth::make(vk::Format format, const char * name)
{
	picture res{.image{vk.device,
	                   vk::ImageCreateInfo{
	                           .imageType = vk::ImageType::e2D,
	                           .format = format,
	                           .extent = {size.width, size.height, 1},
	                           .mipLevels = 1,
	                           .arrayLayers = 2,
	                           .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
	                   },
	                   VmaAllocationCreateInfo{.usage = VMA_MEMORY_USAGE_AUTO},
	                   name}};
	auto view = [&](vk::ImageViewType type, uint32_t first, uint32_t count) {
		return vk::raii::ImageView(vk.device, vk::ImageViewCreateInfo{
		                                              .image = vk::Image(res.image),
		                                              .viewType = type,
		                                              .format = format,
		                                              .subresourceRange = {
		                                                      .aspectMask = vk::ImageAspectFlagBits::eColor,
		                                                      .levelCount = 1,
		                                                      .baseArrayLayer = first,
		                                                      .layerCount = count,
		                                              },
		                                      });
	};
	res.all = view(vk::ImageViewType::e2DArray, 0, 2);
	res.each = {view(vk::ImageViewType::e2D, 0, 1), view(vk::ImageViewType::e2D, 1, 1)};
	return res;
}

void scene_depth::resize(vk::Extent2D wanted)
{
	if (size == wanted)
		return;
	size = wanted;
	small = make(vk::Format::eR8G8B8A8Unorm, "scene small");
	matched = make(vk::Format::eR16G16Sfloat, "scene matched");
	for (auto & i: checked)
		i = make(vk::Format::eR16G16Sfloat, "scene checked");
	for (auto & i: filled)
		i = make(vk::Format::eR16G16Sfloat, "scene filled");
	fresh = true;
	past.reset();
}

float scene_depth::estimate(vk::raii::CommandBuffer & cmd, const std::array<eye, 2> & eyes, vk::Extent2D extent, int shrink_by, int64_t time_ns)
{
	// The compositor waits for the GPU after every frame, so nothing is in use here
	resize({std::max(16u, extent.width / shrink_by), std::max(16u, extent.height / shrink_by)});

	if (past and llabs(time_ns - past_time) > 200'000'000)
		past.reset();

	auto & data = *(ubo_data *)ubo.map();
	const xrt_vec3 &a = eyes[0].pose.position, &b = eyes[1].pose.position;
	const float apart = std::max(0.02f, std::hypot(a.x - b.x, a.y - b.y, a.z - b.z));
	const float focal = size.width / tangents(eyes[0].fov)[2];
	data.nearness_step = 0.5f / (focal * apart);
	data.steps = std::clamp(int(1 / nearest / data.nearness_step) + 2, 4, max_steps);
	data.has_past = past.has_value();
	for (int i = 0; i < 2; ++i)
	{
		const auto & old = past ? (*past)[i] : eyes[i];
		data.eyes[i] = {
		        .tangents = tangents(eyes[i].fov),
		        .image = eyes[i].rect,
		        .to_other = from_to(eyes[i].pose, eyes[1 - i].pose),
		        .past_tangents = tangents(old.fov),
		        .to_past = from_to(eyes[i].pose, old.pose),
		};
	}
	const float step = data.nearness_step;
	past = eyes;
	past_time = time_ns;
	turn = 1 - turn;

	if (fresh)
	{
		std::vector<vk::ImageMemoryBarrier> barriers;
		for (picture * p: {&small, &matched, &checked[0], &checked[1], &filled[0], &filled[1]})
			barriers.push_back({
			        .dstAccessMask = vk::AccessFlagBits::eShaderWrite | vk::AccessFlagBits::eShaderRead,
			        .oldLayout = vk::ImageLayout::eUndefined,
			        .newLayout = vk::ImageLayout::eGeneral,
			        .image = vk::Image(p->image),
			        .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor, .levelCount = 1, .layerCount = 2},
			});
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eComputeShader, {}, {}, {}, barriers);
		fresh = false;
	}

	for (int pass = 0; pass < passes; ++pass)
	{
		picture & before = pass == 3 ? checked[turn] : pass > 3 ? filled[(pass - 4) % 2]
		                                                        : matched;
		picture & target = pass == 0 ? small : pass == 1 ? matched
		                               : pass == 2       ? checked[turn]
		                                                 : filled[(pass - 3) % 2];
		cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pass == 0 ? *shrink : pass == 1 ? *match
		                                                                : pass == 2       ? *check
		                                                                                  : *fill);
		for (int e = 0; e < 2; ++e)
		{
			auto set = sets[pass * 2 + e];
			auto image = [&](vk::ImageView view, vk::ImageLayout l = vk::ImageLayout::eGeneral) { return vk::DescriptorImageInfo{.sampler = *sampler, .imageView = view, .imageLayout = l}; };
			vk::DescriptorBufferInfo buffer{.buffer = ubo, .range = vk::WholeSize};
			std::array images{
			        image(eyes[e].colour, vk::ImageLayout::eShaderReadOnlyOptimal),
			        image(*small.all),
			        image(*before.all),
			        image(*checked[1 - turn].all),
			        image(*target.all),
			};
			std::array<vk::WriteDescriptorSet, 6> writes;
			writes[0] = {.dstSet = set, .dstBinding = 0, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eUniformBuffer, .pBufferInfo = &buffer};
			for (uint32_t i = 0; i < images.size(); ++i)
				writes[i + 1] = {.dstSet = set, .dstBinding = i + 1, .descriptorCount = 1, .descriptorType = i == 4 ? vk::DescriptorType::eStorageImage : vk::DescriptorType::eCombinedImageSampler, .pImageInfo = &images[i]};
			vk.device.updateDescriptorSets(writes, {});

			cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *layout, 0, set, {});
			cmd.pushConstants<push_data>(*layout, vk::ShaderStageFlagBits::eCompute, 0, push_data{.eye = e, .stride = pass < 3 ? 1 : 1 << (passes - 1 - pass)});
			cmd.dispatch((size.width + 7) / 8, (size.height + 7) / 8, 1);
		}
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eComputeShader, {}, vk::MemoryBarrier{.srcAccessMask = vk::AccessFlagBits::eShaderWrite, .dstAccessMask = vk::AccessFlagBits::eShaderRead}, {}, {});
	}
	return step;
}
} // namespace wivrn
