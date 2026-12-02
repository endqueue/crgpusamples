# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(SoftParticles main.c)

# Shaders are Slang, built at build time into the adapter's own format and
# embedded in the executable (../../cmake/crgpusamples_shader.cmake). A
# read-only depth attachment (card A11) is core on all three backends, so
# the sample builds everywhere.
crgpusamples_add_shader(SoftParticles SOURCE shaders/scene_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(SoftParticles SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0)
crgpusamples_add_shader(SoftParticles SOURCE shaders/particle_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(SoftParticles SOURCE shaders/particle_frag.slang DXIL_PROFILE ps_6_0)
