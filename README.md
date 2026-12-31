# Peanut

Peanut is a Windows x64 application framework for C++17. It creates the GLFW window, manages the Vulkan swapchain and renders a docking-enabled Dear ImGui interface. Add a layer to draw your own UI or use a menu callback to control the application.

This fork of [Walnut](https://github.com/StudioCherno/Walnut) powers [Peanut Studio](https://github.com/Cle2ment/PeanutStudio). The `PeanutApp` example shows a button, the Dear ImGui demo window and a **File → Exit** menu. It does not need CUDA or OptiX. For the RTX renderer and scene editor, see the [Peanut Studio releases](https://github.com/Cle2ment/PeanutStudio/releases).

## Run the example

Install [Xmake](https://xmake.io/), MSVC Build Tools with C++17 support, the Windows SDK and the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows). Set `VULKAN_SDK` to the SDK directory. The driver must support Vulkan 1.3, dynamic rendering and synchronization2. Debug builds use the Khronos validation layer.

```powershell
git clone --recursive https://github.com/Cle2ment/Peanut.git
cd Peanut
xmake f -P . -m release -y
xmake build -P . PeanutApp
xmake run -P . PeanutApp
```

If you already have a checkout, run `git submodule update --init --recursive` there first. Dear ImGui is the only dependency under `vendor/`. Keep `vendor/imgui` at the commit recorded by Peanut. GitHub source archives omit its contents.

Use [xmake.lua](xmake.lua) for standalone builds. Xmake gets GLFW, GLM and stb from xrepo. The old Premake entry point and local copies of those libraries are no longer needed.

## Upgrade to 2.0

The Windows entry point moved out of the public header. If your executable previously included `Peanut/EntryPoint.h` to define `main`, update its build:

1. Link the `Peanut` static library. Compile [Peanut/EntryPoint.cpp](Peanut/EntryPoint.cpp) **once per executable** with `PN_PLATFORM_WINDOWS` defined. Do not put it in the library or add it to an executable that supplies its own entry point.
2. Include `Peanut/Application.h` and implement `Peanut::CreateApplication(int argc, char** argv)`. The framework takes ownership of the returned application. See [PeanutApp.cpp](PeanutApp/src/PeanutApp.cpp) for layer and menu setup.
3. Include `imgui.h` directly wherever you use Dear ImGui. `Peanut/Image.h` includes the Vulkan types it uses and no longer needs an ImGui include first.

When building Peanut Studio, use its build targets and the exact Peanut revision it records. The standalone commands above are only for the framework example.

## Licenses

Peanut is distributed under the [MIT license](LICENSE.txt). The embedded Roboto Regular font has a separate [Apache 2.0 license](licenses/Roboto.txt). Keep those notices, [Dear ImGui's license](https://github.com/ocornut/imgui/blob/144727fad6ded3055d388dadc4072c9c25ee1891/LICENSE.txt) and the notices for your other dependencies with redistributed applications.
