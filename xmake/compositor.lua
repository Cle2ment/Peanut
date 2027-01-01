rule("peanut.compositor")
on_load(function(target)
    target:add("includedirs", path.join(target:autogendir(), "peanut-shaders"))
    target:data_set(
        "peanut.shaderdir",
        path.absolute(path.join(os.scriptdir(), "..", "Peanut", "src", "Peanut", "Shaders"))
    )
end)
before_build(function(target)
    import("core.project.depend")

    local sdk = os.getenv("VULKAN_SDK")
    assert(sdk, "VULKAN_SDK must point to a Vulkan SDK with glslc.")
    local glslc = path.join(sdk, "Bin", "glslc.exe")
    assert(os.isfile(glslc), "glslc not found: " .. glslc)

    local shaderdir = target:data("peanut.shaderdir")
    local outdir = path.join(target:autogendir(), "peanut-shaders")
    local flags = { "--target-env=vulkan1.3", "-mfmt=c", "-c" }
    for _, shader in ipairs({ { "Composite.vert", "CompositeVert.h" }, { "Composite.frag", "CompositeFrag.h" } }) do
        local source = path.join(shaderdir, shader[1])
        local header = path.join(outdir, shader[2])
        depend.on_changed(function()
            os.mkdir(outdir)
            os.vrunv(glslc, { flags[1], flags[2], flags[3], source, "-o", header })
        end, {
            dependfile = target:dependfile(header),
            lastmtime = os.mtime(header),
            files = { source, glslc, path.join(os.scriptdir(), "compositor.lua") },
            values = flags,
            changed = not os.isfile(header),
        })
    end
end)
rule_end()
