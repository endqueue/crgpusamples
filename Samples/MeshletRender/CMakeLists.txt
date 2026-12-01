# On the framework: main.c and the sample's own copy of Framework/
# (../../cmake/crgpusamples_sample.cmake).
crgpusamples_add_sample(MeshletRender main.c)

# Shaders are Slang, built at build time into the adapter's own format
# (SPIR-V, DXIL on Windows, a .metallib on Apple platforms) and embedded
# in the executable -- CrGPU compiles nothing, see
# ../../cmake/crgpusamples_shader.cmake.
# The mesh shader needs SPIR-V's mesh shading capability (SPV_EXT_mesh_shader)
# and shader model 6.5 on D3D12.
crgpusamples_add_shader(MeshletRender SOURCE shaders/mesh_mesh.slang DXIL_PROFILE ms_6_5
    SPIRV_CAPABILITIES spvMeshShadingEXT)
crgpusamples_add_shader(MeshletRender SOURCE shaders/scene_frag.slang DXIL_PROFILE ps_6_0)

# Dragon_LOD0.bin (the meshlet file, copied unchanged from Microsoft's
# MeshletRender; the Stanford Dragon, under Stanford's terms:
# ../../THIRD_PARTY_ASSETS.md), next to the executable, where
# sample_file_read finds it.
add_custom_command(TARGET MeshletRender POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/Dragon_LOD0.bin" "$<TARGET_FILE_DIR:MeshletRender>")
