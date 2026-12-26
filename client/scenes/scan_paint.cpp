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

#include "scan_paint.h"

#include "application.h"
#include "vk/pipeline.h"
#include "vk/shader.h"

#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <glm/glm.hpp>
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
	glm::vec4 row_x;
	glm::vec4 row_y;
	glm::vec4 row_z;
	glm::vec4 proj;
};
constexpr vk::Format depth_format = vk::Format::eD16Unorm;
} // namespace

scan_paint::scan_paint(vk::raii::Device & device, const std::vector<vk::Image> & images, vk::Extent2D extent, vk::Format format) :
        device(device),
        output_extent(extent)
{
	std::array attachments{
	        vk::AttachmentDescription{
	                .format = format,
	                .samples = vk::SampleCountFlagBits::e1,
	                .loadOp = vk::AttachmentLoadOp::eLoad,
	                .storeOp = vk::AttachmentStoreOp::eStore,
	                .initialLayout = vk::ImageLayout::eColorAttachmentOptimal,
	                .finalLayout = vk::ImageLayout::eColorAttachmentOptimal,
	        },
	        vk::AttachmentDescription{
	                .format = depth_format,
	                .samples = vk::SampleCountFlagBits::e1,
	                .loadOp = vk::AttachmentLoadOp::eClear,
	                .storeOp = vk::AttachmentStoreOp::eDontCare,
	                .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
	                .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
	                .finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
	        },
	};
	vk::AttachmentReference color_ref{.attachment = 0, .layout = vk::ImageLayout::eColorAttachmentOptimal};
	vk::AttachmentReference depth_ref{.attachment = 1, .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal};
	vk::SubpassDescription subpass{
	        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
	        .colorAttachmentCount = 1,
	        .pColorAttachments = &color_ref,
	        .pDepthStencilAttachment = &depth_ref,
	};
	// Wait for the picture, and for the depth of the other eye which uses the same image
	const auto stages = vk::PipelineStageFlagBits::eColorAttachmentOutput | vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests;
	vk::SubpassDependency dependency{
	        .srcSubpass = vk::SubpassExternal,
	        .dstSubpass = 0,
	        .srcStageMask = stages,
	        .dstStageMask = stages,
	        .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite | vk::AccessFlagBits::eDepthStencilAttachmentWrite,
	        .dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead | vk::AccessFlagBits::eColorAttachmentWrite | vk::AccessFlagBits::eDepthStencilAttachmentRead | vk::AccessFlagBits::eDepthStencilAttachmentWrite,
	};
	renderpass = device.createRenderPass(vk::RenderPassCreateInfo{
	        .attachmentCount = attachments.size(),
	        .pAttachments = attachments.data(),
	        .subpassCount = 1,
	        .pSubpasses = &subpass,
	        .dependencyCount = 1,
	        .pDependencies = &dependency,
	});

	depth = image_allocation{
	        device,
	        vk::ImageCreateInfo{
	                .imageType = vk::ImageType::e2D,
	                .format = depth_format,
	                .extent = {.width = extent.width, .height = extent.height, .depth = 1},
	                .mipLevels = 1,
	                .arrayLayers = 1,
	                .samples = vk::SampleCountFlagBits::e1,
	                .tiling = vk::ImageTiling::eOptimal,
	                .usage = vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransientAttachment,
	        },
	        VmaAllocationCreateInfo{
	                .usage = VMA_MEMORY_USAGE_AUTO,
	                .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	        }};
	depth_view = vk::raii::ImageView(
	        device,
	        vk::ImageViewCreateInfo{
	                .image = depth,
	                .viewType = vk::ImageViewType::e2D,
	                .format = depth_format,
	                .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eDepth, .levelCount = 1, .layerCount = 1},
	        });

	for (vk::Image image: images)
	{
		for (uint32_t view = 0; view < view_count; ++view)
		{
			image_views.emplace_back(
			        device,
			        vk::ImageViewCreateInfo{
			                .image = image,
			                .viewType = vk::ImageViewType::e2D,
			                .format = format,
			                .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor, .levelCount = 1, .baseArrayLayer = view, .layerCount = 1},
			        });
			std::array<vk::ImageView, 2> views{*image_views.back(), *depth_view};
			vk::FramebufferCreateInfo info{
			        .renderPass = *renderpass,
			        .width = extent.width,
			        .height = extent.height,
			        .layers = 1,
			};
			info.setAttachments(views);
			framebuffers.emplace_back(device, info);
		}
	}

	vk::PushConstantRange range{.stageFlags = vk::ShaderStageFlagBits::eVertex, .size = sizeof(push_constants)};
	layout = vk::raii::PipelineLayout(device, vk::PipelineLayoutCreateInfo{.pushConstantRangeCount = 1, .pPushConstantRanges = &range});

	auto vertex_shader = load_shader(device, "scan_paint.vert");
	auto fragment_shader = load_shader(device, "scan_paint.frag");
	vk::pipeline_builder info{
	        .flags = {},
	        .Stages = {
	                {.stage = vk::ShaderStageFlagBits::eVertex, .module = *vertex_shader, .pName = "main"},
	                {.stage = vk::ShaderStageFlagBits::eFragment, .module = *fragment_shader, .pName = "main"},
	        },
	        .VertexBindingDescriptions = {{.binding = 0, .stride = sizeof(cell), .inputRate = vk::VertexInputRate::eInstance}},
	        .VertexAttributeDescriptions = {{.location = 0, .binding = 0, .format = vk::Format::eR16G16B16A16Sint, .offset = 0}},
	        .InputAssemblyState = {{.topology = vk::PrimitiveTopology::eTriangleStrip}},
	        .Viewports = {{}},
	        .Scissors = {{}},
	        .RasterizationState = {{.polygonMode = vk::PolygonMode::eFill, .cullMode = vk::CullModeFlagBits::eNone, .lineWidth = 1}},
	        .MultisampleState = {{.rasterizationSamples = vk::SampleCountFlagBits::e1}},
	        .DepthStencilState = {{.depthTestEnable = true, .depthWriteEnable = true, .depthCompareOp = vk::CompareOp::eGreater}},
	        .ColorBlendState = {.flags = {}},
	        .ColorBlendAttachments = {{.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA}},
	        .DynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor},
	        .layout = *layout,
	        .renderPass = *renderpass,
	        .subpass = 0,
	};
	pipeline = device.createGraphicsPipeline(application::get_pipeline_cache(), info);

	cells = buffer_allocation(
	        device,
	        vk::BufferCreateInfo{.size = (max_cells + max_marks) * sizeof(cell), .usage = vk::BufferUsageFlagBits::eVertexBuffer, .sharingMode = vk::SharingMode::eExclusive},
	        VmaAllocationCreateInfo{.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT});
}

scan_paint::~scan_paint()
{
	stop();
}

void scan_paint::start()
{
	stop();
	cell_count = 0;
	index.clear();
	received.clear();
	points.clear();
	quit = false;
	receiver = std::thread(&scan_paint::receive, this);
}

void scan_paint::stop()
{
	quit = true;
	if (receiver.joinable())
		receiver.join();
}

std::map<int, glm::vec3> scan_paint::saved_points()
{
	std::lock_guard lock(mutex);
	return points;
}

void scan_paint::receive()
{
	using namespace std::chrono_literals;
	while (not quit)
	{
		int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0)
			return;
		sockaddr_in address{.sin_family = AF_INET, .sin_port = htons(port)};
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

		if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
		{
			std::array<cell, 512> buffer;
			size_t filled = 0;
			while (not quit)
			{
				pollfd p{.fd = fd, .events = POLLIN};
				if (poll(&p, 1, 100) <= 0)
					continue;
				const ssize_t n = recv(fd, reinterpret_cast<char *>(buffer.data()) + filled, sizeof(buffer) - filled, 0);
				if (n <= 0)
					break;
				filled += n;
				const size_t whole = filled / sizeof(cell);
				{
					std::lock_guard lock(mutex);
					for (const cell & c: std::span(buffer).first(whole))
					{
						if (c.quality >= first_point_kind)
							points[(c.quality - first_point_kind) / 4] = glm::vec3(c.x, c.y, c.z) / 1000.f;
						else
							received.push_back(c);
					}
				}
				filled -= whole * sizeof(cell);
				std::memmove(buffer.data(), buffer.data() + whole, filled);
			}
		}
		close(fd);
		if (not quit)
			std::this_thread::sleep_for(200ms);
	}
}

void scan_paint::draw(vk::raii::CommandBuffer & command_buffer, int image, const std::array<XrPosef, view_count> & pose, const std::array<XrFovf, view_count> & fov, const std::array<XrExtent2Di, view_count> & size, const offset & moved, std::span<const cell> marks)
{
	marks = marks.first(std::min(marks.size(), max_marks));
	{
		// An earlier frame may still be reading the buffer: at worst it sees a new quality early
		std::lock_guard lock(mutex);
		auto * out = reinterpret_cast<cell *>(cells.map());
		for (const cell & c: received)
		{
			const uint64_t key = uint64_t(uint16_t(c.x)) << 32 | uint64_t(uint16_t(c.y)) << 16 | uint16_t(c.z);
			if (auto it = index.find(key); it != index.end())
				out[it->second].quality = c.quality;
			else if (cell_count < max_cells)
			{
				out[cell_count] = c;
				index.emplace(key, cell_count++);
			}
		}
		received.clear();
		std::ranges::copy(marks, out + max_cells);
	}
	if (cell_count == 0 and marks.empty())
		return;

	for (uint32_t view = 0; view < view_count; ++view)
	{
		const auto & q = pose[view].orientation;
		// Moving the paint is the same as moving the eye the other way
		const glm::mat3 back = glm::transpose(glm::mat3_cast(glm::angleAxis(moved.yaw, glm::vec3{0, 1, 0})));
		const glm::mat3 to_world = back * glm::mat3_cast(glm::quat(q.w, q.x, q.y, q.z));
		const glm::vec3 eye = back * (glm::vec3{pose[view].position.x, pose[view].position.y, pose[view].position.z} - moved.shift);
		const auto row = [&](int i) { return glm::vec4(to_world[i], -glm::dot(to_world[i], eye)); };
		const float l = std::tan(fov[view].angleLeft), r = std::tan(fov[view].angleRight), u = std::tan(fov[view].angleUp), d = std::tan(fov[view].angleDown);
		const push_constants pc{
		        .row_x = row(0),
		        .row_y = row(1),
		        .row_z = row(2),
		        .proj = {2 / (r - l), -(r + l) / (r - l), 2 / (d - u), -(u + d) / (d - u)},
		};

		std::array<vk::ClearValue, 2> clear{};
		clear[1].depthStencil = vk::ClearDepthStencilValue{.depth = 0};
		const vk::Extent2D extent{uint32_t(size[view].width), uint32_t(size[view].height)};
		vk::RenderPassBeginInfo begin{
		        .renderPass = *renderpass,
		        .framebuffer = *framebuffers[image * view_count + view],
		        .renderArea = {.extent = output_extent},
		};
		begin.setClearValues(clear);

		command_buffer.setScissor(0, vk::Rect2D{.extent = extent});
		command_buffer.setViewport(0, vk::Viewport{.width = float(extent.width), .height = float(extent.height), .minDepth = 0, .maxDepth = 1});
		command_buffer.beginRenderPass(begin, vk::SubpassContents::eInline);
		command_buffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
		command_buffer.pushConstants<push_constants>(*layout, vk::ShaderStageFlagBits::eVertex, 0, pc);
		command_buffer.bindVertexBuffers(0, vk::Buffer(cells), vk::DeviceSize(0));
		if (cell_count)
			command_buffer.draw(4, cell_count, 0, 0);
		if (not marks.empty())
			command_buffer.draw(4, marks.size(), 0, max_cells);
		command_buffer.endRenderPass();
	}
}
