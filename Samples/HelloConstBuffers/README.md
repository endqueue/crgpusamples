# HelloConstBuffers

Microsoft's [`D3D12HelloWorld/HelloConstBuffers`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloConstBuffers)
over Carrottus GPU: HelloTriangle's triangle, moved a step to the right
each frame by an offset the vertex shader reads from a uniform buffer,
wrapping at the original's bounds.

![The reference capture: the triangle at frame 300, half off the left edge, on dark blue](reference/vulkan-radv.png)

## What it shows

A uniform buffer rewritten every frame and bound through a descriptor
set. With frames in flight the GPU may still read last frame's buffer
while this one is written, so there is one buffer, and one set naming it,
a frame slot (`sample_per_frame_buffer`, `Framework/`).

Carrottus calls, beside the framework's and HelloTriangle's:
`crgpu_descriptor_set_layout_create`, `crgpu_descriptor_pool_create`,
`crgpu_descriptor_set_create`, `crgpu_device_update_descriptor_sets`,
`crgpu_command_list_bind_graphics_descriptor_sets`.

## Running

`HelloConstBuffers [--device N] [--frames N] [--capture PATH] [--frames-in-flight N]`
(`--help` for the rest). The offset moves by the original's fixed step a
frame, not by time, so the frame number alone says where the triangle is:
at frame 300 it has wrapped once and stands at -1.0, half out of view.

## Deviations

- A buffer a frame slot instead of the original's one buffer and its wait
  for the GPU every frame.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
