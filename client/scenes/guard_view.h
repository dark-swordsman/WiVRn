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

// Draws the warnings of room_guard.h into the streamed picture, and gets the floor plan from the PC

#include "room_guard.h"
#include "vk/allocation.h"

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include <openxr/openxr.h>

// Asks the recorder on the PC for the floor plan of the saved room, on a thread of its own
class guard_loader
{
	std::thread thread;
	std::atomic<bool> quit = false;
	std::mutex mutex;
	std::optional<room_guard::plan> received;
	std::atomic<bool> busy = false;
	double next_try = 0;

	void receive();

public:
	guard_loader() = default;
	guard_loader(const guard_loader &) = delete;
	~guard_loader();

	// Starts loading, unless it is at it or has failed a moment ago
	void want(double now);
	// The room has changed: no need to wait after the last time
	void again()
	{
		next_try = 0;
	}
	bool loading() const
	{
		return busy;
	}
	std::optional<room_guard::plan> take();
};

class guard_view
{
public:
	static constexpr uint32_t view_count = 2;
	static constexpr size_t max_moving = 24'000; // boundaries and suggestions, written every frame

private:
	struct draw_call
	{
		uint32_t first, count;
		glm::vec4 fade; // see the shader
		bool head_only = false;
	};

	vk::raii::Device & device;
	vk::raii::PipelineLayout layout = nullptr;
	vk::raii::Pipeline pipeline = nullptr;

	buffer_allocation fixed; // dots, then lines of the outline
	buffer_allocation moving;
	std::vector<draw_call> fixed_draws;
	std::vector<draw_call> moving_draws;
	std::vector<room_guard::mark> marks;

	room_guard::dot_grid dots;
	uint32_t line_count = 0;
	std::string loaded; // room of the fixed buffer
	room_guard::body who;
	level_pose place;

public:
	guard_view(vk::raii::Device & device, vk::RenderPass renderpass);
	guard_view(const guard_view &) = delete;

	void set_plan(const room_guard::plan & plan);

	// Decides what is drawn in this frame. who: in room coordinates. Returns false if there is nothing.
	// only: draw these instead of the boundaries and suggestions. moved: while the user moves the room, it is here instead, and the
	// outline shows in any case. The previous frame must be finished
	bool prepare(const room_guard::set & set, const box_set & room, const room_guard::body & who, bool show_all, const std::vector<room_guard::boundary> & suggestions, std::optional<size_t> selected_suggestion, const std::vector<room_guard::mark> * only = nullptr, const level_pose * moved = nullptr);

	// Inside of the render pass
	void draw(vk::raii::CommandBuffer & command_buffer, uint32_t view, const XrPosef & picture, const XrPosef & eye, const XrFovf & fov);
};
