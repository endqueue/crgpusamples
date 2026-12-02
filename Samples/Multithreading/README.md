# Multithreading

Microsoft's [`D3D12Multithreading`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Multithreading/src) over Carrottus
GPU: Microsoft's SquidRoom scene, 1,025 draws and 74 textures, drawn twice
a frame (a shadow map from the first of three moving spot lights, then the
lit scene), its command lists recorded on three threads at once.

![The reference capture of the still variant: the room with its brick walls lit, the squid in its tank on a cart in the middle, the cart's shadow on the tiled floor](reference/vulkan-radv-still.png)

## What it shows

- **Command lists recorded on threads.** Three worker threads of the
  sample's own (`SDL_CreateThread`) each record every third draw of both
  passes, into a shadow list and a scene list, each from an allocator of
  its own, a set of them a frame in flight. The main thread lets them
  begin, records the lists around theirs meanwhile (the clears, and the
  shadow map's barrier between the passes), and waits for them.
- **One submission:** the clears, the three shadow lists, the barrier, the
  three scene lists, and the framework's own list last, in that order, in
  one `crgpu_command_queue_submit` (the framework's
  `sample_frame::lists_before`).
- **Carrottus GPU's threading rule** (`crgpu.h`, "Threads"): every object
  is used by one caller at a time. Each worker uses its own allocators and
  lists only; the pipelines, descriptor sets, buffers and images are
  shared and only read by the recording. Run under ThreadSanitizer with
  no report.
- **A shadow map:** a depth image rendered from the first light, then
  sampled by the scene pass (`CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY`) with
  2x2 percentage-closer filtering; a depth-only pipeline (no colour
  attachment).
- **The scene's textures as BC1** (`CRGPU_FEATURE_TEXTURE_COMPRESSION_BC`
  required: the sample exits 77 without it), a set of two a draw (its
  diffuse and normal maps), bound per draw.

The title shows the CPU's milliseconds a frame spent recording, averaged
over 200 frames, as the original's. Left and Right turn the camera round
the room, Up and Down tilt it; Space stops and starts the lights.

Carrottus calls, beside the framework's: `crgpu_command_allocator_create`
and `crgpu_command_list_create` (eight lists a frame slot), used on
threads; `crgpu_image_create` of BC1 and R8G8B8A8 textures and D32 depth
images (one sampled), `crgpu_command_list_copy_buffer_to_image`,
`crgpu_sampler_create` (wrapping and linear; clamping and nearest),
three set layouts, a set for each of the 38 diffuse textures the draws
name and two a frame slot, two graphics pipelines (one with no colour
attachment), `crgpu_command_list_begin_rendering` with loaded attachments
and with clears and no draw, `crgpu_command_list_draw_indexed` with a base
vertex, descriptor sets bound at set 1 alone.

## Running

```
Multithreading [--device N] [--frames N] [--capture PATH] [--frames-in-flight N]
               [--single-threaded] [--script still]
```

`--single-threaded` records every list on the main thread (the original's
`SINGLETHREADED` switch); its picture is byte for byte the threaded one's.
`--script still` has the sample press Space at frame 10 (the framework's
`sample_push_scripted_key`), so the lights stop near where they start.

## Deviations

- One submission a frame. The original submits the shadow lists as soon
  as they are recorded and the rest after, so the GPU starts on them
  sooner.
- The shadow pipeline has an empty fragment shader where the original's
  has none: a Carrottus gap, no pipeline without a fragment stage
  (`CR_RESULT_GPU_VERTEX_AND_FRAGMENT_SHADER_REQUIRED`; a draft for it is
  listed for this run's Part 7). The picture is the same.
- Each pass is a render pass of its own in its own list, begun with its
  attachments loaded; the clears are a pass with no draw in the first
  list. The original sets its render targets in each list and clears with
  `ClearRenderTargetView` and `ClearDepthStencilView`.
- The shadow map is cleared every frame from an undefined layout, where
  the original moves it back to depth writing at each frame's end.
- The window is the original's 1280x720 and isn't resizable, as the
  original's isn't: the shadow map is the window's size, which the
  shader's filter has as a constant.
- A draw's normal map is the texture after its diffuse one, as the
  original's descriptor table reads it (two descriptors from its diffuse
  index; the table's `NormalTextureIndex` is unused there too).
- The textures' wrapping sampler and the shadow map's clamping one are
  descriptors in the frame's set, where the original's are in a sampler
  heap; Carrottus GPU has no static sampler yet (card S7's shape).

## The scene

`SquidRoom.bin` (43,020,292 bytes, SHA-256
`02c3d5421b4d4714971bd34e5416e9de619f993510da4c66192b15653858e0aa`) is
Microsoft's, from the original's folder at commit
[`68a2b1e`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Multithreading/src),
under its MIT licence (`../../LICENSE`); `squidroom.h` is its
`SquidRoom.h` written again as C, the numbers unchanged. It is past the
repository's asset limits (10 MB a file), committed by the maintainer's
exception for this one file. Every range in the tables is checked against
the file, and every draw against the vertex and index data, before
anything is read; a short or broken file is refused by name.

## References

From 300 frames on an AMD Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora
43, 2026-12-01, each looked at beside the original's screenshot
(`D3D12Multithreading.png`: the room from the same place, its back wall
lit, the squid's tank on the cart):

- `reference/vulkan-radv.png`: the default, the lights turned 10 radians
  each way by frame 300, so the back wall is in shade and the light falls
  on the walls to either side.
- `reference/vulkan-radv-still.png` (`--script still`): the lights
  stopped at frame 10, near the camera: the back wall and the squid lit,
  the cart's shadow on the floor before it, as the original's screenshot.

`../../run_all.sh` runs the two (`runs.txt`) and compares each capture
with its reference.
