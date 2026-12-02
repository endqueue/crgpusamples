# MeshletInstancing

Microsoft's [`D3D12MeshShaders/MeshletInstancing`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12MeshShaders/src/MeshletInstancing)
over Carrottus GPU. A mesh shader pipeline has no input assembler and so no
instancing of its own: the sample draws a cube of instances of one meshlet
model by launching a threadgroup per meshlet per instance, and packs as
many instances of the last, under-filled meshlet as fit into one
threadgroup, so it doesn't waste a whole group an instance. Each meshlet is
coloured by its index, Blinn-Phong lit.

+ and - grow and shrink the cube (the instance level: (2 x level + 1)^3
instances, 0 to 16), Space switches the meshlet colours off and on; WASD,
the arrow keys and the mouse move the camera. `--level N` starts at level
N.

![The grid variant's reference: 27 robots, each meshlet a colour, from the original's start](reference/vulkan-radv-grid.png)

The original starts at level 0, one robot (`reference/vulkan-radv.png`);
Microsoft's screenshot is of a larger cube from a moved camera.

## What it shows

A mesh shader pipeline (`crgpu_graphics_pipeline_create` with a mesh stage
and no vertex input) reading five storage buffers (the meshlet file's four
and the instances' transforms), a push constant block a dispatch saying
which instances and which subset it draws, and
`crgpu_command_list_dispatch_mesh` called with as many groups as those
instances need: `(meshlets - 1) x instances` whole groups and the packed
groups of the last meshlet. The shader (`shaders/meshlet_mesh.slang`)
works out from its group id which meshlet and which instances it draws.

Carrottus calls, beside the framework's and MeshletRender's:
`crgpu_device_update_descriptor_sets` again while running (the instances'
buffer grown), `crgpu_command_list_push_graphics_constants` a dispatch.

It needs `CRGPU_FEATURE_MESH_SHADING`; without it the sample exits 77.

## Deviations

- **At most 1024 groups a dispatch**, where the original batches up to
  65536: `crgpu.h` allows a mesh dispatch 1024 groups in all on every
  backend (every Metal 3 GPU's mesh grid). A dispatch takes as many whole
  instances as fit, worked out in integers (the original divides in
  floats): 3 for ToyRobot.bin's 311 meshlets, so a packed group holds 3
  instances of the last meshlet, where the original's holds up to 9.
- The shader adds the subset's first meshlet, which the original passes and
  never reads (its one-subset file starts at 0).
- The instances are uploaded when the level changes, with no frame in
  flight, into one buffer every frame reads; the original copies them in
  the next frame from an upload buffer it rewrites while frames may be in
  flight. The level is capped at 16.
- A file of more than one mesh is refused (the original draws each;
  ToyRobot.bin has one).

None is a Carrottus gap: the dispatch limit is Metal's, and the contract
every backend keeps.

## Asset

`ToyRobot.bin`, copied unchanged from the original's
`D3D12MeshShaders/src/Assets` at commit
`68a2b1e97f71642924e74c7757ca21756ad221b5`, SHA-256
`baaee3fdaa7ad17f78416b4f9a4a4c7812cca1323ba37fe8e34a68d29fc2dd7e`
(872,764 bytes). Microsoft's: added to their MIT-licensed repository by
Microsoft in 2020 with no third-party notice, so `../../LICENSE`'s Microsoft
notice covers it. The loader checks every count, index, offset and size
against the file's size, and every meshlet against what the mesh shader
reads (its counts within the generator's 64 vertices and 126 triangles, its
ranges, each vertex index and each triangle's corners), and refuses a bad
file by name.

## Reference

`reference/vulkan-radv.png` (the default, level 0) and
`reference/vulkan-radv-grid.png` (`--level 1`): 300 frames on an AMD Radeon
RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-12-01.
