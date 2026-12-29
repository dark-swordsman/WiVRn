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

#pragma once

#include "vk/allocation.h"

#include "xrt/xrt_defines.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

namespace wivrn
{
struct vk_bundle;

// What layer-depth.json says, next to config.json. Everything is off without the file. See docs/layer-depth.md
struct depth_settings
{
	enum class game_depth
	{
		off,
		exact,    // only of programs that send it
		estimate, // from the two eyes, if the program doesn't
	};
	bool overlays = false; // overlays hide each other by distance
	game_depth game = game_depth::off;
	float tolerance = 0.01; // m: overlays closer together keep the order of the programs
	float sure = 0.6;       // how sure the estimate must be to hide an overlay: more leaves more visible
	int shrink = 8;         // the estimate works on a picture this many times smaller
	bool show = false;      // draws the distance instead of the game

	bool operator==(const depth_settings &) const = default;
};

class depth_config
{
	std::filesystem::path path;
	std::filesystem::file_time_type changed{};
	std::chrono::steady_clock::time_point next{};
	depth_settings current;

public:
	explicit depth_config(std::filesystem::path path) :
	        path(std::move(path)) {}
	// Looks at the file twice a second
	const depth_settings & get();
};

// Works out how far away the game's picture is, from the difference between the eyes
class scene_depth
{
public:
	struct eye
	{
		vk::ImageView colour;
		xrt_normalized_rect rect; // where the view is in the image
		xrt_pose pose;
		xrt_fov fov;
	};

private:
	static constexpr int fills = 5;
	static constexpr int passes = 3 + fills;

	vk_bundle & vk;
	vk::raii::Sampler sampler;
	vk::raii::DescriptorSetLayout ds_layout;
	vk::raii::PipelineLayout layout;
	vk::raii::Pipeline shrink, match, check, fill;
	vk::raii::DescriptorPool pool;
	std::array<vk::DescriptorSet, 2 * passes> sets;
	buffer_allocation ubo;

	struct picture
	{
		image_allocation image;
		vk::raii::ImageView all = nullptr;
		std::array<vk::raii::ImageView, 2> each{nullptr, nullptr};
	};
	vk::Extent2D size{};
	bool fresh = false; // images were just made
	picture small, matched;
	std::array<picture, 2> checked, filled;
	int turn = 0;
	std::optional<std::array<eye, 2>> past;
	int64_t past_time = 0;

	void resize(vk::Extent2D);
	picture make(vk::Format, const char * name);

public:
	explicit scene_depth(vk_bundle &);

	// Records the work. extent: of one view of the game. Returns the nearness that half a pixel stands for
	float estimate(vk::raii::CommandBuffer &, const std::array<eye, 2> &, vk::Extent2D extent, int shrink, int64_t time_ns);

	vk::ImageView nearness(int view) const
	{
		return *filled[(fills - 1) % 2].each[view];
	}
	vk::ImageView colour(int view) const
	{
		return *small.each[view];
	}
};
} // namespace wivrn
