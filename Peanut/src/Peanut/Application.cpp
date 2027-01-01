#include "Application.h"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace
{

constexpr uint32_t kVulkanApiVersion = VK_API_VERSION_1_3;
constexpr uint32_t kFrameCount = 2;
constexpr uint32_t kTextureCount = 1000;
constexpr uint64_t kAcquireTimeoutNs = 50'000'000;

constexpr uint32_t kVertexShader[] =
#include "CompositeVert.h"
    ;
constexpr uint32_t kFragmentShader[] =
#include "CompositeFrag.h"
    ;

using FreeQueue = std::vector<std::function<void()>>;

struct Draw
{
    VkDescriptorSet texture;
    float x, y, width, height;
    bool flipY;
};

struct Frame
{
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    FreeQueue retire;
};

struct Backbuffer
{
    VkImage image = VK_NULL_HANDLE; // Owned by the swapchain.
    VkImageView view = VK_NULL_HANDLE;
    VkSemaphore ready = VK_NULL_HANDLE; // Reusable after reacquiring this image.
};

struct Swapchain
{
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkExtent2D extent = {};
    std::vector<Backbuffer> buffers;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

Peanut::Application* g_Application = nullptr;
VkInstance g_Instance = VK_NULL_HANDLE;
VkSurfaceKHR g_Surface = VK_NULL_HANDLE;
VkPhysicalDevice g_PhysicalDevice = VK_NULL_HANDLE;
VkDevice g_Device = VK_NULL_HANDLE;
uint32_t g_QueueFamily = UINT32_MAX;
VkQueue g_Queue = VK_NULL_HANDLE;
#if defined(PN_DEBUG) || defined(_DEBUG)
VkDebugUtilsMessengerEXT g_DebugMessenger = VK_NULL_HANDLE;
#endif
VkDescriptorPool g_DescriptorPool = VK_NULL_HANDLE;
VkDescriptorSetLayout g_TextureLayout = VK_NULL_HANDLE;
VkSampler g_LinearSampler = VK_NULL_HANDLE;
VkSampler g_NearestSampler = VK_NULL_HANDLE;
VkPipelineLayout g_PipelineLayout = VK_NULL_HANDLE;
VkCommandPool g_ImmediatePool = VK_NULL_HANDLE;
std::array<Frame, kFrameCount> g_Frames;
uint32_t g_FrameIndex = 0;
Swapchain g_Swapchain;
bool g_Rebuild = false;
std::vector<Draw> g_Draws;
bool g_Recording = false;
FreeQueue g_PendingFree;

void ReportVkError(VkResult result, const char* action) noexcept
{
    std::fprintf(stderr, "[vulkan] %s: VkResult = %d\n", action, result);
}

void WaitForQueueBeforeCleanup() noexcept
{
    // Peanut creates only one queue. Without a successful wait or device loss,
    // we cannot destroy resources that may still be in flight.
    const auto result = vkQueueWaitIdle(g_Queue);
    if (result != VK_SUCCESS)
    {
        ReportVkError(result, "waiting for queue idle before cleanup");
        if (result != VK_ERROR_DEVICE_LOST)
            std::abort();
    }
}

void Drain(FreeQueue& queue) noexcept
{
    FreeQueue ready;
    ready.swap(queue);
    for (auto& release : ready)
    {
        try
        {
            release();
        }
        catch (...)
        {
            std::fputs("Peanut: deferred resource cleanup threw an exception.\n", stderr);
        }
    }
}

void DrainAfterIdle() noexcept
{
    for (auto& frame : g_Frames)
        Drain(frame.retire);
    while (!g_PendingFree.empty())
        Drain(g_PendingFree);
}

template <typename T, typename Query> std::vector<T> Enumerate(Query query)
{
    uint32_t count = 0;
    std::vector<T> values;
    VkResult result;
    do
    {
        check_vk_result(query(&count, nullptr));
        values.resize(count);
        if (!count)
            break;
        result = query(&count, values.data());
        if (result != VK_INCOMPLETE)
        {
            check_vk_result(result);
            values.resize(count);
            break;
        }
    } while (true);
    return values;
}

#if defined(PN_DEBUG) || defined(_DEBUG)
VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                            const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
    std::fprintf(stderr, "[vulkan] %s\n", data->pMessage);
    return VK_FALSE;
}
#endif

void CreateInstance(const char** extensions, uint32_t extensionCount)
{
    VkApplicationInfo app = {};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = kVulkanApiVersion;
    VkInstanceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = extensionCount;
    info.ppEnabledExtensionNames = extensions;
#if defined(PN_DEBUG) || defined(_DEBUG)
    const char* layers[] = {"VK_LAYER_KHRONOS_validation"};
    info.enabledLayerCount = 1;
    info.ppEnabledLayerNames = layers;
    std::vector<const char*> debugExtensions(extensions, extensions + extensionCount);
    debugExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    info.enabledExtensionCount = static_cast<uint32_t>(debugExtensions.size());
    info.ppEnabledExtensionNames = debugExtensions.data();

    VkDebugUtilsMessengerCreateInfoEXT debug = {};
    debug.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    debug.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug.pfnUserCallback = DebugMessage;
    info.pNext = &debug;
#endif
    check_vk_result(vkCreateInstance(&info, nullptr, &g_Instance));
#if defined(PN_DEBUG) || defined(_DEBUG)
    auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(g_Instance, "vkCreateDebugUtilsMessengerEXT"));
    if (!create)
        throw std::runtime_error("Peanut: Vulkan debug messenger entry point is missing.");
    check_vk_result(create(g_Instance, &debug, nullptr, &g_DebugMessenger));
#endif
}

void CreateDevice()
{
    const auto devices = Enumerate<VkPhysicalDevice>([](uint32_t* count, VkPhysicalDevice* data)
                                                     { return vkEnumeratePhysicalDevices(g_Instance, count, data); });
    std::vector<const char*> enabledExtensions;
    for (VkPhysicalDevice gpu : devices)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(gpu, &properties);
        if (properties.apiVersion < kVulkanApiVersion)
            continue;

        VkPhysicalDeviceVulkan13Features supported = {};
        supported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceFeatures2 features = {};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &supported;
        vkGetPhysicalDeviceFeatures2(gpu, &features);
        if (!supported.synchronization2 || !supported.dynamicRendering)
            continue;

        const auto extensions = Enumerate<VkExtensionProperties>(
            [&](uint32_t* count, VkExtensionProperties* data)
            { return vkEnumerateDeviceExtensionProperties(gpu, nullptr, count, data); });
        const auto hasExtension = [&](const char* name)
        {
            return std::any_of(extensions.begin(), extensions.end(),
                               [&](const auto& ext) { return std::strcmp(ext.extensionName, name) == 0; });
        };
        if (!hasExtension(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            continue;

        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
        std::vector<VkQueueFamilyProperties> queues(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, queues.data());
        uint32_t family = 0;
        for (; family < count; ++family)
        {
            if (!(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                continue;
            VkBool32 present = VK_FALSE;
            check_vk_result(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, g_Surface, &present));
            if (present)
                break;
        }
        if (family == count)
            continue;

        g_PhysicalDevice = gpu;
        g_QueueFamily = family;
        enabledExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
#ifdef PN_PLATFORM_WINDOWS
        // Host uploads and presentation also work without Win32 exports.
        for (const char* name : {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"})
            if (hasExtension(name))
                enabledExtensions.push_back(name);
#endif
        if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
            break;
    }
    if (!g_PhysicalDevice)
        throw std::runtime_error("Peanut requires a Vulkan 1.3 graphics device with presentation support.");

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue = {};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = g_QueueFamily;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features features = {};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features.synchronization2 = VK_TRUE;
    features.dynamicRendering = VK_TRUE;
    VkDeviceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &features;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
    info.ppEnabledExtensionNames = enabledExtensions.data();
    check_vk_result(vkCreateDevice(g_PhysicalDevice, &info, nullptr, &g_Device));
    vkGetDeviceQueue(g_Device, g_QueueFamily, 0, &g_Queue);
}

void CreateTextureResources()
{
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kTextureCount};
    VkDescriptorPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool.maxSets = kTextureCount;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    check_vk_result(vkCreateDescriptorPool(g_Device, &pool, nullptr, &g_DescriptorPool));

    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                            VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout = {};
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    check_vk_result(vkCreateDescriptorSetLayout(g_Device, &layout, nullptr, &g_TextureLayout));

    VkSamplerCreateInfo sampler = {};
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check_vk_result(vkCreateSampler(g_Device, &sampler, nullptr, &g_LinearSampler));
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    check_vk_result(vkCreateSampler(g_Device, &sampler, nullptr, &g_NearestSampler));

    // Two vec4s: clip-space image rectangle and UV origin/scale.
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT, 0, 8 * sizeof(float)};
    VkPipelineLayoutCreateInfo pipeline = {};
    pipeline.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &g_TextureLayout;
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &push;
    check_vk_result(vkCreatePipelineLayout(g_Device, &pipeline, nullptr, &g_PipelineLayout));
}

void CreateFrames()
{
    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = g_QueueFamily;
    check_vk_result(vkCreateCommandPool(g_Device, &pool, nullptr, &g_ImmediatePool));

    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo semaphore = {};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkCommandBufferAllocateInfo alloc = {};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    for (auto& frame : g_Frames)
    {
        check_vk_result(vkCreateCommandPool(g_Device, &pool, nullptr, &frame.pool));
        alloc.commandPool = frame.pool;
        check_vk_result(vkAllocateCommandBuffers(g_Device, &alloc, &frame.command));
        check_vk_result(vkCreateFence(g_Device, &fence, nullptr, &frame.fence));
        check_vk_result(vkCreateSemaphore(g_Device, &semaphore, nullptr, &frame.acquired));
    }
}

VkPipeline CreatePipeline(VkFormat format)
{
    constexpr VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;
    VkPipelineVertexInputStateCreateInfo input = {};
    input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly = {};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo viewport = {};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster = {};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples = {};
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState color = {};
    color.blendEnable = VK_TRUE;
    color.srcColorBlendFactor = color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    color.dstColorBlendFactor = color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    color.colorBlendOp = color.alphaBlendOp = VK_BLEND_OP_ADD;
    color.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend = {};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &color;
    VkPipelineRenderingCreateInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;

    // Destroy both temporary modules even on partial initialization failure.
    struct Modules
    {
        VkShaderModule stages[2] = {};
        ~Modules()
        {
            for (auto module : stages)
                vkDestroyShaderModule(g_Device, module, nullptr);
        }
    } modules;
    const uint32_t* const code[] = {kVertexShader, kFragmentShader};
    constexpr size_t sizes[] = {sizeof(kVertexShader), sizeof(kFragmentShader)};
    constexpr VkShaderStageFlagBits stageFlags[] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
    VkPipelineShaderStageCreateInfo stages[2] = {};
    for (size_t i = 0; i < 2; ++i)
    {
        VkShaderModuleCreateInfo module = {};
        module.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        module.codeSize = sizes[i];
        module.pCode = code[i];
        check_vk_result(vkCreateShaderModule(g_Device, &module, nullptr, &modules.stages[i]));
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = stageFlags[i];
        stages[i].module = modules.stages[i];
        stages[i].pName = "main";
    }

    VkGraphicsPipelineCreateInfo pipeline = {};
    pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline.pNext = &rendering;
    pipeline.stageCount = 2;
    pipeline.pStages = stages;
    pipeline.pVertexInputState = &input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &viewport;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &samples;
    pipeline.pColorBlendState = &blend;
    pipeline.pDynamicState = &dynamic;
    pipeline.layout = g_PipelineLayout;
    VkPipeline result = VK_NULL_HANDLE;
    const auto status = vkCreateGraphicsPipelines(g_Device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &result);
    if (status != VK_SUCCESS)
    {
        vkDestroyPipeline(g_Device, result, nullptr);
        check_vk_result(status);
    }
    return result;
}

void DestroySwapchain(Swapchain& chain) noexcept
{
    for (const Backbuffer& buffer : chain.buffers)
    {
        vkDestroySemaphore(g_Device, buffer.ready, nullptr);
        vkDestroyImageView(g_Device, buffer.view, nullptr);
    }
    vkDestroyPipeline(g_Device, chain.pipeline, nullptr);
    vkDestroySwapchainKHR(g_Device, chain.handle, nullptr);
    chain = {};
}

VkSurfaceFormatKHR SelectSurfaceFormat()
{
    const auto formats = Enumerate<VkSurfaceFormatKHR>(
        [](uint32_t* count, VkSurfaceFormatKHR* data)
        { return vkGetPhysicalDeviceSurfaceFormatsKHR(g_PhysicalDevice, g_Surface, count, data); });
    // The client supplies display-encoded pixels, so prefer UNORM as the old compositor did.
    constexpr VkFormat preferred[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8_UNORM,
                                      VK_FORMAT_R8G8B8_UNORM};
    const auto blendable = [](VkFormat format)
    {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, format, &properties);
        return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) != 0;
    };
    for (VkFormat format : preferred)
        for (const auto& offered : formats)
            if (offered.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                (offered.format == format || offered.format == VK_FORMAT_UNDEFINED) && blendable(format))
                return {format, offered.colorSpace};
    for (const auto& offered : formats)
        if (offered.format != VK_FORMAT_UNDEFINED && blendable(offered.format))
            return offered;
    throw std::runtime_error("Peanut: no blendable Vulkan surface format.");
}

bool RebuildSwapchain(uint32_t width, uint32_t height)
{
    VkSurfaceCapabilitiesKHR caps = {};
    check_vk_result(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_PhysicalDevice, g_Surface, &caps));
    const VkExtent2D extent =
        caps.currentExtent.width != UINT32_MAX
            ? caps.currentExtent
            : VkExtent2D{std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width),
                         std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height)};
    if (!extent.width || !extent.height)
        return false;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        throw std::runtime_error("Peanut: surface cannot be used as a color attachment.");

    check_vk_result(vkDeviceWaitIdle(g_Device));
    DrainAfterIdle();

    const auto format = SelectSurfaceFormat();
    uint32_t count = std::max(caps.minImageCount, kFrameCount);
    if (caps.maxImageCount)
        count = std::min(count, caps.maxImageCount);
    constexpr VkCompositeAlphaFlagBitsKHR alphaModes[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
    const auto alpha = std::find_if(std::begin(alphaModes), std::end(alphaModes),
                                    [&](auto mode) { return caps.supportedCompositeAlpha & mode; });
    if (alpha == std::end(alphaModes))
        throw std::runtime_error("Peanut: no Vulkan surface alpha mode.");
    VkSwapchainCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = g_Surface;
    info.minImageCount = count;
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = *alpha;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    info.oldSwapchain = g_Swapchain.handle;

    Swapchain next;
    next.extent = extent;
    try
    {
        const auto result = vkCreateSwapchainKHR(g_Device, &info, nullptr, &next.handle);
        // Attempting creation retires oldSwapchain even if creation fails.
        DestroySwapchain(g_Swapchain);
        if (result == VK_ERROR_OUT_OF_DATE_KHR)
            return false;
        check_vk_result(result);
        next.pipeline = CreatePipeline(format.format);

        const auto images =
            Enumerate<VkImage>([&](uint32_t* imageCount, VkImage* data)
                               { return vkGetSwapchainImagesKHR(g_Device, next.handle, imageCount, data); });
        next.buffers.resize(images.size());
        for (size_t i = 0; i < images.size(); ++i)
        {
            auto& buffer = next.buffers[i];
            buffer.image = images[i];
            VkImageViewCreateInfo view = {};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = buffer.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format.format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            check_vk_result(vkCreateImageView(g_Device, &view, nullptr, &buffer.view));
            VkSemaphoreCreateInfo semaphore = {};
            semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            check_vk_result(vkCreateSemaphore(g_Device, &semaphore, nullptr, &buffer.ready));
        }
    }
    catch (...)
    {
        DestroySwapchain(next);
        throw;
    }
    g_Swapchain = std::move(next);
    g_Rebuild = false;
    return true;
}

void Begin(VkCommandBuffer cmd)
{
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check_vk_result(vkBeginCommandBuffer(cmd, &begin));
}

void Submit(VkCommandBuffer cmd, VkFence fence, const VkSemaphoreSubmitInfo* wait = nullptr,
            const VkSemaphoreSubmitInfo* signal = nullptr)
{
    VkCommandBufferSubmitInfo command = {};
    command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command.commandBuffer = cmd;
    VkSubmitInfo2 submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = wait ? 1 : 0;
    submit.pWaitSemaphoreInfos = wait;
    submit.commandBufferInfoCount = cmd ? 1 : 0;
    submit.pCommandBufferInfos = cmd ? &command : nullptr;
    submit.signalSemaphoreInfoCount = signal ? 1 : 0;
    submit.pSignalSemaphoreInfos = signal;
    check_vk_result(vkQueueSubmit2(g_Queue, 1, &submit, fence));
}

void RecordComposite(VkCommandBuffer cmd, const Backbuffer& buffer)
{
    VkImageMemoryBarrier2 barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    // Chain the transition to the acquire semaphore wait before touching the swapchain image.
    barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = buffer.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency = {};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);

    VkRenderingAttachmentInfo color = {};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = buffer.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{0.05f, 0.06f, 0.08f, 1.0f}};
    VkRenderingInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea.extent = g_Swapchain.extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &rendering);

    if (!g_Draws.empty())
    {
        const float width = static_cast<float>(g_Swapchain.extent.width);
        const float height = static_cast<float>(g_Swapchain.extent.height);
        const VkViewport viewport = {0.0f, 0.0f, width, height, 0.0f, 1.0f};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_Swapchain.pipeline);
        for (const Draw& draw : g_Draws)
        {
            const float transform[] = {2 * (draw.x / width) - 1,
                                       2 * (draw.y / height) - 1,
                                       2 * (draw.width / width),
                                       2 * (draw.height / height),
                                       0.0f,
                                       draw.flipY ? 1.0f : 0.0f,
                                       1.0f,
                                       draw.flipY ? -1.0f : 1.0f};
            vkCmdPushConstants(cmd, g_PipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(transform), transform);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_PipelineLayout, 0, 1, &draw.texture, 0,
                                    nullptr);
            vkCmdDraw(cmd, 4, 1, 0, 0);
        }
    }
    vkCmdEndRendering(cmd);

    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = VK_ACCESS_2_NONE;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

bool RenderFrame()
{
    auto& frame = g_Frames[g_FrameIndex];
    check_vk_result(vkWaitForFences(g_Device, 1, &frame.fence, VK_TRUE, UINT64_MAX));
    Drain(frame.retire);
    check_vk_result(vkResetCommandPool(g_Device, frame.pool, 0));

    uint32_t index = 0;
    const auto acquire =
        vkAcquireNextImageKHR(g_Device, g_Swapchain.handle, kAcquireTimeoutNs, frame.acquired, VK_NULL_HANDLE, &index);
    if (acquire == VK_TIMEOUT || acquire == VK_NOT_READY)
        return false; // Return to the event loop if the surface has stopped making progress.
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR)
    {
        g_Rebuild = true;
        return false;
    }
    if (acquire == VK_SUBOPTIMAL_KHR)
        g_Rebuild = true; // Render/present this image to consume the acquire.
    else
        check_vk_result(acquire);

    const auto& buffer = g_Swapchain.buffers[index];
    VkSemaphoreSubmitInfo wait = {};
    wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = frame.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal = {};
    signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signal.semaphore = buffer.ready;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    try
    {
        Begin(frame.command);
        RecordComposite(frame.command, buffer);
        check_vk_result(vkEndCommandBuffer(frame.command));
        check_vk_result(vkResetFences(g_Device, 1, &frame.fence));
        Submit(frame.command, frame.fence, &wait, &signal);
    }
    catch (...)
    {
        // An acquired image can still have an outstanding WSI signal even when
        // recording/submission fails. Consume it before destroying the semaphore.
        g_Rebuild = true;
        wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        try
        {
            Submit(VK_NULL_HANDLE, VK_NULL_HANDLE, &wait);
            check_vk_result(vkQueueWaitIdle(g_Queue));
        }
        catch (...)
        {
            // Keep the original error (e.g. the device is already lost).
        }
        throw;
    }

    // This submission is later on the same queue than all prior texture use.
    frame.retire.swap(g_PendingFree);
    g_FrameIndex = (g_FrameIndex + 1) % kFrameCount;

    VkPresentInfoKHR present = {};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &buffer.ready;
    present.swapchainCount = 1;
    present.pSwapchains = &g_Swapchain.handle;
    present.pImageIndices = &index;
    const auto result = vkQueuePresentKHR(g_Queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
        g_Rebuild = true;
    else
        check_vk_result(result);
    return true;
}

void GlfwError(int code, const char* description)
{
    std::fprintf(stderr, "[glfw] Error %d: %s\n", code, description);
}

} // namespace

void check_vk_result(VkResult result)
{
    if (result != VK_SUCCESS)
    {
        ReportVkError(result, "operation failed");
        throw std::runtime_error("Vulkan operation failed (VkResult " + std::to_string(result) + ")");
    }
}

namespace Peanut
{

Application::Application(const ApplicationSpecification& specification) : m_Specification(specification)
{
    if (g_Application)
        throw std::logic_error("Peanut supports one Application at a time.");
    g_Application = this;
    s_IsRunning = true;
    try
    {
        Init();
    }
    catch (...)
    {
        Shutdown();
        throw;
    }
}

Application::~Application()
{
    Shutdown();
}

Application& Application::Get()
{
    if (!g_Application)
        throw std::logic_error("Peanut has no active Application.");
    return *g_Application;
}

void Application::Init()
{
    glfwSetErrorCallback(GlfwError);
    if (!glfwInit())
        throw std::runtime_error("Peanut: GLFW initialization failed.");
    m_GlfwInitialized = true;

    if (!m_Specification.Width || !m_Specification.Height ||
        m_Specification.Width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        m_Specification.Height > static_cast<uint32_t>(std::numeric_limits<int>::max()))
        throw std::invalid_argument("Peanut: invalid window dimensions.");
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    m_WindowHandle = glfwCreateWindow(static_cast<int>(m_Specification.Width), static_cast<int>(m_Specification.Height),
                                      m_Specification.Name.c_str(), nullptr, nullptr);
    if (!m_WindowHandle || !glfwVulkanSupported())
        throw std::runtime_error("Peanut: cannot create a GLFW Vulkan window.");
    uint32_t count = 0;
    const char** extensions = glfwGetRequiredInstanceExtensions(&count);
    if (!extensions || !count)
        throw std::runtime_error("Peanut: GLFW could not supply Vulkan instance extensions.");
    CreateInstance(extensions, count);
    check_vk_result(glfwCreateWindowSurface(g_Instance, m_WindowHandle, nullptr, &g_Surface));
    CreateDevice();
    CreateTextureResources();
    CreateFrames();

    int width, height;
    glfwGetFramebufferSize(m_WindowHandle, &width, &height);
    if (width > 0 && height > 0 && RebuildSwapchain(static_cast<uint32_t>(width), static_cast<uint32_t>(height)))
    {
        m_FramebufferWidth = width;
        m_FramebufferHeight = height;
    }
}

void Application::Shutdown() noexcept
{
    if (g_Device)
    {
        const auto result = vkDeviceWaitIdle(g_Device);
        if (result != VK_SUCCESS)
        {
            ReportVkError(result, "waiting for device idle during shutdown");
            if (result != VK_ERROR_DEVICE_LOST)
                WaitForQueueBeforeCleanup();
        }
    }
    for (auto& layer : m_LayerStack)
    {
        try
        {
            layer->OnDetach();
        }
        catch (...)
        {
            std::fputs("Peanut: layer OnDetach threw an exception.\n", stderr);
        }
    }
    m_LayerStack.clear();

    if (g_Device)
    {
        DrainAfterIdle();
        DestroySwapchain(g_Swapchain);
        for (auto& frame : g_Frames)
        {
            vkDestroyCommandPool(g_Device, frame.pool, nullptr);
            vkDestroyFence(g_Device, frame.fence, nullptr);
            vkDestroySemaphore(g_Device, frame.acquired, nullptr);
            frame = {};
        }
        vkDestroyCommandPool(g_Device, g_ImmediatePool, nullptr);
        vkDestroyPipelineLayout(g_Device, g_PipelineLayout, nullptr);
        vkDestroyDescriptorPool(g_Device, g_DescriptorPool, nullptr);
        vkDestroyDescriptorSetLayout(g_Device, g_TextureLayout, nullptr);
        vkDestroySampler(g_Device, g_NearestSampler, nullptr);
        vkDestroySampler(g_Device, g_LinearSampler, nullptr);
        vkDestroyDevice(g_Device, nullptr);
    }
    if (g_Instance)
    {
        vkDestroySurfaceKHR(g_Instance, g_Surface, nullptr);
#if defined(PN_DEBUG) || defined(_DEBUG)
        if (g_DebugMessenger)
        {
            auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(g_Instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (destroy)
                destroy(g_Instance, g_DebugMessenger, nullptr);
            g_DebugMessenger = VK_NULL_HANDLE;
        }
#endif
        vkDestroyInstance(g_Instance, nullptr);
    }

    if (m_WindowHandle)
        glfwDestroyWindow(m_WindowHandle);
    if (m_GlfwInitialized)
        glfwTerminate();
    g_Instance = VK_NULL_HANDLE;
    g_Surface = VK_NULL_HANDLE;
    g_Device = VK_NULL_HANDLE;
    g_PhysicalDevice = VK_NULL_HANDLE;
    g_Queue = VK_NULL_HANDLE;
    g_QueueFamily = UINT32_MAX;
    g_ImmediatePool = VK_NULL_HANDLE;
    g_PipelineLayout = VK_NULL_HANDLE;
    g_TextureLayout = VK_NULL_HANDLE;
    g_DescriptorPool = VK_NULL_HANDLE;
    g_NearestSampler = g_LinearSampler = VK_NULL_HANDLE;
    g_FrameIndex = 0;
    g_Draws.clear();
    g_Recording = g_Rebuild = false;
    g_Application = nullptr;
    s_IsRunning = false;
}

void Application::Run()
{
    if (m_InRun || m_RunFailed)
        throw std::logic_error("Peanut: Application::Run cannot restart an active or failed loop.");
    m_InRun = true;
    m_Running = true;
    m_LastFrameTime = GetTime();
    try
    {
        while (!glfwWindowShouldClose(m_WindowHandle) && m_Running)
        {
            glfwPollEvents();
            for (auto& layer : m_LayerStack)
                layer->OnUpdate(m_TimeStep);

            int width, height;
            glfwGetFramebufferSize(m_WindowHandle, &width, &height);
            bool canRender = width > 0 && height > 0 && !glfwGetWindowAttrib(m_WindowHandle, GLFW_ICONIFIED);
            if (canRender &&
                (!g_Swapchain.handle || g_Rebuild || width != m_FramebufferWidth || height != m_FramebufferHeight))
            {
                canRender = RebuildSwapchain(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
                if (canRender)
                {
                    m_FramebufferWidth = width;
                    m_FramebufferHeight = height;
                }
            }

            // Keep the layer lifecycle even for hidden/minimized windows.
            g_Draws.clear();
            g_Recording = true;
            for (auto& layer : m_LayerStack)
                layer->OnUIRender();
            g_Recording = false;

            bool submitted = false;
            if (canRender)
            {
                try
                {
                    submitted = RenderFrame();
                }
                catch (...)
                {
                    m_RunFailed = true;
                    throw;
                }
            }
            if (!submitted && !g_PendingFree.empty())
            {
                // No compositor submission to retire resources in this iteration.
                check_vk_result(vkQueueWaitIdle(g_Queue));
                DrainAfterIdle();
            }
            if (!canRender && m_Running && !glfwWindowShouldClose(m_WindowHandle))
                glfwWaitEventsTimeout(0.05);
            const float time = GetTime();
            m_TimeStep = std::min(time - m_LastFrameTime, 0.0333f);
            m_LastFrameTime = time;
        }
    }
    catch (...)
    {
        g_Recording = false;
        g_Draws.clear();
        m_Running = false;
        m_InRun = false;
        throw;
    }
    m_Running = false;
    m_InRun = false;
}

void Application::DrawImage(VkDescriptorSet texture, float x, float y, float width, float height, bool flipY)
{
    if (!g_Recording || !texture || !(width > 0) || !(height > 0) || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(width) || !std::isfinite(height))
        return;
    g_Draws.push_back({texture, x, y, width, height, flipY});
}

void Application::Close()
{
    m_Running = false;
}

float Application::GetTime()
{
    return static_cast<float>(glfwGetTime());
}

VkInstance Application::GetInstance()
{
    return g_Instance;
}

VkPhysicalDevice Application::GetPhysicalDevice()
{
    return g_PhysicalDevice;
}

VkDevice Application::GetDevice()
{
    return g_Device;
}

VkQueue Application::GetQueue()
{
    return g_Queue;
}

uint32_t Application::GetQueueFamily()
{
    return g_QueueFamily;
}

VkDescriptorSet Application::CreateTextureDescriptor(VkImageView view, VkFormat format)
{
    VkDescriptorSetAllocateInfo alloc = {};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = g_DescriptorPool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &g_TextureLayout;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    check_vk_result(vkAllocateDescriptorSets(g_Device, &alloc, &descriptor));

    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, format, &properties);
    VkDescriptorImageInfo image = {};
    image.sampler = properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
                        ? g_LinearSampler
                        : g_NearestSampler;
    image.imageView = view;
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write = {};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = descriptor;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(g_Device, 1, &write, 0, nullptr);
    return descriptor;
}

void Application::FreeTextureDescriptor(VkDescriptorSet descriptor) noexcept
{
    if (descriptor)
    {
        const auto result = vkFreeDescriptorSets(g_Device, g_DescriptorPool, 1, &descriptor);
        if (result != VK_SUCCESS)
            ReportVkError(result, "freeing texture descriptor");
    }
}

void Application::ForgetTexture(VkDescriptorSet descriptor) noexcept
{
    g_Draws.erase(std::remove_if(g_Draws.begin(), g_Draws.end(),
                                 [descriptor](const Draw& draw) { return draw.texture == descriptor; }),
                  g_Draws.end());
}

VkCommandBuffer Application::GetCommandBuffer(bool begin)
{
    VkCommandBufferAllocateInfo alloc = {};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = g_ImmediatePool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    check_vk_result(vkAllocateCommandBuffers(g_Device, &alloc, &command));
    try
    {
        if (begin)
            Begin(command);
    }
    catch (...)
    {
        vkFreeCommandBuffers(g_Device, g_ImmediatePool, 1, &command);
        throw;
    }
    return command;
}

void Application::FlushCommandBuffer(VkCommandBuffer command)
{
    VkFenceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false;
    VkResult waitResult = VK_SUCCESS;
    try
    {
        check_vk_result(vkEndCommandBuffer(command));
        check_vk_result(vkCreateFence(g_Device, &info, nullptr, &fence));
        Submit(command, fence);
        submitted = true;
        waitResult = vkWaitForFences(g_Device, 1, &fence, VK_TRUE, UINT64_MAX);
        check_vk_result(waitResult);
    }
    catch (...)
    {
        if (submitted && waitResult != VK_SUCCESS && waitResult != VK_ERROR_DEVICE_LOST)
            WaitForQueueBeforeCleanup();
        vkDestroyFence(g_Device, fence, nullptr);
        vkFreeCommandBuffers(g_Device, g_ImmediatePool, 1, &command);
        throw;
    }
    vkDestroyFence(g_Device, fence, nullptr);
    vkFreeCommandBuffers(g_Device, g_ImmediatePool, 1, &command);
}

void Application::SubmitResourceFree(std::function<void()>&& func)
{
    g_PendingFree.emplace_back(std::move(func));
}

} // namespace Peanut
