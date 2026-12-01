# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(DynamicIndexing main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
# This sample builds against Vulkan and D3D12 only (the root
# CMakeLists.txt's GRAPHICS_BACKEND guard: bindless isn't implemented on
# Metal yet).
crgpusamples_add_shader(DynamicIndexing SOURCE shaders/scene_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(DynamicIndexing SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0
    # Its unsized texture array is CrGPU's bindless table, which the Metal
    # backend doesn't have: crgpu_msl refuses a runtime-sized array outside
    # a device argument buffer, and the sample never builds on Metal.
    NO_METAL "bindless texture table")

# occcity.bin (the mesh and the diffuse texture, copied unchanged from
# Microsoft's D3D12DynamicIndexing), next to the executable, where
# sample_file_read finds it.
add_custom_command(TARGET DynamicIndexing POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/occcity.bin" "$<TARGET_FILE_DIR:DynamicIndexing>")
