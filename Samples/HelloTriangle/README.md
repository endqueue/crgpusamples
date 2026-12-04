# HelloTriangle

Microsoft's [`D3D12HelloWorld/HelloTriangle`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloTriangle)
over Carrottus GPU: one hardcoded, unindexed, unlit triangle on the
original's dark blue, its vertices the original's (scaled by the window's
aspect, taken once at start).

![The reference capture: the triangle, red at the apex, green at the bottom right, blue at the bottom left, on dark blue](reference/vulkan-radv.png)

## What it shows

The smallest frame: a vertex buffer in upload memory written once, a
graphics pipeline, and the back buffer moved into a colour attachment,
cleared, drawn into and handed back to the swap chain.

Carrottus calls, beside the framework's (`Framework/`: the instance,
device, swap chain and frames in flight):
`crgpu_buffer_create`, `crgpu_buffer_map`/`_flush`/`_unmap`,
`crgpu_command_list_set_vertex_buffers` (a range of the buffer, no view), `crgpu_graphics_pipeline_create`,
`crgpu_command_list_image_barrier_view`, `crgpu_command_list_begin_rendering`/
`_end_rendering`, `crgpu_command_list_set_viewports`, `_set_scissor_rects`,
`_set_vertex_buffers`, `_bind_graphics_pipeline`, `crgpu_command_list_draw`.

## Running

```
HelloTriangle [--device N] [--frames N] [--capture PATH] [--frames-in-flight N]
              [--window WxH] [--scaling one-to-one|stretch|aspect-fit]
```

`--scaling` and `--window` are for looking at present scaling: the
swap chain's scaling (it prints which ones the surface takes, from
`crgpu_surface_get_present_scalings`, and stops if the one asked for
isn't among them), and a window of another size than the 1280x720 back
buffers, which the compositor then shows scaled. On macOS SDL's Metal view
sizes the drawable from the window, so a back buffer never lags a resized
window there. `--help` lists the framework's options.

## Deviations

None in what is drawn. Like every sample here it keeps two frames in
flight (`--frames-in-flight`), and its window can be resized; the
original waits for the GPU every frame (Microsoft's HelloFrameBuffering is
the one that doesn't).

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-11-30. `../../run_all.sh` compares
each capture with it.
