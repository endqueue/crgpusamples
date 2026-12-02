# Fullscreen

Microsoft's [`D3D12Fullscreen`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Fullscreen/src) over Carrottus
GPU: a thin white bar crossing a scene drawn at a resolution of its own,
scaled into a window that can be resized, minimised and made full screen.

![The reference capture: the dark blue scene filling the window, the white bar just right of the middle](reference/vulkan-radv.png)

## What it shows

- **The window's life:** the swap chain made again whenever the window's
  size in pixels changes (the framework: on
  `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED`, with nothing in flight), nothing
  presented while it is minimised or hidden, and borderless full screen by
  Space (the original's key) or Alt+Enter.
- **A scene at its own resolution:** the bar is drawn into an image of the
  scene's resolution (800x600 to 3840x2160; Left and Right step through
  the original's eight, starting at 1280x720), which a second pass samples
  into the back buffer inside the largest viewport of the scene's aspect,
  the rest cleared black: the original's letterbox and pillarbox. A new
  resolution waits for the GPU, then makes the image, its view and the
  post pass's descriptor set again.

The title shows "( W x H ) scaled to ( w x h )", as the original's.

Carrottus calls, beside the framework's: `crgpu_image_create` (a colour
attachment that is sampled), `crgpu_image_view_create`,
`crgpu_sampler_create`, descriptor set layouts, a pool and sets (a
uniform buffer a frame slot; the image and sampler),
`crgpu_device_update_descriptor_sets`, two pipelines over triangle strips,
`crgpu_command_list_image_barrier` between the passes,
`crgpu_command_list_begin_rendering` twice a frame, viewports and scissors
that aren't the whole target.

## Running

```
Fullscreen [--device N] [--frames N] [--capture PATH] [--frames-in-flight N] [--window WxH]
           [--script resolution|fullscreen]
```

`--script` has the sample press its own keys, for `run_all.sh`: the
framework's `sample_push_scripted_key` puts them in the sample's own
window's event queue (no other window is touched), and they pass where a
`--frames` run ignores real input. `resolution` presses Left twice at
frames 10 and 11 (1280x720 to 800x600); `fullscreen` presses Space at
frame 10, checks at frame 100 that the window is full screen with back
buffers of the display's size (it exits 1 otherwise), presses Space again at
frame 150, and checks at frame 250 that it is back at 1280x720.

## Deviations

- Full screen is borderless (SDL's desktop mode). The original's
  `SetFullscreenState` is DXGI's exclusive full screen, which no other API
  has; the original takes the borderless path itself where tearing is
  supported.
- The post pass's sampler clamps to the edge where the original's static
  sampler has a transparent black border. A gap: `crgpu_sampler_desc` has
  no border colour, and Carrottus GPU no static sampler (card S7's shape,
  a draft waiting). Its coordinates stay within [0, 1], so the picture is
  the same.
- The bar moves 0.0001 of clip space a frame, as the original's
  `OnUpdate`; under `--frames` a frame is the fixed step, so at frame 300
  it stands at 0.03, just right of the middle.

## References

From 300 frames on an AMD Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43,
one display at 1920x1080, 2026-12-01, each looked at beside the
original's screenshot (`D3D12Fullscreen.png`: the bar near the middle of a
letterboxed scene):

- `reference/vulkan-radv.png`: the default, the scene at 1280x720 filling
  the window, the bar 20 pixels wide at x 649 to 668.
- `reference/vulkan-radv-resolution.png` (`--script resolution`): the
  scene at 800x600, pillarboxed into x 160 to 1119, black either side, the
  bar scaled to 24 pixels with filtered edges.
- `reference/vulkan-radv-fullscreen.png` (`--script fullscreen`): byte for
  byte the default, after two swap chains made again (1920x1080 full
  screen, then 1280x720).

`../../run_all.sh` runs the three (`runs.txt`) and compares each capture
with its reference.
