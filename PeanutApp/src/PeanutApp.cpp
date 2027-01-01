#include "Peanut/Application.h"
#include "Peanut/Image.h"

#include <GLFW/glfw3.h>

#include <array>

namespace
{

class ExampleLayer : public Peanut::Layer
{
public:
    void OnAttach() override
    {
        constexpr uint32_t side = 64;
        std::array<uint8_t, side * side * 4> scene{};
        std::array<uint8_t, side * side * 4> overlay{};
        for (uint32_t y = 0; y < side; ++y)
        {
            for (uint32_t x = 0; x < side; ++x)
            {
                const auto offset = 4 * (y * side + x);
                scene[offset] = static_cast<uint8_t>(y * 4);
                scene[offset + 1] = ((x / 8 + y / 8) % 2) ? 64 : 128;
                scene[offset + 2] = static_cast<uint8_t>(255 - x * 4);
                scene[offset + 3] = 255;
                if ((x > 6 && x < 18) || (y > 6 && y < 18))
                {
                    // Display-encoded, premultiplied BGRA.
                    overlay[offset] = 36;
                    overlay[offset + 1] = 128;
                    overlay[offset + 2] = 220;
                    overlay[offset + 3] = 220;
                }
            }
        }
        m_Scene = std::make_unique<Peanut::Image>(side, side, Peanut::ImageFormat::RGBA, scene.data());
        m_Overlay = std::make_unique<Peanut::Image>(side, side, Peanut::ImageFormat::BGRA, overlay.data());
    }

    void OnDetach() override
    {
        m_Overlay.reset();
        m_Scene.reset();
    }

    void OnUIRender() override
    {
        auto& app = Peanut::Application::Get();
        int width, height;
        glfwGetFramebufferSize(app.GetWindowHandle(), &width, &height);
        const float w = static_cast<float>(width);
        const float h = static_cast<float>(height);
        app.DrawImage(m_Scene->GetDescriptorSet(), 0, 0, w * 0.5f, h);
        app.DrawImage(m_Scene->GetDescriptorSet(), w * 0.5f, 0, w * 0.5f, h, true);
        app.DrawImage(m_Overlay->GetDescriptorSet(), 0, 0, w, h);
    }

private:
    std::unique_ptr<Peanut::Image> m_Scene;
    std::unique_ptr<Peanut::Image> m_Overlay;
};

} // namespace

Peanut::Application* Peanut::CreateApplication(int, char**)
{
    auto app = std::make_unique<Peanut::Application>(Peanut::ApplicationSpecification{"Peanut Image Example"});
    app->PushLayer<ExampleLayer>();
    return app.release();
}
