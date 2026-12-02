# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(StencilOutline main.c)

# Shaders are Slang, built at build time into the adapter's own format and
# embedded in the executable (../../cmake/crgpusamples_shader.cmake). The
# stencil test is core on all three backends (card A5), so the sample
# builds everywhere.
crgpusamples_add_shader(StencilOutline SOURCE shaders/shape_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(StencilOutline SOURCE shaders/flat_frag.slang DXIL_PROFILE ps_6_0)
