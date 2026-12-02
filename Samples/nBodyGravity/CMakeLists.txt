# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(nBodyGravity main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
crgpusamples_add_shader(nBodyGravity SOURCE shaders/nbody_comp.slang DXIL_PROFILE cs_6_0)
crgpusamples_add_shader(nBodyGravity SOURCE shaders/particle_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(nBodyGravity SOURCE shaders/particle_frag.slang DXIL_PROFILE ps_6_0)
