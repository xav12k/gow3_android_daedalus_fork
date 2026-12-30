#ifdef __ANDROID__
/* Independent backend smoke test: command submission and readback, no game graphics. */
/* The process has no libvulkan to link: the driver comes from gpu/shim/vk_driver_loader.cpp
 * (GOW3_VULKAN_DRIVER or the system loader) and every function from its vkGetInstanceProcAddr.
 * VK_NO_PROTOTYPES: the vkXxx names below are function pointers of this file. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "gpu/shim/vk_driver_loader.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "Vulkan: %s returned %d\n", #call, r); exit(1); } } while (0)

static PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers;
static PFN_vkAllocateMemory vkAllocateMemory;
static PFN_vkBeginCommandBuffer vkBeginCommandBuffer;
static PFN_vkBindBufferMemory vkBindBufferMemory;
static PFN_vkCmdFillBuffer vkCmdFillBuffer;
static PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier;
static PFN_vkCreateBuffer vkCreateBuffer;
static PFN_vkCreateCommandPool vkCreateCommandPool;
static PFN_vkCreateDevice vkCreateDevice;
static PFN_vkCreateInstance vkCreateInstance;
static PFN_vkDestroyBuffer vkDestroyBuffer;
static PFN_vkDestroyCommandPool vkDestroyCommandPool;
static PFN_vkDestroyDevice vkDestroyDevice;
static PFN_vkDestroyInstance vkDestroyInstance;
static PFN_vkEndCommandBuffer vkEndCommandBuffer;
static PFN_vkEnumeratePhysicalDevices vkEnumeratePhysicalDevices;
static PFN_vkFreeMemory vkFreeMemory;
static PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements;
static PFN_vkGetDeviceQueue vkGetDeviceQueue;
static PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
static PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties;
static PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties;
static PFN_vkMapMemory vkMapMemory;
static PFN_vkQueueSubmit vkQueueSubmit;
static PFN_vkQueueWaitIdle vkQueueWaitIdle;
static PFN_vkUnmapMemory vkUnmapMemory;
static PFN_vkGetInstanceProcAddr get_instance_proc_addr;
#define LOAD(instance, name) do { name = (PFN_##name)get_instance_proc_addr(instance, #name); \
    if (!name) { fprintf(stderr, "Vulkan: driver lacks %s\n", #name); exit(1); } } while (0)

/* gow3 Mali test build: what the graphics chip and its driver offer, at the start of the log. A feature the
 * renderer asks for (gpu/shadps4/video_core/renderer_vulkan/vk_instance.cpp) and the driver lacks is named, so
 * one log shows why a Mali phone draws wrong or stops. Memory: the phone's RAM and the driver's heaps. */
static PFN_vkGetPhysicalDeviceProperties2 report_properties2;
static PFN_vkGetPhysicalDeviceFeatures2 report_features2;
static PFN_vkEnumerateDeviceExtensionProperties report_extensions;

static long meminfo_kb(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return -1;
    char line[256]; long value = -1;
    const size_t n = strlen(key);
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, key, n) && line[n] == ':') { value = strtol(line + n + 1, NULL, 10); break; }
    fclose(f);
    return value;
}

static void gpu_report(VkInstance instance, VkPhysicalDevice physical, const VkPhysicalDeviceProperties *properties,
                       const VkPhysicalDeviceMemoryProperties *memory) {
    report_properties2 = (PFN_vkGetPhysicalDeviceProperties2)get_instance_proc_addr(instance, "vkGetPhysicalDeviceProperties2");
    report_features2 = (PFN_vkGetPhysicalDeviceFeatures2)get_instance_proc_addr(instance, "vkGetPhysicalDeviceFeatures2");
    report_extensions = (PFN_vkEnumerateDeviceExtensionProperties)get_instance_proc_addr(instance, "vkEnumerateDeviceExtensionProperties");
    printf("=== GPU report (Mali test build) ===\n");
    printf("GPU: %s (vendor 0x%04x, device 0x%08x)\n", properties->deviceName, properties->vendorID, properties->deviceID);
    VkPhysicalDeviceDriverProperties driver = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    if (report_properties2 && properties->apiVersion >= VK_API_VERSION_1_2) {
        VkPhysicalDeviceProperties2 p2 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext=&driver};
        report_properties2(physical, &p2);
    }
    printf("Driver: %s %s (id %u, version 0x%08x), Vulkan %u.%u.%u, file %s\n",
           driver.driverName[0] ? driver.driverName : "?", driver.driverInfo, (unsigned)driver.driverID,
           properties->driverVersion, VK_API_VERSION_MAJOR(properties->apiVersion),
           VK_API_VERSION_MINOR(properties->apiVersion), VK_API_VERSION_PATCH(properties->apiVersion),
           getenv("GOW3_VULKAN_DRIVER") ? getenv("GOW3_VULKAN_DRIVER") : "system");

    char missing[2048] = ""; size_t used = 0;
#define MISSING(cond, name) do { if (!(cond)) used += (size_t)snprintf(missing + used, used < sizeof(missing) ? sizeof(missing) - used : 0, "%s%s", used ? ", " : "", name); } while (0)
    VkPhysicalDeviceRobustness2FeaturesEXT robust = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    VkPhysicalDeviceVertexAttributeDivisorFeaturesKHR divisor = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_KHR, .pNext=&robust};
    VkPhysicalDeviceVulkan13Features v13 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext=&divisor};
    VkPhysicalDeviceVulkan12Features v12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                            .pNext=properties->apiVersion >= VK_API_VERSION_1_3 ? (void *)&v13 : (void *)&divisor};
    /* Structures of a newer Vulkan than the driver's are left out of the chain. */
    VkPhysicalDeviceFeatures2 f2 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                    .pNext=properties->apiVersion >= VK_API_VERSION_1_2 ? (void *)&v12 : (void *)&divisor};
    if (report_features2) report_features2(physical, &f2);
    const VkPhysicalDeviceFeatures *f = &f2.features;
    MISSING(properties->apiVersion >= VK_API_VERSION_1_3, "Vulkan 1.3");
    MISSING(f->sparseBinding && f->sparseResidencyBuffer, "sparse buffers (uses ordinary arenas: more memory)");
    MISSING(f->textureCompressionBC, "BC textures");
    MISSING(f->textureCompressionETC2, "ETC2 textures");
    MISSING(f->robustBufferAccess, "robustBufferAccess");
    MISSING(robust.robustBufferAccess2, "robustBufferAccess2");
    MISSING(robust.robustImageAccess2, "robustImageAccess2");
    MISSING(robust.nullDescriptor, "nullDescriptor");
    MISSING(v13.robustImageAccess, "robustImageAccess");
    MISSING(v13.dynamicRendering, "dynamicRendering");
    MISSING(v13.synchronization2, "synchronization2");
    MISSING(v12.timelineSemaphore, "timelineSemaphore");
    MISSING(v12.bufferDeviceAddress, "bufferDeviceAddress");
    MISSING(v12.shaderFloat16 && v12.shaderInt8, "shaderFloat16/Int8");
    MISSING(divisor.vertexAttributeInstanceRateDivisor, "vertexAttributeInstanceRateDivisor");
    MISSING(f->geometryShader, "geometryShader");
    MISSING(f->shaderInt64, "shaderInt64");
    MISSING(f->fragmentStoresAndAtomics, "fragmentStoresAndAtomics");
    MISSING(f->independentBlend, "independentBlend");
    MISSING(f->depthClamp, "depthClamp");
    MISSING(f->logicOp, "logicOp");
    uint32_t count = 0;
    VkExtensionProperties *extensions = NULL;
    if (report_extensions && report_extensions(physical, NULL, &count, NULL) == VK_SUCCESS && count) {
        extensions = calloc(count, sizeof(*extensions));
        if (extensions && report_extensions(physical, NULL, &count, extensions) != VK_SUCCESS) count = 0;
    }
    static const char *const wanted[] = {
        VK_EXT_ROBUSTNESS_2_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
        "VK_ANDROID_external_memory_android_hardware_buffer", VK_EXT_MEMORY_BUDGET_EXTENSION_NAME,
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME,
        VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME,
        VK_KHR_MAINTENANCE_5_EXTENSION_NAME, VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME,
        VK_EXT_PRIMITIVE_TOPOLOGY_LIST_RESTART_EXTENSION_NAME, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME,
    };
    for (size_t w = 0; w < sizeof(wanted) / sizeof(wanted[0]); ++w) {
        int found = 0;
        for (uint32_t e = 0; e < count && !found; ++e) found = !strcmp(extensions[e].extensionName, wanted[w]);
        MISSING(found, wanted[w]);
    }
    free(extensions);
#undef MISSING
    printf("Missing Vulkan features: %s\n", used ? missing : "none of those checked");
    long total = meminfo_kb("MemTotal"), available = meminfo_kb("MemAvailable"), swap = meminfo_kb("SwapFree");
    printf("Memory: phone %ld MB, free now %ld MB, swap free %ld MB\n", total / 1024, available / 1024, swap / 1024);
    for (uint32_t h = 0; h < memory->memoryHeapCount; ++h)
        printf("Memory: Vulkan heap %u: %llu MB%s\n", h, (unsigned long long)(memory->memoryHeaps[h].size >> 20),
               (memory->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " (device local)" : "");
    printf("Limits: max buffer range %u MB, max image 2D %u, max memory allocations %u\n",
           properties->limits.maxStorageBufferRange >> 20, properties->limits.maxImageDimension2D,
           properties->limits.maxMemoryAllocationCount);
    printf("Limits: max compute groups %ux%ux%u, max group size %ux%ux%u (%u threads), shared memory %u KB\n",
           properties->limits.maxComputeWorkGroupCount[0], properties->limits.maxComputeWorkGroupCount[1],
           properties->limits.maxComputeWorkGroupCount[2], properties->limits.maxComputeWorkGroupSize[0],
           properties->limits.maxComputeWorkGroupSize[1], properties->limits.maxComputeWorkGroupSize[2],
           properties->limits.maxComputeWorkGroupInvocations, properties->limits.maxComputeSharedMemorySize / 1024);
    printf("===================================\n");
    fflush(stdout);
}

int vulkan_smoke(void) {
    get_instance_proc_addr = (PFN_vkGetInstanceProcAddr)gow3_vk_get_instance_proc_addr();
    if (!get_instance_proc_addr) { fprintf(stderr, "Vulkan: no driver\n"); return 1; }
    LOAD(NULL, vkCreateInstance);
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName="Bloodborne native probe", .apiVersion=VK_API_VERSION_1_1};
    VkInstanceCreateInfo ici = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    VkInstance instance; CHECK(vkCreateInstance(&ici, NULL, &instance));
    LOAD(instance, vkAllocateCommandBuffers);
    LOAD(instance, vkAllocateMemory);
    LOAD(instance, vkBeginCommandBuffer);
    LOAD(instance, vkBindBufferMemory);
    LOAD(instance, vkCmdFillBuffer);
    LOAD(instance, vkCmdPipelineBarrier);
    LOAD(instance, vkCreateBuffer);
    LOAD(instance, vkCreateCommandPool);
    LOAD(instance, vkCreateDevice);
    LOAD(instance, vkDestroyBuffer);
    LOAD(instance, vkDestroyCommandPool);
    LOAD(instance, vkDestroyDevice);
    LOAD(instance, vkDestroyInstance);
    LOAD(instance, vkEndCommandBuffer);
    LOAD(instance, vkEnumeratePhysicalDevices);
    LOAD(instance, vkFreeMemory);
    LOAD(instance, vkGetBufferMemoryRequirements);
    LOAD(instance, vkGetDeviceQueue);
    LOAD(instance, vkGetPhysicalDeviceMemoryProperties);
    LOAD(instance, vkGetPhysicalDeviceProperties);
    LOAD(instance, vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD(instance, vkMapMemory);
    LOAD(instance, vkQueueSubmit);
    LOAD(instance, vkQueueWaitIdle);
    LOAD(instance, vkUnmapMemory);
    uint32_t count = 0; CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (!count) { fprintf(stderr, "Vulkan: no physical devices\n"); vkDestroyInstance(instance, NULL); return 1; }
    VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
    if (!devices) exit(1);
    CHECK(vkEnumeratePhysicalDevices(instance, &count, devices));
    VkPhysicalDevice physical = devices[0]; free(devices);
    VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(physical, &properties);
    { VkPhysicalDeviceMemoryProperties heaps; vkGetPhysicalDeviceMemoryProperties(physical, &heaps);
      gpu_report(instance, physical, &properties, &heaps); }
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, NULL);
    VkQueueFamilyProperties *families = calloc(nq, sizeof(*families));
    if (!families) exit(1);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, families);
    uint32_t family = 0;
    while (family < nq && !(families[family].queueCount && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))) ++family;
    free(families);
    if (family == nq) { fprintf(stderr, "Vulkan: no graphics queue\n"); vkDestroyInstance(instance, NULL); return 1; }
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority};
    VkDeviceCreateInfo dci = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount=1, .pQueueCreateInfos=&qci};
    VkDevice device; CHECK(vkCreateDevice(physical, &dci, NULL, &device));
    VkQueue queue; vkGetDeviceQueue(device, family, 0, &queue);
    VkBufferCreateInfo bci = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=4096, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer buffer; CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
    VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    uint32_t type = 0, wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (type < memory.memoryTypeCount && !((requirements.memoryTypeBits & (1u << type)) && (memory.memoryTypes[type].propertyFlags & wanted) == wanted)) ++type;
    if (type == memory.memoryTypeCount) { fprintf(stderr, "Vulkan: no coherent host memory\n"); exit(1); }
    VkMemoryAllocateInfo mai = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize=requirements.size, .memoryTypeIndex=type};
    VkDeviceMemory allocation; CHECK(vkAllocateMemory(device, &mai, NULL, &allocation));
    CHECK(vkBindBufferMemory(device, buffer, allocation, 0));
    VkCommandPoolCreateInfo pci = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandPool pool; CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=pool, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1};
    VkCommandBuffer command; CHECK(vkAllocateCommandBuffers(device, &cai, &command));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdFillBuffer(command, buffer, 0, 4096, 0xb100db0e);
    VkMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE)); CHECK(vkQueueWaitIdle(queue));
    uint32_t *pixels; CHECK(vkMapMemory(device, allocation, 0, 4096, 0, (void **)&pixels));
    int ok = 1; for (int i=0; i<1024; ++i) if (pixels[i] != 0xb100db0e) ok = 0;
    vkUnmapMemory(device, allocation);
    printf("Vulkan: %s; command submission + 4096-byte readback %s\n", properties.deviceName, ok ? "PASS" : "FAIL");
    vkDestroyCommandPool(device, pool, NULL); vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, allocation, NULL); vkDestroyDevice(device, NULL); vkDestroyInstance(instance, NULL);
    return ok ? 0 : 1;
}

#else
/* Independent backend smoke test: command submission and readback, no game graphics. */
#include <vulkan/vulkan.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "Vulkan: %s returned %d\n", #call, r); exit(1); } } while (0)

int vulkan_smoke(void) {
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName="God of War III native probe", .apiVersion=VK_API_VERSION_1_0};
    VkInstanceCreateInfo ici = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    VkInstance instance; CHECK(vkCreateInstance(&ici, NULL, &instance));
    uint32_t count = 0; CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (!count) { fprintf(stderr, "Vulkan: no physical devices\n"); vkDestroyInstance(instance, NULL); return 1; }
    VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
    if (!devices) exit(1);
    CHECK(vkEnumeratePhysicalDevices(instance, &count, devices));
    VkPhysicalDevice physical = devices[0]; free(devices);
    VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(physical, &properties);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, NULL);
    VkQueueFamilyProperties *families = calloc(nq, sizeof(*families));
    if (!families) exit(1);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &nq, families);
    uint32_t family = 0;
    while (family < nq && !(families[family].queueCount && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))) ++family;
    free(families);
    if (family == nq) { fprintf(stderr, "Vulkan: no graphics queue\n"); vkDestroyInstance(instance, NULL); return 1; }
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority};
    VkDeviceCreateInfo dci = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount=1, .pQueueCreateInfos=&qci};
    VkDevice device; CHECK(vkCreateDevice(physical, &dci, NULL, &device));
    VkQueue queue; vkGetDeviceQueue(device, family, 0, &queue);
    VkBufferCreateInfo bci = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=4096, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer buffer; CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
    VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    uint32_t type = 0, wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (type < memory.memoryTypeCount && !((requirements.memoryTypeBits & (1u << type)) && (memory.memoryTypes[type].propertyFlags & wanted) == wanted)) ++type;
    if (type == memory.memoryTypeCount) { fprintf(stderr, "Vulkan: no coherent host memory\n"); exit(1); }
    VkMemoryAllocateInfo mai = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize=requirements.size, .memoryTypeIndex=type};
    VkDeviceMemory allocation; CHECK(vkAllocateMemory(device, &mai, NULL, &allocation));
    CHECK(vkBindBufferMemory(device, buffer, allocation, 0));
    VkCommandPoolCreateInfo pci = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandPool pool; CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=pool, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1};
    VkCommandBuffer command; CHECK(vkAllocateCommandBuffers(device, &cai, &command));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdFillBuffer(command, buffer, 0, 4096, 0xb100db0e);
    VkMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE)); CHECK(vkQueueWaitIdle(queue));
    uint32_t *pixels; CHECK(vkMapMemory(device, allocation, 0, 4096, 0, (void **)&pixels));
    int ok = 1; for (int i=0; i<1024; ++i) if (pixels[i] != 0xb100db0e) ok = 0;
    vkUnmapMemory(device, allocation);
    printf("Vulkan: %s; command submission + 4096-byte readback %s\n", properties.deviceName, ok ? "PASS" : "FAIL");
    vkDestroyCommandPool(device, pool, NULL); vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, allocation, NULL); vkDestroyDevice(device, NULL); vkDestroyInstance(instance, NULL);
    return ok ? 0 : 1;
}

#endif
