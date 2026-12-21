# nBodyGravity

Microsoft's [`D3D12nBodyGravity`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12nBodyGravity/src) over Carrottus
GPU: an n-body gravity simulation of 10,000 particles in two clouds
falling into each other, simulated on a compute queue beside the direct
queue that draws them.

![The reference capture: two glowing yellow-white clouds merging in the middle, red particles scattered round them on dark blue](reference/vulkan-radv.png)

## What it shows

- **Asynchronous compute:** a device made with a compute queue beside its
  direct queue (`crgpu_device_desc::compute_queue_count`,
  `crgpu_command_queue_get(..., CRGPU_COMMAND_LIST_TYPE_COMPUTE, ...)`), and
  `COMPUTE` command lists recorded and submitted to it.
- **Two particle buffers, ping-ponged:** each step reads one and writes the
  other; the frames draw the one written last.
- **Shared between the two kinds of queue:** both particle buffers are
  created with a `crgpu_resource_queue_kinds_desc` naming DIRECT and
  COMPUTE (card S94): on Vulkan they are `VK_SHARING_MODE_CONCURRENT` where
  the two kinds come from different families (RADV's), with no ownership
  transfer; without it their contents on the second queue would be
  undefined there.
- **Synchronization across queues, two ways:**
  - Interactive, the original's form: a thread of the sample's own
    (`SDL_CreateThread`) steps the simulation as fast as the GPU takes it,
    signalling a fence of its own and waiting for it after each step, as
    the original's compute thread does. Before it writes a buffer, it
    waits on the CPU for the last frame that drew it to finish
    (`sample_frame_fence()`, which `crgpu_fence_wait` may wait on from
    another thread); each frame draws whichever buffer the last finished
    step wrote. The title says "asynchronous compute".
  - Under `--frames` or `--capture`: exactly one step a frame, so a run's
    picture is always the same. Each step's submission waits on a binary
    semaphore the last frame signalled (that frame drew the buffer the step
    now writes) and signals one the frame waits on at the vertex input
    stage (`crgpu_submit_desc::wait_semaphores`, `signal_semaphores`; the
    frame's through the framework's `sample_frame::wait_semaphores`). The
    title says "one step a frame".
- **Buffer states:** both buffers out of `COMMON` into `UNORDERED_ACCESS`
  for a step, the one drawn out of `COMMON` into `VERTEX_BUFFER` for a
  frame (`crgpu_buffer_barrier`: every buffer is back in `COMMON` at the
  start of a submission).

The camera is the framework's `SimpleCamera` (WASD and the arrow keys, or
the mouse dragged with its left button), at the original's start and
speed.

Carrottus calls, beside the framework's: `crgpu_command_queue_get` for the
compute queue, `crgpu_command_allocator_create` and
`crgpu_command_list_create` of `CRGPU_COMMAND_LIST_TYPE_COMPUTE`,
`crgpu_command_queue_submit` with semaphores or a fence,
`crgpu_semaphore_create`, `crgpu_fence_create` and `crgpu_fence_wait` (on
another thread), `crgpu_command_list_copy_buffer` (the upload), buffer
barriers, a compute pipeline over storage buffers, an instanced draw from
a per-instance vertex buffer, additive blending.

## Running

```
nBodyGravity [--device N] [--frames N] [--capture PATH] [--frames-in-flight N] [--window WxH]
             [--async] [--no-simulation]
```

`--async` keeps the interactive form (the simulation thread) under
`--frames`, so it can be run under the validation layers; its picture
depends on how many steps ran and isn't compared. `--no-simulation` draws
the particles where they start, with no step: the "feature off" capture,
which fails against the reference (42% of the pixels differ).

## Deviations

- Each particle is a quad of two triangles drawn as an instance of six
  vertices, the particle buffer bound as a per-instance vertex buffer. The
  original draws a point a particle and makes the quad in a geometry
  shader, which Metal has none of (`CRGPU_EXT_GEOMETRY_SHADER` is 0
  there); and a vertex shader reading a storage buffer needs, on Vulkan,
  either a read-only declaration, which Slang's byte-address buffers don't
  give, or a feature (`vertexPipelineStoresAndAtomics`).
- The particle buffers are byte-address storage buffers (a storage
  buffer's view is raw on D3D12), 32 bytes a particle, padded with zeroed
  particles to a whole number of the shader's 128-particle tiles. The
  original's last tile reads past its structured buffers' end, which D3D12
  defines as 0 and Vulkan and Metal don't define at all; the shader takes
  the padding's pull back out, as the original does its phantoms'.
- The interactive form waits on the CPU where the original makes the GPU
  wait (`ID3D12CommandQueue::Wait` on a fence): Carrottus GPU's queues
  wait on binary semaphores, each signalled once and waited on once,
  which steps and frames that don't pair one to one can't use.
- The particles' colour is a constant of the vertex shader, not a vertex
  buffer of one colour repeated 10,000 times.
- Random numbers from the framework's generator (`sample_random.h`), seeded
  0 for each cloud, as the original calls `srand(0)` for each, so the two
  clouds have the same shape.
- No depth attachment: the original's pipeline names one with depth off.
- A gap found, not worked around: a buffer written on the compute queue and
  read on the direct queue is, on Vulkan, used by two queue families
  (RADV's compute queue has a family of its own), and Carrottus GPU makes
  every buffer `VK_SHARING_MODE_EXCLUSIVE` with no ownership transfer, so
  Vulkan doesn't define its contents on the other family. `crgpu.h` says
  nothing about using a resource on more than one queue; D3D12 and Metal
  allow it. RADV draws it right and the layers are silent; the shape is a
  Carrottus draft (`crgpusamples_01` run, Part 7).

## References

From 300 frames (300 steps) on an AMD Radeon RX 7800 XT (RADV, Mesa
25.3.6), Fedora 43, 2026-12-01, looked at beside the original's screenshot
(`D3D12nBodyGravity.png`: a yellow-white core in a cloud of red
particles):

- `reference/vulkan-radv.png`: the two clouds halfway into each other, two
  yellow-white cores side by side in the middle, orange and red particles
  round them, the scattered ones reddest (the least pulled) and those
  nearest the camera drawn largest.

`../../run_all.sh` runs it and compares the capture with its reference.
