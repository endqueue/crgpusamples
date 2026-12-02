# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(HelloBundles main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
crgpusamples_add_shader(HelloBundles SOURCE shaders/triangle_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(HelloBundles SOURCE shaders/triangle_frag.slang DXIL_PROFILE ps_6_0)
# Only built against Vulkan and D3D12 (CRGPU_EXT_BUNDLES is 0 on Metal; the
# root CMakeLists.txt's GRAPHICS_BACKEND guard).
