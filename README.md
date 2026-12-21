# Peanut

Peanut is a simple application framework built with Dear ImGui and designed to be used with Vulkan - basically this means you can seemlessly blend real-time Vulkan rendering with a great UI library to build desktop applications. The plan is to expand Peanut to include common utilities to make immediate-mode desktop apps and simple Vulkan applications.

Peanut currently targets Windows x64.

![PeanutExample](https://hazelengine.com/images/ForestLauncherScreenshot.jpg)
_<center>Forest Launcher - an application made with Peanut</center>_

## Requirements
- [Xmake](https://xmake.io/), MSVC Build Tools with C++17 support, and the Windows SDK.
- [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) with `VULKAN_SDK` set, plus a Vulkan 1.3 driver supporting dynamic rendering and synchronization2. Debug builds use the Khronos validation layer.

## Getting Started
Run these commands from the Peanut directory. The explicit project directory also works when Peanut is a submodule of another Xmake project.

```powershell
git submodule update --init --recursive
xmake f -P . -m release -y
xmake build -P . PeanutApp
xmake run -P . PeanutApp
```

### 3rd party libraries
- [Dear ImGui](https://github.com/ocornut/imgui) is pinned as a Git submodule (`vendor/imgui`, docking branch).
- Xmake installs GLFW 3.4, GLM 1.0.3 and stb 2026.03.18 from xrepo. Update the versions in `xmake.lua` alongside the RayTracing root `xmake.lua` when changing shared dependencies.

### Additional
- Peanut uses the [Roboto](https://fonts.google.com/specimen/Roboto) font ([Apache License, Version 2.0](https://www.apache.org/licenses/LICENSE-2.0))
