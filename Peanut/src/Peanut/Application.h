#pragma once

#include "Layer.h"

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <type_traits>

#include <vulkan/vulkan_core.h>

void check_vk_result(VkResult err);

struct GLFWwindow;

namespace Peanut
{

struct ApplicationSpecification
{
    std::string Name = "Peanut App";
    uint32_t Width = 1600;
    uint32_t Height = 900;
};

class Application
{
public:
    Application(const ApplicationSpecification& applicationSpecification = ApplicationSpecification());
    ~Application();

    static Application& Get();

    void Run();
    void SetMenubarCallback(const std::function<void()>& menubarCallback) { m_MenubarCallback = menubarCallback; }

    template <typename T> void PushLayer()
    {
        static_assert(std::is_base_of<Layer, T>::value, "Pushed type is not subclass of Layer!");
        m_LayerStack.emplace_back(std::make_shared<T>())->OnAttach();
    }

    void PushLayer(const std::shared_ptr<Layer>& layer)
    {
        m_LayerStack.emplace_back(layer);
        layer->OnAttach();
    }

    void Close();

    float GetTime();
    GLFWwindow* GetWindowHandle() const { return m_WindowHandle; }

    static VkInstance GetInstance();
    static VkPhysicalDevice GetPhysicalDevice();
    static VkDevice GetDevice();
    static VkQueue GetQueue();
    static uint32_t GetQueueFamily();

    static VkCommandBuffer GetCommandBuffer(bool begin);
    static void FlushCommandBuffer(VkCommandBuffer commandBuffer);

    static void SubmitResourceFree(std::function<void()>&& func);

    static bool IsRunning() { return s_IsRunning; }

private:
    static inline bool s_IsRunning = true;
    void Init();
    void Shutdown();

private:
    ApplicationSpecification m_Specification;
    GLFWwindow* m_WindowHandle = nullptr;
    bool m_Running = false;

    float m_TimeStep = 0.0f;
    float m_FrameTime = 0.0f;
    float m_LastFrameTime = 0.0f;

    std::vector<std::shared_ptr<Layer>> m_LayerStack;
    std::function<void()> m_MenubarCallback;
};

// Implemented by CLIENT
Application* CreateApplication(int argc, char** argv);
}
