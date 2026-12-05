// slp_qprio.h - v7.35: create our Vulkan device with a HIGH global-priority queue where the driver allows it.
//
// Why: on the Frame our GPU jobs (Pyrowave's decode, the HEVC full colour rebuild) queue behind vrcompositor and the
// game. The v7.35 timing split measured 0.73-0.91 ms per full colour frame just waiting for the GPU to start a
// 0.4 ms job. Since Linux 6.13 the msm driver supports preemption on Adreno 7xx (the Frame's A750): a submission on a
// higher-priority ring makes the GPU switch to it, so a high-priority queue should start our work sooner.
//
// Requested through VK_KHR_global_priority / VK_EXT_global_priority (core in Vulkan 1.4). If the driver refuses
// (VK_ERROR_NOT_PERMITTED) the device is created with the normal priority, as before. ~/.local/lib/slp/QUEUE_MEDIUM
// (an empty file) turns it off. *used tells the caller what it got, for the log.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

template <typename Has>
static VkResult slp_create_device_prio(VkPhysicalDevice gpu, uint32_t api_version, Has has, VkDeviceCreateInfo &dci,
                                       VkDeviceQueueCreateInfo &qci, std::vector<const char *> &exts,
                                       VkDeviceQueueGlobalPriorityCreateInfo &gp, VkDevice *out, std::string *used)
{
	char path[512];
	const char *home = getenv("HOME");
	snprintf(path, sizeof(path), "%s/.local/lib/slp/QUEUE_MEDIUM", home ? home : "/home/steamos");
	const bool off = access(path, F_OK) == 0;
	const char *ext = api_version >= VK_API_VERSION_1_4 ? "" :
	                  has("VK_KHR_global_priority") ? "VK_KHR_global_priority" :
	                  has("VK_EXT_global_priority") ? "VK_EXT_global_priority" : nullptr;
	if (!off && ext) {
		gp = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO};
		gp.pNext = qci.pNext;
		gp.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH;
		qci.pNext = &gp;
		if (*ext) exts.push_back(ext);
		dci.pQueueCreateInfos = &qci;
		dci.enabledExtensionCount = uint32_t(exts.size());
		dci.ppEnabledExtensionNames = exts.data();
		VkResult r = vkCreateDevice(gpu, &dci, nullptr, out);
		if (r == VK_SUCCESS) {
			*used = "queue priority HIGH";
			return r;
		}
		// refused (normally VK_ERROR_NOT_PERMITTED): undo and create it as before
		qci.pNext = gp.pNext;
		if (*ext) exts.pop_back();
		*used = std::string("queue priority normal (HIGH refused: ") + std::to_string(int(r)) + ")";
	} else {
		*used = off ? "queue priority normal (QUEUE_MEDIUM)" : "queue priority normal (driver has no global priority)";
	}
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = uint32_t(exts.size());
	dci.ppEnabledExtensionNames = exts.data();
	return vkCreateDevice(gpu, &dci, nullptr, out);
}
