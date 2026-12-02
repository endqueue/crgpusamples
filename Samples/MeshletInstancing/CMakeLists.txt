# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(MeshletInstancing main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded in
# the executable (../../cmake/crgpusamples_shader.cmake). The mesh shader
# needs SPIR-V's mesh shading capability (SPV_EXT_mesh_shader) and shader
# model 6.5 on D3D12.
crgpusamples_add_shader(MeshletInstancing SOURCE shaders/meshlet_mesh.slang DXIL_PROFILE ms_6_5
    SPIRV_CAPABILITIES spvMeshShadingEXT)
crgpusamples_add_shader(MeshletInstancing SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0)

# ToyRobot.bin (the meshlet file, copied unchanged from Microsoft's
# D3D12MeshShaders/src/Assets; Microsoft's, under LICENSE's Microsoft
# notice), next to the executable, where sample_file_read finds it.
add_custom_command(TARGET MeshletInstancing POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/ToyRobot.bin" "$<TARGET_FILE_DIR:MeshletInstancing>")
