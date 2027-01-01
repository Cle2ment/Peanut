#include "Image.h"

#include "Application.h"

#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <utility>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace Peanut
{

namespace Utils
{

static uint32_t GetVulkanMemoryType(VkMemoryPropertyFlags properties, uint32_t type_bits)
{
    VkPhysicalDeviceMemoryProperties prop;
    vkGetPhysicalDeviceMemoryProperties(Application::GetPhysicalDevice(), &prop);
    for (uint32_t i = 0; i < prop.memoryTypeCount; i++)
    {
        if ((prop.memoryTypes[i].propertyFlags & properties) == properties && type_bits & (1u << i))
            return i;
    }

    throw std::runtime_error("Peanut: no compatible Vulkan image memory type.");
}

static uint32_t BytesPerPixel(ImageFormat format)
{
    switch (format)
    {
    case ImageFormat::None:
        return 0;
    case ImageFormat::RGBA:
    case ImageFormat::BGRA:
        return 4;
    case ImageFormat::RGBA32F:
        return 16;
    }
    return 0;
}

static VkFormat PeanutFormatToVulkanFormat(ImageFormat format)
{
    switch (format)
    {
    case ImageFormat::None:
        return VK_FORMAT_UNDEFINED;
    case ImageFormat::RGBA:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case ImageFormat::RGBA32F:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ImageFormat::BGRA:
        return VK_FORMAT_B8G8R8A8_UNORM;
    }
    return VK_FORMAT_UNDEFINED;
}

}

Image::Image(std::string_view path) : m_Filepath(path)
{
    int width = 0, height = 0, channels = 0;
    uint8_t* data = nullptr;

    if (stbi_is_hdr(m_Filepath.c_str()))
    {
        data = reinterpret_cast<uint8_t*>(stbi_loadf(m_Filepath.c_str(), &width, &height, &channels, 4));
        m_Format = ImageFormat::RGBA32F;
    }
    else
    {
        data = stbi_load(m_Filepath.c_str(), &width, &height, &channels, 4);
        m_Format = ImageFormat::RGBA;
    }

    std::unique_ptr<void, decltype(&stbi_image_free)> pixels(data, stbi_image_free);
    if (!pixels || width <= 0 || height <= 0)
        throw std::runtime_error("Peanut: cannot load image " + m_Filepath);
    m_Width = static_cast<uint32_t>(width);
    m_Height = static_cast<uint32_t>(height);
    try
    {
        AllocateMemory();
        SetData(pixels.get());
    }
    catch (...)
    {
        Release(false);
        throw;
    }
}

Image::Image(uint32_t width, uint32_t height, ImageFormat format, const void* data)
    : m_Width(width), m_Height(height), m_Format(format)
{
    try
    {
        AllocateMemory();
        if (data)
            SetData(data);
    }
    catch (...)
    {
        Release(false);
        throw;
    }
}

Image::~Image()
{
    Release(true);
}

void Image::AllocateMemory()
{
    if (!m_Width || !m_Height || !Utils::BytesPerPixel(m_Format))
        throw std::invalid_argument("Peanut: invalid image size or format.");
    VkDevice device = Application::GetDevice();
    if (!device)
        throw std::logic_error("Peanut: images require an active Vulkan device.");

    VkResult err;

    VkFormat vulkanFormat = Utils::PeanutFormatToVulkanFormat(m_Format);

    // Create the Image
    {
        VkImageCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = vulkanFormat;
        info.extent.width = m_Width;
        info.extent.height = m_Height;
        info.extent.depth = 1;
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        err = vkCreateImage(device, &info, nullptr, &m_Image);
        check_vk_result(err);
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, m_Image, &req);
        VkMemoryAllocateInfo alloc_info = {};
        alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc_info.allocationSize = req.size;
        alloc_info.memoryTypeIndex =
            Utils::GetVulkanMemoryType(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, req.memoryTypeBits);
        err = vkAllocateMemory(device, &alloc_info, nullptr, &m_Memory);
        check_vk_result(err);
        err = vkBindImageMemory(device, m_Image, m_Memory, 0);
        check_vk_result(err);
    }

    // Create the Image View:
    {
        VkImageViewCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        info.image = m_Image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = vulkanFormat;
        info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        info.subresourceRange.levelCount = 1;
        info.subresourceRange.layerCount = 1;
        err = vkCreateImageView(device, &info, nullptr, &m_ImageView);
        check_vk_result(err);
    }

    m_DescriptorSet = Application::CreateTextureDescriptor(m_ImageView, vulkanFormat);
}

void Image::DestroyUpload(VkDevice device, const Upload& upload) noexcept
{
    vkDestroyFence(device, upload.fence, nullptr);
    vkDestroyCommandPool(device, upload.pool, nullptr);
    if (upload.mapped)
        vkUnmapMemory(device, upload.memory);
    vkDestroyBuffer(device, upload.buffer, nullptr);
    vkFreeMemory(device, upload.memory, nullptr);
}

void Image::Release(bool defer) noexcept
{
    if (!m_Image)
        return;

    auto release = [imageView = m_ImageView, image = m_Image, memory = m_Memory, upload = m_Upload,
                    descriptor = m_DescriptorSet]() noexcept
    {
        const auto device = Application::GetDevice();
        DestroyUpload(device, upload);
        Application::FreeTextureDescriptor(descriptor);
        vkDestroyImageView(device, imageView, nullptr);
        vkDestroyImage(device, image, nullptr);
        vkFreeMemory(device, memory, nullptr);
    };
    if (defer)
    {
        try
        {
            Application::SubmitResourceFree(release);
        }
        catch (...)
        {
            // If queueing destruction fails, discard unsubmitted draws referencing
            // this texture and wait for submitted work before freeing it directly.
            Application::ForgetTexture(m_DescriptorSet);
            const auto result = vkDeviceWaitIdle(Application::GetDevice());
            if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
            {
                std::fprintf(stderr, "Peanut: cannot safely release image (VkResult %d).\n", result);
                std::abort();
            }
            release();
        }
    }
    else
        release();

    m_DescriptorSet = VK_NULL_HANDLE;
    m_ImageView = VK_NULL_HANDLE;
    m_Image = VK_NULL_HANDLE;
    m_Memory = VK_NULL_HANDLE;
    m_Upload = {};
}

void Image::CreateUpload(VkDeviceSize size)
{
    const VkDevice device = Application::GetDevice();
    VkBufferCreateInfo buffer = {};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = size;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    check_vk_result(vkCreateBuffer(device, &buffer, nullptr, &m_Upload.buffer));

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, m_Upload.buffer, &req);
    VkMemoryAllocateInfo memory = {};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memory.allocationSize = req.size;
    memory.memoryTypeIndex = Utils::GetVulkanMemoryType(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, req.memoryTypeBits);
    check_vk_result(vkAllocateMemory(device, &memory, nullptr, &m_Upload.memory));
    check_vk_result(vkBindBufferMemory(device, m_Upload.buffer, m_Upload.memory, 0));
    check_vk_result(vkMapMemory(device, m_Upload.memory, 0, VK_WHOLE_SIZE, 0, &m_Upload.mapped));

    // The staging buffer and destination are fixed until resize. Record once,
    // independently of the swapchain pools which can be reset in this same frame.
    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.queueFamilyIndex = Application::GetQueueFamily();
    check_vk_result(vkCreateCommandPool(device, &pool, nullptr, &m_Upload.pool));
    VkCommandBufferAllocateInfo alloc = {};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = m_Upload.pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    check_vk_result(vkAllocateCommandBuffers(device, &alloc, &m_Upload.command));
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    check_vk_result(vkBeginCommandBuffer(m_Upload.command, &begin));
    RecordUpload(m_Upload.command, m_Upload.buffer, m_Image, m_Width, m_Height);
    check_vk_result(vkEndCommandBuffer(m_Upload.command));

    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    check_vk_result(vkCreateFence(device, &fence, nullptr, &m_Upload.fence));
}

void Image::SetData(const void* data)
{
    const VkDevice device = Application::GetDevice();
    const std::size_t size = static_cast<std::size_t>(m_Width) * m_Height * Utils::BytesPerPixel(m_Format);
    if (!data)
        throw std::invalid_argument("Peanut: image upload data is null.");
    if (!m_Upload.pool)
    {
        try
        {
            CreateUpload(size);
        }
        catch (...)
        {
            DestroyUpload(device, m_Upload);
            m_Upload = {};
            throw;
        }
    }
    if (m_Upload.inFlight)
    {
        // Wait only when reusing the staging memory, not on the current frame's copy.
        check_vk_result(vkWaitForFences(device, 1, &m_Upload.fence, VK_TRUE, UINT64_MAX));
        check_vk_result(vkResetFences(device, 1, &m_Upload.fence));
        m_Upload.inFlight = false;
    }

    std::memcpy(m_Upload.mapped, data, size);
    VkMappedMemoryRange range = {};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = m_Upload.memory;
    range.size = VK_WHOLE_SIZE;
    check_vk_result(vkFlushMappedMemoryRanges(device, 1, &range));

    VkCommandBufferSubmitInfo command = {};
    command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command.commandBuffer = m_Upload.command;
    VkSubmitInfo2 submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    check_vk_result(vkQueueSubmit2(Application::GetQueue(), 1, &submit, m_Upload.fence));
    m_Upload.inFlight = true;
}

void Image::RecordUpload(VkCommandBuffer cmd, VkBuffer src, VkImage dst, uint32_t width, uint32_t height)
{
    // A full overwrite discards old contents, but must still wait for prior reads and copies.
    VkImageMemoryBarrier2 barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = dst;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency = {};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);

    VkBufferImageCopy region = {};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, src, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void Image::Resize(uint32_t width, uint32_t height)
{
    if (m_Image && m_Width == width && m_Height == height)
        return;

    Image replacement(width, height, m_Format);
    std::swap(m_Width, replacement.m_Width);
    std::swap(m_Height, replacement.m_Height);
    std::swap(m_Image, replacement.m_Image);
    std::swap(m_ImageView, replacement.m_ImageView);
    std::swap(m_Memory, replacement.m_Memory);
    std::swap(m_DescriptorSet, replacement.m_DescriptorSet);
    std::swap(m_Upload, replacement.m_Upload);
}

}
