/*
 * WiVRn VR streaming
 * Copyright (C) 2026  dark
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

// Paint on the surfaces that a room scan has already measured, and dots that show the saved room. The PC works them out
// and sends them over a socket (adb reverse), this draws them as small squares fixed in the room.

#include "vk/allocation.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include <openxr/openxr.h>

class scan_paint
{
public:
	static constexpr uint32_t view_count = 2;
	// Same number in room-scan/live.py
	static constexpr uint16_t port = 47600;
	// 6 cm squares: enough for more than 600 square metres of surface
	static constexpr size_t max_cells = 200'000;

	// Position in the room in cm, in stage space. quality: 0 barely measured to 3 well measured for 6 cm paint,
	// 4 a detail and 5 a surface of the saved room, as dots.
	// From 16: a check point, 16 + 4 * number + style, with the position in mm
	// A cell that is sent again replaces the earlier one
	struct cell
	{
		int16_t x, y, z, quality;
	};

	// Check points are drawn as a ring with their number, in the colour of the style
	enum class point_style
	{
		saved = 0,
		selected = 1,
		touched = 2, // where it was touched just now
	};
	static constexpr int first_point_kind = 16;
	static constexpr size_t max_marks = 64;
	static cell mark(int number, glm::vec3 p, point_style style)
	{
		const auto mm = [](float x) { return int16_t(std::lround(std::clamp(x, -32.f, 32.f) * 1000)); };
		return {mm(p.x), mm(p.y), mm(p.z), int16_t(first_point_kind + 4 * number + int(style))};
	}

private:
	vk::raii::Device & device;
	vk::Extent2D output_extent;

	vk::raii::RenderPass renderpass = nullptr;
	vk::raii::PipelineLayout layout = nullptr;
	vk::raii::Pipeline pipeline = nullptr;

	image_allocation depth;
	vk::raii::ImageView depth_view = nullptr;
	std::vector<vk::raii::ImageView> image_views;
	std::vector<vk::raii::Framebuffer> framebuffers;

	buffer_allocation cells;
	uint32_t cell_count = 0; // already in the buffer
	std::unordered_map<uint64_t, uint32_t> index; // place of each cell in the buffer

	std::mutex mutex;
	std::vector<cell> received; // not in the buffer yet
	std::map<int, glm::vec3> points; // saved check points sent by the PC
	std::atomic<bool> quit = false;
	std::thread receiver;

	void receive();

public:
	scan_paint(vk::raii::Device & device, const std::vector<vk::Image> & images, vk::Extent2D extent, vk::Format format);
	scan_paint(const scan_paint &) = delete;
	~scan_paint();

	// Forget the paint and listen for new one
	void start();
	void stop();
	std::map<int, glm::vec3> saved_points();

	// Moves everything that is drawn: first turned around the vertical axis, then shifted
	struct offset
	{
		float yaw = 0;
		glm::vec3 shift{0};
	};

	// Must be recorded after the picture has been drawn to the image
	void draw(vk::raii::CommandBuffer & command_buffer, int image, const std::array<XrPosef, view_count> & pose, const std::array<XrFovf, view_count> & fov, const std::array<XrExtent2Di, view_count> & size, const offset & moved, std::span<const cell> marks = {});
};
