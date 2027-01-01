#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <vulkan/vulkan_core.h>

namespace Peanut
{

enum class ImageFormat
{
    None = 0,
    RGBA,
    RGBA32F,
    BGRA
};

class Image
{
public:
    Image(std::string_view path);
    Image(uint32_t width, uint32_t height, ImageFormat format, const void* data = nullptr);
    ~Image();
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    void SetData(const void* data);

    // Copy a ready, tightly packed buffer into a full image for fragment sampling.
    static void RecordUpload(VkCommandBuffer cmd, VkBuffer src, VkImage dst, uint32_t width, uint32_t height);

    VkDescriptorSet GetDescriptorSet() const { return m_DescriptorSet; }
    VkImage GetImage() const { return m_Image; }

    void Resize(uint32_t width, uint32_t height);

    uint32_t GetWidth() const { return m_Width; }
    uint32_t GetHeight() const { return m_Height; }

private:
    void AllocateMemory();
    void Release(bool defer) noexcept;
    struct Upload;
    void CreateUpload(VkDeviceSize size);
    static void DestroyUpload(VkDevice device, const Upload& upload) noexcept;

private:
    uint32_t m_Width = 0, m_Height = 0;

    VkImage m_Image = nullptr;
    VkImageView m_ImageView = nullptr;
    VkDeviceMemory m_Memory = nullptr;

    ImageFormat m_Format = ImageFormat::None;

    struct Upload
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool inFlight = false;
    } m_Upload;

    VkDescriptorSet m_DescriptorSet = nullptr;

    std::string m_Filepath;
};

}
