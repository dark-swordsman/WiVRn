// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for a game, for run_all.py: shows one fixed picture for each eye through OpenXR, as VRChat does without its distances.
// Usage: still_game FOLDER      It has 0.raw and 1.raw (RGBA, 8 bits, sRGB) and views.txt: width height, then for each eye position, orientation, field of view
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#define XR(x) if (XrResult r = x; XR_FAILED(r)) { std::cerr << #x << ": " << r << std::endl; return 1; }
#define VK(x) if (VkResult r = x; r != VK_SUCCESS) { std::cerr << #x << ": " << r << std::endl; return 1; }

int main(int argc, char ** argv)
{
	const std::string dir = argv[1];
	uint32_t w, h;
	XrPosef pose[2];
	XrFovf fov[2];
	std::ifstream f(dir + "/views.txt");
	f >> w >> h;
	for (int i = 0; i < 2; ++i)
	{
		auto & [q, p] = pose[i];
		f >> p.x >> p.y >> p.z >> q.x >> q.y >> q.z >> q.w >> fov[i].angleLeft >> fov[i].angleRight >> fov[i].angleUp >> fov[i].angleDown;
	}
	if (not f)
		return 2;

	const char * ext = XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME;
	XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
	strcpy(ici.applicationInfo.applicationName, "still game");
	ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
	ici.enabledExtensionCount = 1;
	ici.enabledExtensionNames = &ext;
	XrInstance xr;
	XR(xrCreateInstance(&ici, &xr));
	XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
	XrSystemId system;
	XR(xrGetSystem(xr, &sgi, &system));
#define GET(name) PFN_##name name; XR(xrGetInstanceProcAddr(xr, #name, (PFN_xrVoidFunction *)&name))
	GET(xrGetVulkanGraphicsRequirements2KHR);
	GET(xrCreateVulkanInstanceKHR);
	GET(xrGetVulkanGraphicsDevice2KHR);
	GET(xrCreateVulkanDeviceKHR);
	XrGraphicsRequirementsVulkanKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
	XR(xrGetVulkanGraphicsRequirements2KHR(xr, system, &req));

	VkResult vr;
	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "still game", 0, nullptr, 0, VK_API_VERSION_1_2};
	VkInstanceCreateInfo vici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app};
	XrVulkanInstanceCreateInfoKHR xvi{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR, nullptr, system, 0, vkGetInstanceProcAddr, &vici};
	VkInstance vk;
	XR(xrCreateVulkanInstanceKHR(xr, &xvi, &vk, &vr));
	VkPhysicalDevice phys;
	XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR, nullptr, system, vk};
	XR(xrGetVulkanGraphicsDevice2KHR(xr, &gi, &phys));
	const float one = 1;
	VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one};
	VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci};
	XrVulkanDeviceCreateInfoKHR xvd{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR, nullptr, system, 0, vkGetInstanceProcAddr, phys, &dci};
	VkDevice dev;
	XR(xrCreateVulkanDeviceKHR(xr, &xvd, &dev, &vr));
	VkQueue queue;
	vkGetDeviceQueue(dev, 0, 0, &queue);

	XrGraphicsBindingVulkan2KHR bind{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR, nullptr, vk, phys, dev, 0, 0};
	XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO, &bind, 0, system};
	XrSession session;
	XR(xrCreateSession(xr, &sci, &session));
	XrReferenceSpaceCreateInfo rsi{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_STAGE, {{0, 0, 0, 1}, {0, 0, 0}}};
	XrSpace stage;
	XR(xrCreateReferenceSpace(session, &rsi, &stage));

	// both pictures in one buffer
	const VkDeviceSize size = VkDeviceSize(w) * h * 4;
	VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, 2 * size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
	VkBuffer buffer;
	VK(vkCreateBuffer(dev, &bci, nullptr, &buffer));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, buffer, &mr);
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(phys, &mp);
	uint32_t type = 0;
	const auto want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	while (not(mr.memoryTypeBits >> type & 1) or (mp.memoryTypes[type].propertyFlags & want) != want)
		++type;
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size, type};
	VkDeviceMemory memory;
	VK(vkAllocateMemory(dev, &mai, nullptr, &memory));
	VK(vkBindBufferMemory(dev, buffer, memory, 0));
	char * data;
	VK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, (void **)&data));
	for (int i = 0; i < 2; ++i)
		if (not std::ifstream(dir + "/" + std::to_string(i) + ".raw", std::ios::binary).read(data + i * size, size))
			return 2;
	VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	VkCommandPool pool;
	VK(vkCreateCommandPool(dev, &cpi, nullptr, &pool));
	VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	VkCommandBuffer cmd;
	VK(vkAllocateCommandBuffers(dev, &cai, &cmd));

	XrSwapchainCreateInfo swi{XR_TYPE_SWAPCHAIN_CREATE_INFO, nullptr, 0, XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT, VK_FORMAT_R8G8B8A8_SRGB, 1, w, h, 1, 2, 1};
	XrSwapchain chain;
	XR(xrCreateSwapchain(session, &swi, &chain));
	uint32_t count = 0;
	XR(xrEnumerateSwapchainImages(chain, 0, &count, nullptr));
	std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
	XR(xrEnumerateSwapchainImages(chain, count, &count, (XrSwapchainImageBaseHeader *)images.data()));

	for (bool running = false;;)
	{
		XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
		while (xrPollEvent(xr, &event) == XR_SUCCESS)
		{
			if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
			{
				auto state = ((XrEventDataSessionStateChanged &)event).state;
				std::cout << "state " << state << std::endl;
				if (state == XR_SESSION_STATE_READY)
				{
					XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
					XR(xrBeginSession(session, &b));
					running = true;
				}
				else if (state >= XR_SESSION_STATE_STOPPING)
					return 0;
			}
			event = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		if (not running)
		{
			struct timespec t{0, 20'000'000};
			nanosleep(&t, nullptr);
			continue;
		}
		XrFrameState state{XR_TYPE_FRAME_STATE};
		XR(xrWaitFrame(session, nullptr, &state));
		XR(xrBeginFrame(session, nullptr));
		uint32_t index;
		XR(xrAcquireSwapchainImage(chain, nullptr, &index));
		XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
		XR(xrWaitSwapchainImage(chain, &wait));
		VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		VK(vkBeginCommandBuffer(cmd, &begin));
		VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, images[index].image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2}};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2}, {}, {w, h, 1}};
		vkCmdCopyBufferToImage(cmd, buffer, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		barrier.oldLayout = barrier.newLayout;
		barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		barrier.srcAccessMask = barrier.dstAccessMask;
		barrier.dstAccessMask = 0;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		VK(vkEndCommandBuffer(cmd));
		VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd};
		VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
		VK(vkQueueWaitIdle(queue));
		XR(xrReleaseSwapchainImage(chain, nullptr));
		XrCompositionLayerProjectionView views[2];
		for (uint32_t i = 0; i < 2; ++i)
			views[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, pose[i], fov[i], {chain, {{0, 0}, {int(w), int(h)}}, i}};
		XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, 0, stage, 2, views};
		const XrCompositionLayerBaseHeader * layers[]{(XrCompositionLayerBaseHeader *)&layer};
		XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, state.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, layers};
		XR(xrEndFrame(session, &end));
	}
}
