# HelloFrameBuffering

Microsoft's [`D3D12HelloWorld/HelloFrameBuffering`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloFrameBuffering)
over Carrottus GPU: HelloTriangle's triangle, with the CPU recording a
frame while the GPU still runs the one before.

![The reference capture: the triangle, red at the apex, green at the bottom right, blue at the bottom left, on dark blue](reference/vulkan-radv.png)

## What it shows

Frames in flight. Microsoft's sample keeps a command allocator and a fence
value a frame (`FrameCount`, 2) and, in `MoveToNextFrame`, waits only
for the frame whose allocator it is about to reuse. Every sample in this
repository works that way, so the loop is the framework's
(`Framework/sample_framework.c`, `wait_slot` and `render_frame`), as
Microsoft's `DXSample` would hold it if every one of their samples
buffered frames:

- a command allocator and a command list a frame slot;
- one `crgpu_fence`, a counter, signalled to a higher value by every
  submission (`crgpu_submit_desc::signal_fence_value`), the value kept
  for the slot;
- before a slot's allocator is reset (`crgpu_command_allocator_reset`),
  `crgpu_fence_wait` for the value its last submission signalled; before
  a resize or at the end, a wait for the last value of all.

What it means for a sample's own resources is in `main.c`: a frame
rewrites only what is indexed by its slot (`sample_frame::index`), since
the GPU may still read the others'. This triangle rewrites nothing, so its
buffer and pipeline serve every slot, as the original's do.

Carrottus calls, beside the framework's: as HelloTriangle's
(`crgpu_buffer_create`, `_map`/`_flush`/`_unmap`,
`crgpu_command_list_set_vertex_buffers`, `crgpu_graphics_pipeline_create`, the
barrier, the pass and the draw); the framework's frame loop adds
`crgpu_fence_create`, `crgpu_fence_wait`, `crgpu_command_allocator_reset`
and `crgpu_command_queue_submit` with a signal value.

## Running

```
HelloFrameBuffering [--device N] [--frames N] [--capture PATH] [--frames-in-flight N] [--window WxH]
```

`--frames-in-flight 1` waits for each frame before the next, as
HelloTriangle's original does; 2 is the original's `FrameCount`; 3 one
more. The picture is the same at each (checked byte for byte).

## Deviations

None in what is drawn. The frame loop the original shows in its own class
is the framework's here, shared by every sample (card S81's framework);
`main.c` says where. Its window can be resized.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-12-01: byte for byte HelloTriangle's,
as the original's screenshot is (Microsoft's `D3D12HelloWorlds.png`).
`../../run_all.sh` compares each capture with it.
