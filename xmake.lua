-- xmake.lua — Peanut standalone build
-- Peanut is an application framework built with Dear ImGui + Vulkan + GLFW
-- For use as a submodule of RayTracing: build from the parent project's xmake.lua instead
set_project("Peanut")
set_version("2.0.0")
set_xmakever("2.7.5")

add_rules("mode.debug", "mode.release", "mode.releasedbg")

add_requires("glm 1.0.3")
add_requires("stb 2026.03.18")
add_requires("glfw 3.4")

-- ── Vulkan SDK ──
local vulkan_sdk = os.getenv("VULKAN_SDK")
if not vulkan_sdk then
    raise("VULKAN_SDK not set. Install Vulkan SDK 1.4+ and set VULKAN_SDK env var.")
end

-- ── Peanut (static library) ──
target("Peanut")
    set_kind("static")
    set_languages("c++17")

    -- Framework source files
    add_files("Peanut/src/**.cpp")

    -- ImGui core + Vulkan/GLFW backends
    add_files(
        "vendor/imgui/imgui.cpp",
        "vendor/imgui/imgui_draw.cpp",
        "vendor/imgui/imgui_tables.cpp",
        "vendor/imgui/imgui_widgets.cpp",
        "vendor/imgui/imgui_demo.cpp",
        "vendor/imgui/backends/imgui_impl_vulkan.cpp",
        "vendor/imgui/backends/imgui_impl_glfw.cpp",
        {public = false}
    )

    add_packages("glm", "glfw", {public = true})
    add_packages("stb")

    -- Include paths
    add_includedirs("Peanut/src", {public = true})
    add_includedirs(
        "vendor/imgui",
        "vendor/imgui/backends",
        vulkan_sdk .. "/Include"
    )

    -- Vulkan link
    add_links("vulkan-1")
    add_linkdirs(vulkan_sdk .. "/Lib")

    -- Windows
    if is_plat("windows") then
        add_defines("PN_PLATFORM_WINDOWS", "_CRT_SECURE_NO_WARNINGS")
        add_links("Dwmapi", "opengl32", "gdi32", "user32", "kernel32", "shell32")
    end

    -- Config defines
    add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")

-- ── PeanutApp (example executable) ──
target("PeanutApp")
    set_kind("binary")
    set_languages("c++17")

    add_files("PeanutApp/src/**.cpp")
    add_files("Peanut/EntryPoint.cpp")
    add_deps("Peanut")

    -- Headers used directly by the example
    add_includedirs(
        "vendor/imgui",
        "vendor/imgui/backends",
        vulkan_sdk .. "/Include"
    )

    if is_plat("windows") then
        add_defines("PN_PLATFORM_WINDOWS")
    end

    add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")
