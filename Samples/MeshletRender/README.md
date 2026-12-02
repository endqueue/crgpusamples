# MeshletRender

Microsoft's [`D3D12MeshShaders/MeshletRender`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12MeshShaders/src/MeshletRender)
over Carrottus GPU, the simplest of that family (no amplification shader,
no meshlet culling): a meshlet file built offline, drawn through a mesh
shader pipeline, each meshlet coloured by its index and Blinn-Phong lit.
WASD, the arrow keys and the mouse move the camera.

![The reference capture: the dragon from the camera's start, each meshlet a colour, lit from behind and above](reference/vulkan-radv.png)

Microsoft's screenshot is of the dragon from its other side, after moving
the camera; the start, `(0, 75, 150)` looking down -z, is the original's.

## What it shows

A mesh shader pipeline (`crgpu_graphics_pipeline_create` with a mesh
stage and no vertex input), its four meshlet buffers as storage buffers
uploaded through a staging buffer (`crgpu_command_list_copy_buffer`), and
each meshlet subset drawn by `crgpu_command_list_dispatch_mesh`, a group a
meshlet, at most 1024 groups a dispatch.
Back faces are culled with clockwise fronts, as the original's
`D3D12_DEFAULT` rasterizer state: Carrottus GPU's clip space is +Y up on
every backend, as D3D12's, so the original's winding holds;
`--cull none|back|front` changes it, to see that it does (checked on
RADV: back and none differ by 6 silhouette pixels, front shows the inside
faces).

Carrottus calls, beside the framework's and HelloConstBuffers':
`crgpu_command_list_dispatch_mesh`, `crgpu_command_list_copy_buffer`,
`crgpu_command_list_pipeline_barrier`,
`crgpu_command_list_push_graphics_constants`, and a depth image.

It needs `CRGPU_FEATURE_MESH_SHADING` (`VK_EXT_mesh_shader`'s
`meshShader`, D3D12's mesh shader tier, Metal's mesh pipelines); without
it the sample exits 77.

## Deviations

None in what is drawn. Per frame in flight, the globals' uniform buffer
and the set naming it. The original dispatches each subset whole (the
dragon's one subset is 2,262 meshlets); `crgpu.h` allows a mesh dispatch
at most 1024 groups on every backend (every Metal 3 GPU's mesh grid), so
the subset goes in three dispatches, the shader told the first meshlet of
each by a push constant. Until 2026-12-01 this port dispatched it whole,
outside that rule; the picture is byte for byte the same either way on
RADV.

## Asset

`Dragon_LOD0.bin`, copied unchanged from the original's folder at commit
`68a2b1e97f71642924e74c7757ca21756ad221b5`, SHA-256
`1c2154be500796143f9ce9259109a23b4ec82ae7873ee4929102dcad64638e43`. The
model is the **Stanford Dragon** (Stanford Computer Graphics Laboratory;
Curless and Levoy, "A Volumetric Method for Building Complex Models from
Range Images", SIGGRAPH 1996), under Stanford's terms, **not this
repository's MIT licence: non-commercial use only**
(`../../THIRD_PARTY_ASSETS.md`). The loader checks every count, index,
offset and size against the file's size and refuses a short file by name.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
