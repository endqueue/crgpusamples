# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(Multithreading main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake. scene_types.slang and
# scene_common.slang are modules the others import.
crgpusamples_add_shader(Multithreading SOURCE shaders/scene_vert.slang DXIL_PROFILE vs_6_0
    DEPENDS shaders/scene_types.slang shaders/scene_common.slang)
crgpusamples_add_shader(Multithreading SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0
    DEPENDS shaders/scene_types.slang shaders/scene_common.slang)
crgpusamples_add_shader(Multithreading SOURCE shaders/shadow_vert.slang DXIL_PROFILE vs_6_0
    DEPENDS shaders/scene_types.slang)
crgpusamples_add_shader(Multithreading SOURCE shaders/shadow_frag.slang DXIL_PROFILE ps_6_0)

# The scene, Microsoft's (43 MB; committed by the user's exception to the
# asset limits, the run's record), copied beside the executable.
add_custom_command(TARGET Multithreading POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/SquidRoom.bin" "$<TARGET_FILE_DIR:Multithreading>")
