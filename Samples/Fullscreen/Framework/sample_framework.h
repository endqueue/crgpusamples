//
// The samples' framework: what every sample repeats, as Microsoft's
// DXSample, Win32Application and DXSampleHelper are for theirs, in plain C
// over SDL3 and Carrottus GPU.
//
// One source, crgpusamples/Framework/, copied into each sample's own
// Framework/ folder by sync_framework.sh, so a sample folder builds and
// reads on its own. A copy is never edited in place: check_framework.sh and
// the configure step fail when one differs.
//
// What it does for a sample: the window (resizable, minimised, borderless
// fullscreen by Alt+Enter), the arguments every sample takes, the adapter
// chosen by the features the sample asks for, the device and its queues,
// the swap chain (made again when the window's size in pixels changes),
// frames in flight (an allocator, a command list and a fence value a
// frame), a step timer and frames a second in the title, and the capture
// (--capture). What a sample demonstrates - its barriers, its passes, its
// resources - stays in the sample's own files: the framework hands it an
// open command list and the back buffer and submits what it records.
//

#ifndef SAMPLE_FRAMEWORK_H
#define SAMPLE_FRAMEWORK_H

#include <SDL3/SDL.h>
#include <crgpu.h>
#include <stdbool.h>
#include <stdint.h>

#include "sample_shader.h"

// The most frames a sample may keep in flight (--frames-in-flight 1 to 3).
// A sample sizes its per-frame arrays by it and indexes them by
// sample_frame::index.
#define SAMPLE_MAX_FRAMES_IN_FLIGHT 3

// The most semaphores of its own a frame's submission waits on, and signals
// (sample_frame::wait_semaphores, ::signal_semaphores).
#define SAMPLE_MAX_FRAME_SEMAPHORES 4

// The most command lists of its own a frame submits before its own list
// (sample_frame::lists_before).
#define SAMPLE_MAX_FRAME_LISTS 16

// What a sample's process exits with.
#define SAMPLE_EXIT_SUCCESS 0
// A failure: a Carrottus call refused, a file missing, a check failed.
#define SAMPLE_EXIT_FAILURE 1
// The arguments were wrong; the usage was printed.
#define SAMPLE_EXIT_USAGE 2
// Under --frames or --capture the window stayed minimised, hidden or
// occluded for longer than the framework waits (SAMPLE_HIDDEN_WAIT_MS), so
// the run is "not run", not a failure and not a pass.
#define SAMPLE_EXIT_WINDOW_HIDDEN 3
// No adapter has a feature the sample needs (or the one named by --device
// lacks it): refused, as carrottus' tests skip.
#define SAMPLE_EXIT_FEATURE_MISSING 77

// How long a --frames or --capture run waits for a hidden window to come
// back before it exits with SAMPLE_EXIT_WINDOW_HIDDEN.
#define SAMPLE_HIDDEN_WAIT_MS 10000

// The fixed step of --frames and --capture, in seconds: time is the frame
// number times this, never the clock.
#define SAMPLE_FIXED_STEP (1.0 / 60.0)

typedef struct sample_app sample_app;

// One frame, handed to sample_callbacks::render.
typedef struct sample_frame {
	// Which frame slot this is, below sample_frames_in_flight(): the index of
	// the sample's per-frame resources this frame may rewrite. The GPU has
	// finished the last frame that used it.
	uint32_t index;
	// Frames rendered before this one.
	uint64_t number;
	// Open, recording, from this slot's allocator (reset this frame). The
	// framework ends and submits it.
	crgpu_command_list cmd;
	// The back buffer this frame renders into, in CRGPU_IMAGE_LAYOUT_UNDEFINED
	// at the start of the frame (its contents need not be kept).
	crgpu_image_view back_buffer;
	// The back buffer's size in pixels.
	uint32_t width;
	uint32_t height;
	// The layout the sample left the back buffer in: set by render. The
	// framework moves it from there to PRESENT_SRC (through TRANSFER_SRC on a
	// frame it captures).
	CRGPU_IMAGE_LAYOUT back_buffer_layout;
	// The value this frame's submission signals sample_frame_fence() to once
	// it has run: what another thread of the sample waits for before it
	// writes something this frame reads.
	uint64_t fence_value;
	// Semaphores of the sample's own the frame's submission waits on (each
	// at its stage mask, a CRGPU_PIPELINE_STAGE mask) and signals, beside
	// the swap chain's: work the sample submitted to another queue that this
	// frame reads, or that waits for this frame. Set by render; none by
	// default. Each one signalled is waited on once, as binary semaphores
	// are.
	crgpu_semaphore wait_semaphores[SAMPLE_MAX_FRAME_SEMAPHORES];
	uint32_t wait_stage_masks[SAMPLE_MAX_FRAME_SEMAPHORES];
	uint32_t wait_semaphore_count;
	crgpu_semaphore signal_semaphores[SAMPLE_MAX_FRAME_SEMAPHORES];
	uint32_t signal_semaphore_count;
	// Command lists of the sample's own, closed, submitted in this order
	// before `cmd` in the frame's one submission (so after the swap chain's
	// image is acquired, and before the framework's last barriers on the
	// back buffer, which it records into `cmd`): what a sample records on
	// threads of its own. Set by render; none by default.
	crgpu_command_list lists_before[SAMPLE_MAX_FRAME_LISTS];
	uint32_t list_before_count;
} sample_frame;

// What a sample is, given to sample_run. Zero what doesn't apply.
typedef struct sample_desc {
	// The window's title and the instance's application name.
	const char *name;
	// The window's size, and the back buffers', unless --window says
	// otherwise.
	uint32_t width;
	uint32_t height;
	// Whether the back buffers follow the window's size. A sample whose
	// original is fixed size says false: its back buffers stay `width` by
	// `height` and the compositor shows them by --scaling.
	bool resizable;
	// Every feature the device is created with. CRGPU_FEATURE_PRESENT is
	// added by the framework. The adapter is the first that has all of them,
	// or the one --device names.
	CRGPU_FEATURES required_features;
	// Features the device is created with where the adapter has them, not
	// used to choose it: the sample reads sample_device_features and runs
	// without them where they're missing.
	CRGPU_FEATURES optional_features;
	// The device's descriptor budget (crgpu_device_desc).
	uint32_t max_descriptors;
	uint32_t max_samplers;
	// A bindless sample's: max_descriptors is the sample's own pools, and the
	// device's budget is that plus the adapter's bindless table (the three
	// counts of CRGPU_BINDLESS_LIMITS), which comes out of the same budget.
	// Only where CRGPU_EXT_BINDLESS is 1.
	bool budget_bindless_table;
	// Queues beside the one direct queue.
	uint32_t compute_queue_count;
	uint32_t copy_queue_count;
	// The back buffers' format: B8G8R8A8_UNORM or R8G8B8A8_UNORM (or their
	// _SRGB forms), the ones the capture reads.
	CRGPU_FORMAT back_buffer_format;
	// Usages the back buffers need beyond a colour attachment
	// (crgpu_swap_chain_desc::usage); the capture adds TRANSFER_SRC.
	CRGPU_IMAGE_USAGE back_buffer_usage;
	// The sample's own arguments, after the framework's, for the usage text:
	// one line each, e.g. "  --mode hello|lighting  what is traced\n".
	const char *usage;
} sample_desc;

// What the framework calls. Each takes the `user` pointer given to
// sample_run. Only render is required.
typedef struct sample_callbacks {
	// One of the sample's own arguments, at argv[*i]: consumes what it takes
	// by advancing *i past its last word, and returns true; false if it isn't
	// one, or is malformed (the sample prints why).
	bool (*parse_argument)(void *user, int argc, char **argv, int *i);
	// After the device and the first swap chain exist. False stops the run.
	bool (*init)(sample_app *app, void *user);
	// After a swap chain is made again at a new size (not after the first:
	// init reads the size), with no frame in flight. False stops the run.
	bool (*resize)(sample_app *app, void *user, uint32_t width, uint32_t height);
	// Once a frame, before render: `time` is seconds since the start and
	// `delta` since the last update (the fixed step under --frames and
	// --capture).
	void (*update)(sample_app *app, void *user, double time, double delta);
	// Records the frame into frame->cmd, and sets frame->back_buffer_layout.
	// False stops the run.
	bool (*render)(sample_app *app, void *user, sample_frame *frame);
	// A key went down or up (repeats included), after the framework's own
	// (Escape closes, Alt+Enter toggles fullscreen).
	void (*key)(sample_app *app, void *user, const SDL_KeyboardEvent *event);
	// The mouse moved, or a button went down or up.
	void (*mouse)(sample_app *app, void *user, const SDL_Event *event);
	// With no frame in flight, before the device goes. Destroys what init
	// and the frames made; it may run after a failed init, so it takes NULL
	// handles.
	void (*destroy)(sample_app *app, void *user);
} sample_callbacks;

// Runs a sample: parses the arguments, makes everything, loops until the
// window is closed or --frames are done, and cleans up. Returns the exit
// code (SAMPLE_EXIT_*).
int sample_run(const sample_desc *desc, const sample_callbacks *callbacks, void *user, int argc, char **argv);

// What the sample's callbacks read.
crgpu_instance sample_instance(const sample_app *app);
crgpu_adapter sample_adapter(const sample_app *app);
crgpu_device sample_device(const sample_app *app);
// The direct queue every frame is submitted to.
crgpu_command_queue sample_direct_queue(const sample_app *app);
// The fence every frame's submission signals, to sample_frame::fence_value.
// Another thread of the sample may wait on it (crgpu_fence_wait allows that);
// it is the framework's, never signalled by the sample.
crgpu_fence sample_frame_fence(const sample_app *app);
// The adapter's properties, read once.
const CRGPU_ADAPTER_PROPERTIES *sample_adapter_properties(const sample_app *app);
// The features the device was created with: the required ones and the
// optional ones the adapter has.
CRGPU_FEATURES sample_device_features(const sample_app *app);
// The one shader format the adapter takes.
CRGPU_SHADER_FORMAT sample_shader_format(const sample_app *app);
SDL_Window *sample_window(const sample_app *app);
CRGPU_FORMAT sample_back_buffer_format(const sample_app *app);
// The back buffers' size now.
uint32_t sample_width(const sample_app *app);
uint32_t sample_height(const sample_app *app);
// The frames kept in flight (--frames-in-flight, 2 by default).
uint32_t sample_frames_in_flight(const sample_app *app);
// Whether the run is deterministic: --frames or --capture given (the fixed
// step, no input).
bool sample_is_deterministic(const sample_app *app);
// Toggles borderless fullscreen (SDL's desktop mode); Alt+Enter does it,
// and a sample whose original takes Space calls it too. In a deterministic
// run it waits for the compositor to apply it (SDL_SyncWindow), so the
// frames after it are drawn at the new size.
void sample_toggle_fullscreen(sample_app *app);
// Pushes a key press and release into the window's own event queue
// (SDL_PushEvent), marked as scripted, so a sample can test its keys
// unattended: a deterministic run ignores every real key, but not these,
// which reach the framework's keys (Escape, Alt+Enter) and the sample's
// `key` callback as a real key would, at the next frame's events. Nothing
// is sent to any other window. False, printed, if SDL refused the event.
bool sample_push_scripted_key(sample_app *app, SDL_Keycode key, SDL_Keymod mod);
// Sets a line shown in the title after the sample's name and the frames a
// second; NULL for none. Copied.
void sample_set_title_detail(sample_app *app, const char *detail);
// Waits until the GPU has finished every frame in flight; for a sample that
// rewrites something every frame uses (a resize does this itself).
bool sample_wait_idle(sample_app *app);

// Work done once, before the first frame (uploads): a command list of its
// own, open and recording, from an allocator of its own. Ended, submitted
// to the direct queue and waited for by sample_one_time_submit, which
// destroys both; one at a time. False, printed, on failure.
bool sample_one_time_begin(sample_app *app, crgpu_command_list *out_cmd);
// Ends `cmd`, submits it, waits for the queue, and destroys it and its
// allocator, whether or not it succeeded. False, printed, on failure.
bool sample_one_time_submit(sample_app *app, crgpu_command_list cmd);

// A shader module made from the embedded code in the adapter's format
// (sample_shader.h); NULL, printed, on failure.
crgpu_shader_module sample_create_shader_module(sample_app *app, const sample_shader *shader, CRGPU_SHADER_STAGE stage, uint32_t workgroup_x,
                                                uint32_t workgroup_y, uint32_t workgroup_z);

// A buffer a frame: what a sample rewrites each frame (constants, per-draw
// data), so a frame never writes what the GPU still reads for another.
// UPLOAD memory, mapped for its life.
typedef struct sample_per_frame_buffer {
	crgpu_buffer buffers[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	void *mapped[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	uint64_t size;
	uint32_t count;
} sample_per_frame_buffer;

// One buffer a frame in flight, each `size` bytes of `usage`, mapped. False,
// printed, on failure, with whatever was made destroyed.
bool sample_per_frame_buffer_create(sample_app *app, CRGPU_BUFFER_USAGE usage, uint64_t size, const char *debug_name,
                                    sample_per_frame_buffer *out_buffer);
// Writes `size` bytes at `offset` into the frame's buffer and flushes them.
void sample_per_frame_buffer_write(sample_per_frame_buffer *buffer, const sample_frame *frame, uint64_t offset, const void *data,
                                   uint64_t size);
// The frame's buffer.
crgpu_buffer sample_per_frame_buffer_get(const sample_per_frame_buffer *buffer, const sample_frame *frame);
// Unmaps and destroys them; takes a zeroed one.
void sample_per_frame_buffer_destroy(sample_per_frame_buffer *buffer);

#endif
