# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(Fullscreen main.c)

# The scene pass (a thin bar into an image of the scene's resolution) and
# the post pass (that image scaled into the back buffer), as the original's
# sceneShaders.hlsl and postShaders.hlsl.
crgpusamples_add_shader(Fullscreen SOURCE shaders/scene_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(Fullscreen SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0)
crgpusamples_add_shader(Fullscreen SOURCE shaders/post_vert.slang DXIL_PROFILE vs_6_0)
crgpusamples_add_shader(Fullscreen SOURCE shaders/post_frag.slang DXIL_PROFILE ps_6_0)
