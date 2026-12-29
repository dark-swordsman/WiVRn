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

#include "guard_view.h"

#include "application.h"
#include "vk/pipeline.h"
#include "vk/shader.h"

#include <arpa/inet.h>
#include <chrono>
#include <cstring>
#include <glm/gtc/quaternion.hpp>
#include <netinet/in.h>
#include <poll.h>
#include <spdlog/spdlog.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vk_mem_alloc.h>

namespace
{
struct push_constants
{
	glm::vec4 rows[3];
	glm::vec4 proj;
	glm::vec4 who[3];
	glm::vec4 fade;
};
static_assert(sizeof(push_constants) == 128); // no more than this is guaranteed
} // namespace

guard_loader::~guard_loader()
{
	quit = true;
	if (thread.joinable())
		thread.join();
}

void guard_loader::want(double now)
{
	if (busy or now < next_try)
		return;
	if (thread.joinable())
		thread.join();
	next_try = now + 60;
	busy = true;
	// The recorder starts guard.py when it reads this
	spdlog::info("scanguard start");
	thread = std::thread(&guard_loader::receive, this);
}

std::optional<room_guard::plan> guard_loader::take()
{
	std::lock_guard lock(mutex);
	return std::exchange(received, std::nullopt);
}

void guard_loader::receive()
{
	using namespace std::chrono_literals;
	using clock = std::chrono::steady_clock;
	const auto end = clock::now() + 50s; // the first time, the PC has to work it out
	while (not quit and clock::now() < end)
	{
		std::vector<char> data;
		int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0)
			break;
		sockaddr_in address{.sin_family = AF_INET, .sin_port = htons(room_guard::port)};
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
		{
			std::array<char, 16384> buffer;
			while (not quit and clock::now() < end and data.size() < 1'000'000)
			{
				pollfd p{.fd = fd, .events = POLLIN};
				if (poll(&p, 1, 100) <= 0)
					continue;
				const ssize_t n = recv(fd, buffer.data(), buffer.size(), 0);
				if (n <= 0)
					break;
				data.insert(data.end(), buffer.begin(), buffer.begin() + n);
			}
		}
		close(fd);
		// adb accepts the connection even when nobody is there on the PC: then it ends without data
		if (auto plan = room_guard::plan::parse(data))
		{
			spdlog::info("Floor plan of {}: {} dots, {} lines, {} suggestions", plan->room, plan->dots.size(), plan->lines.size(), plan->suggestions.size());
			std::lock_guard lock(mutex);
			received = std::move(plan);
			break;
		}
		if (not data.empty())
			spdlog::warn("Damaged floor plan from the PC, {} bytes", data.size());
		for (int i = 0; i < 5 and not quit; ++i)
			std::this_thread::sleep_for(100ms);
	}
	busy = false;
}

guard_view::guard_view(vk::raii::Device & device, vk::RenderPass renderpass) :
        device(device)
{
	vk::PushConstantRange range{.stageFlags = vk::ShaderStageFlagBits::eVertex, .size = sizeof(push_constants)};
	layout = vk::raii::PipelineLayout(device, vk::PipelineLayoutCreateInfo{.pushConstantRangeCount = 1, .pPushConstantRanges = &range});

	auto vertex_shader = load_shader(device, "room_guard.vert");
	auto fragment_shader = load_shader(device, "room_guard.frag");
	using room_guard::mark;
	vk::pipeline_builder info{
	        .flags = {},
	        .Stages = {
	                {.stage = vk::ShaderStageFlagBits::eVertex, .module = *vertex_shader, .pName = "main"},
	                {.stage = vk::ShaderStageFlagBits::eFragment, .module = *fragment_shader, .pName = "main"},
	        },
	        .VertexBindingDescriptions = {{.binding = 0, .stride = sizeof(mark), .inputRate = vk::VertexInputRate::eInstance}},
	        .VertexAttributeDescriptions = {
	                {.location = 0, .binding = 0, .format = vk::Format::eR32G32B32A32Sfloat, .offset = offsetof(mark, a)},
	                {.location = 1, .binding = 0, .format = vk::Format::eR32G32B32Sfloat, .offset = offsetof(mark, b)},
	                {.location = 2, .binding = 0, .format = vk::Format::eR8G8B8A8Unorm, .offset = offsetof(mark, colour)},
	        },
	        .InputAssemblyState = {{.topology = vk::PrimitiveTopology::eTriangleStrip}},
	        .Viewports = {{}},
	        .Scissors = {{}},
	        .RasterizationState = {{.polygonMode = vk::PolygonMode::eFill, .cullMode = vk::CullModeFlagBits::eNone, .lineWidth = 1}},
	        .MultisampleState = {{.rasterizationSamples = vk::SampleCountFlagBits::e1}},
	        .ColorBlendState = {.flags = {}},
	        .ColorBlendAttachments = {{
	                .blendEnable = true,
	                .srcColorBlendFactor = vk::BlendFactor::eOne,
	                .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
	                .colorBlendOp = vk::BlendOp::eAdd,
	                .srcAlphaBlendFactor = vk::BlendFactor::eOne,
	                .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
	                .alphaBlendOp = vk::BlendOp::eAdd,
	                .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
	        }},
	        .DynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor},
	        .layout = *layout,
	        .renderPass = renderpass,
	        .subpass = 0,
	};
	pipeline = device.createGraphicsPipeline(application::get_pipeline_cache(), info);

	const auto allocate = [&](size_t count) {
		return buffer_allocation(
		        device,
		        vk::BufferCreateInfo{.size = count * sizeof(mark), .usage = vk::BufferUsageFlagBits::eVertexBuffer, .sharingMode = vk::SharingMode::eExclusive},
		        VmaAllocationCreateInfo{.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT});
	};
	fixed = allocate(room_guard::max_dots + room_guard::max_lines);
	moving = allocate(max_moving);
}

void guard_view::set_plan(const room_guard::plan & plan)
{
	dots = room_guard::dot_grid(plan.dots);
	auto * out = reinterpret_cast<room_guard::mark *>(fixed.map());
	constexpr uint32_t red = room_guard::colour(1, 0.08, 0.05), pale = room_guard::colour(0.6, 0.9, 1);
	for (const auto & p: dots.sorted)
		*out++ = {p, 0.022, p, red};
	for (const auto & l: plan.lines)
		*out++ = {l[0], 0.012, l[1], pale};
	line_count = plan.lines.size();
	loaded = plan.room;
}

bool guard_view::prepare(const room_guard::set & set, const box_set & room, const room_guard::body & who, bool show_all, const std::vector<room_guard::boundary> & suggestions, std::optional<size_t> selected_suggestion, const std::vector<room_guard::mark> * only, const level_pose * moved)
{
	const auto & o = set.options;
	this->who = who;
	place = moved ? *moved : room.place;
	fixed_draws.clear();
	moving_draws.clear();
	marks.clear();

	if (not loaded.empty() and loaded == room.room)
	{
		// Fades out when the user has not moved for a while
		if ((moved or (o.outline and set.awake > 0)) and line_count)
		{
			const float range = moved ? std::max(o.outline_range, 4.f) : o.outline_range;
			fixed_draws.push_back({uint32_t(dots.sorted.size()), line_count, {range, range / 2, moved ? 1.f : o.outline_strength * set.awake, 0.3}, true});
		}
		if (o.dots and not moved and set.awake > 0)
			for (const auto & [first, count]: dots.near(who, o.show))
				fixed_draws.push_back({first, count, {o.show, o.full, o.dots_strength * set.awake, o.above}});
	}

	const auto add = [&](const passthrough_box & box, uint32_t colour, glm::vec4 fade) {
		const uint32_t first = marks.size();
		room_guard::draw(marks, box, colour, fade.x > 0);
		if (marks.size() > max_moving)
			marks.resize(first);
		else
			moving_draws.push_back({first, uint32_t(marks.size()) - first, fade});
	};
	if (only)
	{
		marks = *only;
		if (marks.size() > max_moving)
			marks.resize(max_moving);
		if (not marks.empty())
			moving_draws.push_back({0, uint32_t(marks.size()), {0, 0, 1, 0}});
	}
	for (size_t i = 0; i < set.boundaries.size() and not only; ++i)
	{
		const auto & b = set.boundaries[i];
		if (b.light <= 0 or not set.here(b, room))
			continue;
		if (show_all)
			add(b.box, i == set.selected and not set.cutout_chosen ? room_guard::colour(0.1, 1, 0.25) : b.kind == room_guard::boundary::shape::zone ? room_guard::colour(0.75, 0.4, 1)
			                                                                                                                                        : room_guard::colour(1, 0.45, 0),
			    {0, 0, b.enabled ? 0.8f : 0.3f, 0});
		else if (const float show = b.from.distance(o.show); std::isinf(show))
			add(b.box, room_guard::colour(1, 0.3, 0), {0, 0, b.light * o.boundaries_strength, 0});
		else
			// The part around the user. How strong it is was decided for the boundary as a whole
			add(b.box, room_guard::colour(1, 0.3, 0), {show + 0.8f, show + 0.1f, b.light * o.boundaries_strength, 1000});
	}
	if (show_all and not only)
		for (size_t i = 0; i < suggestions.size(); ++i)
			if (suggestions[i].room == room.room)
				add(suggestions[i].box, i == selected_suggestion ? room_guard::colour(0.3, 0.8, 1) : room_guard::colour(0.15, 0.3, 0.9), {0, 0, i == selected_suggestion ? 0.9f : 0.25f, 0});

	if (not marks.empty())
		std::ranges::copy(marks, reinterpret_cast<room_guard::mark *>(moving.map()));
	return not fixed_draws.empty() or not moving_draws.empty();
}

void guard_view::draw(vk::raii::CommandBuffer & command_buffer, uint32_t view, const XrPosef & picture, const XrPosef & eye_pose, const XrFovf & fov)
{
	// Moving the room is the same as moving the eye the other way. The headset corrects the picture only for turns, so a pixel ends up
	// in the direction it had when rendered, seen from where the eye is now
	const auto to_room = place.inverse();
	const auto & q = picture.orientation;
	const glm::mat3 r = glm::mat3_cast(glm::angleAxis(to_room.yaw, glm::vec3{0, 1, 0})) * glm::mat3_cast(glm::quat(q.w, q.x, q.y, q.z));
	const glm::vec3 eye = to_room({eye_pose.position.x, eye_pose.position.y, eye_pose.position.z});
	const float left = std::tan(fov.angleLeft), right = std::tan(fov.angleRight), up = std::tan(fov.angleUp), down = std::tan(fov.angleDown);
	push_constants pc{.proj = {2 / (right - left), -(right + left) / (right - left), 2 / (down - up), -(up + down) / (down - up)}};
	for (int i = 0; i < 3; ++i)
		pc.rows[i] = glm::vec4(r[i], -glm::dot(r[i], eye));

	command_buffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
	const auto draw_all = [&](vk::Buffer buffer, const std::vector<draw_call> & calls) {
		if (calls.empty())
			return;
		command_buffer.bindVertexBuffers(0, buffer, vk::DeviceSize(0));
		for (const draw_call * last = nullptr; const auto & c: calls)
		{
			// Neighbouring groups of dots have the same values
			if (not last or last->fade != c.fade or last->head_only != c.head_only)
			{
				pc.fade = c.fade;
				for (int i = 0; i < 3; ++i)
					pc.who[i] = who.parts[i] and (i == 0 or not c.head_only) ? glm::vec4(*who.parts[i], 1) : glm::vec4(0);
				command_buffer.pushConstants<push_constants>(*layout, vk::ShaderStageFlagBits::eVertex, 0, pc);
			}
			last = &c;
			command_buffer.draw(4, c.count, 0, c.first);
		}
	};
	draw_all(vk::Buffer(fixed), fixed_draws);
	draw_all(vk::Buffer(moving), moving_draws);
}
