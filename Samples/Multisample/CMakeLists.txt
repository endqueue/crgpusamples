# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(Multisample main.c)

# Shaders are Slang, built at build time into the adapter's own format and
# embedded in the executable (../../cmake/crgpusamples_shader.cmake).
# Multisampling, resolve and alpha to coverage are core on all three backends
# (card A4), so the sample builds everywhere.
crgpusamples_add_shader(Multisample SOURCE shaders/leaf_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(Multisample SOURCE shaders/leaf_frag.slang DXIL_PROFILE ps_6_0)
