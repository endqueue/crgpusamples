# HelloWindow

Microsoft's [`D3D12HelloWorld/HelloWindow`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloWindow)
over Carrottus GPU: a window cleared to the original's dark blue and
presented, nothing drawn.

![The reference capture: the whole window dark blue](reference/vulkan-radv.png)

## What it shows

The smallest correct frame: the back buffer moved into a colour
attachment, cleared, and handed back to the swap chain. Carrottus GPU has
no call of its own for D3D12's `ClearRenderTargetView`: a clear is the
load operation of a pass that begins on the image
(`CRGPU_LOAD_OP_CLEAR`), as Vulkan's and Metal's are, so the frame is a
pass with nothing in it.

Carrottus calls, beside the framework's (`Framework/`: the instance,
device, swap chain and frames in flight):
`crgpu_command_list_image_barrier_view`,
`crgpu_command_list_begin_rendering`/`_end_rendering`. The device is made
with a descriptor budget of 0: the sample binds nothing.

## Running

```
HelloWindow [--device N] [--frames N] [--capture PATH] [--frames-in-flight N] [--window WxH]
```

`--help` lists the framework's options.

## Deviations

None in what is drawn. The original waits for the GPU at the end of every
frame (its `WaitForPreviousFrame`, "not best practice", it says); like
every sample here this one keeps two frames in flight
(`--frames-in-flight`), which HelloFrameBuffering is about. Its window
can be resized.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-12-01: every pixel (0, 51, 102), the
original's clear colour (0, 0.2, 0.4). `../../run_all.sh` compares each
capture with it.
