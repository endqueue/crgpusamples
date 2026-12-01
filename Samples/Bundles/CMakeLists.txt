# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(Bundles main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
# This sample only ever builds against Vulkan/D3D12 (see
# crgpusamples/CMakeLists.txt's GRAPHICS_BACKEND guard -- Metal has no
# CPU-side reusable secondary-command/bundle mechanism, see carrottus/
# CLAUDE.md's CRGPU_EXT_BUNDLES section).
crgpusamples_add_shader(Bundles SOURCE shaders/scene_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(Bundles SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0)

# occcity.bin (its mesh only here: see main.c for why the texture isn't
# read), copied unchanged from Microsoft's D3D12DynamicIndexing, next to the
# executable, where sample_file_read finds it.
add_custom_command(TARGET Bundles POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/occcity.bin" "$<TARGET_FILE_DIR:Bundles>")
