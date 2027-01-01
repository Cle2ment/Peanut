# Peanut

Peanut is a Windows x64 C++17 platform for GLFW windows, Vulkan presentation and GPU image composition. It does not provide a GUI toolkit. This fork of [Walnut](https://github.com/StudioCherno/Walnut) powers [Peanut Studio](https://github.com/Cle2ment/PeanutStudio). The `PeanutApp` example draws an image in both orientations beneath a translucent overlay. It does not need CUDA, OptiX or Rust.

## Run the example

Install [Xmake](https://xmake.io/), MSVC Build Tools with C++17 support, the Windows SDK and the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows). Set `VULKAN_SDK` to the SDK directory; the build uses `Bin/glslc.exe`. The driver must support Vulkan 1.3, dynamic rendering and synchronization2. Debug builds use the Khronos validation layer.

```powershell
git clone https://github.com/Cle2ment/Peanut.git
cd Peanut
xmake f -P . -m release -y
xmake build -P . PeanutApp
xmake run -P . PeanutApp
```

Xmake gets GLFW, GLM and stb from xrepo. No build dependencies are stored in submodules.

## Use the platform

Link the `Peanut` static library. If your executable uses the framework entry point, compile [Peanut/EntryPoint.cpp](Peanut/EntryPoint.cpp) once with `PN_PLATFORM_WINDOWS` defined and implement `Peanut::CreateApplication(int argc, char** argv)`. The framework owns the returned application. An executable with its own entry point can construct `Peanut::Application` directly.

Use `Application::GetWindowHandle()` for input and physical framebuffer size. Peanut does not use the GLFW window user pointer or install per-window callbacks. Upload pixels with `Image::SetData`, then pass `Image::GetDescriptorSet()` to `Application::DrawImage` in `Layer::OnUIRender`. Rectangles use physical pixels from the top left; `flipY` flips texture sampling without moving the rectangle. Draw the scene first and the overlay last. Texture colors must be premultiplied by alpha (`ONE`, `ONE_MINUS_SRC_ALPHA`); display-encoded RGBA8 and BGRA8 byte inputs use `ImageFormat::RGBA` and `ImageFormat::BGRA` respectively. The compositor prefers UNORM swapchains to preserve that encoding. No GPU readback is needed.

Images and other client GPU resources must be released while the application is alive. `Run` does not detach layers. `OnDetach` runs at application shutdown, after the device is idle and before it is destroyed; release layer-owned GPU resources there if the caller retains a shared layer reference. Queue access and the application/layer API are intended for the owning thread.

If building the Peanut sources from another Xmake project, include [xmake/compositor.lua](xmake/compositor.lua) with the path relative to your project, and add `add_rules("peanut.compositor")` to each target that compiles `Peanut/src/Peanut/Application.cpp`. The rule builds the GLSL sources into embedded SPIR-V headers in the target's generated-file directory. Peanut Studio uses its own build targets; the commands above are for the standalone example.

## License

Peanut is distributed under the [MIT license](LICENSE.txt).
