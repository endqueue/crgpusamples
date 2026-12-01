# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(DepthBoundsTest main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
# This sample builds on all three backends (see
# crgpusamples/CMakeLists.txt) -- whether crgpu_command_list_set_depth_bounds
# actually does anything on a given Metal device depends on
# crgpu_depth_bounds_capabilities::supported at runtime (gated to
# MTLGPUFamilyApple10, macOS/iOS 26+), not on GRAPHICS_BACKEND.
crgpusamples_add_shader(DepthBoundsTest SOURCE shaders/triangle_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(DepthBoundsTest SOURCE shaders/triangle_frag.slang DXIL_PROFILE ps_6_0)
crgpusamples_add_shader(DepthBoundsTest SOURCE shaders/highlight_frag.slang DXIL_PROFILE ps_6_0)
