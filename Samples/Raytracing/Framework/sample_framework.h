//
// The samples' framework: what every sample repeats, as Microsoft's
// DXSample, Win32Application and DXSampleHelper are for theirs, in plain C
// over Carrottus GPU.
//
// One source, crgpusamples/Framework/, copied into each sample's own
// Framework/ folder by sync_framework.sh, so a sample folder builds and
// reads on its own. A copy is never edited in place: check_framework.sh and
// the configure step fail when one differs.
//
// Two halves, as Microsoft's DXSample and Win32Application (card S122,
// SAMPLES_TODO.md M7):
// - The sample's side: what a sample is (sample_desc), what the framework
//   calls (sample_callbacks), and the calls those make. Every name here is
//   the framework's: no SDL, no platform. A sample exports itself with
//   SAMPLE_ENTRY; its main() is a one-line wrapper the macro writes for the
//   desktop build.
// - The host's side: the calls a host drives, frame by frame
//   (sample_host_create, sample_host_frame, sample_host_resize, its input,
//   sample_host_destroy). sample_main() is the desktop's host over them, on
//   SDL3 (sample_sdl.c); an app is another (M7b), and a host may give no
//   surface at all, when the frames go to an image of the framework's own
//   (head-less: tests, the single binary's smoke run).
//
// What it does for a sample: the arguments every sample takes, the adapter
// chosen by the features the sample asks for (refused with a reason the
// host can show), the device and its queues, the swap chain (made again
// when the host's size changes), frames in flight (an allocator, a command
// list and a fence value a frame), a step timer and frames a second in the
// title, the capture (--capture), and the input in its own types (a key
// code, a pointer event). What a sample demonstrates - its barriers, its
// passes, its resources - stays in the sample's own files: the framework
// hands it an open command list and the back buffer and submits what it
// records.
//
// One sample is alive at a time in a process (the files' folder, below, is
// the process's).
//

#ifndef SAMPLE_FRAMEWORK_H
#define SAMPLE_FRAMEWORK_H

#include <crgpu.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sample_shader.h"
#include "sample_thread.h"

// The most frames a sample may keep in flight (--frames-in-flight 1 to 3).
// A sample sizes its per-frame arrays by it and indexes them by
// sample_frame::index.
#define SAMPLE_MAX_FRAMES_IN_FLIGHT 3

// The most fence values of its own a frame's submission waits on
// (sample_frame::wait_fences).
#define SAMPLE_MAX_FRAME_WAITS 4

// The most command lists of its own a frame submits before its own list
// (sample_frame::lists_before).
#define SAMPLE_MAX_FRAME_LISTS 16

// What a sample's process exits with, and what sample_host_create returns.
#define SAMPLE_EXIT_SUCCESS 0
// A failure: a Carrottus call refused, a file missing, a check failed.
#define SAMPLE_EXIT_FAILURE 1
// The arguments were wrong; the usage was printed.
#define SAMPLE_EXIT_USAGE 2
// Under --frames or --capture the window stayed minimised, hidden or
// occluded for longer than the desktop host waits (SAMPLE_HIDDEN_WAIT_MS),
// so the run is "not run", not a failure and not a pass.
#define SAMPLE_EXIT_WINDOW_HIDDEN 3
// No adapter has a feature the sample needs (or the one named by --device
// lacks it), or the host lacks what the sample needs of it (desc->needs):
// refused, as carrottus' tests skip. The reason is written for the host.
#define SAMPLE_EXIT_FEATURE_MISSING 77

// How long a --frames or --capture run waits for a hidden window to come
// back before it exits with SAMPLE_EXIT_WINDOW_HIDDEN.
#define SAMPLE_HIDDEN_WAIT_MS 10000

// The fixed step of --frames and --capture, in seconds: time is the frame
// number times this, never the clock.
#define SAMPLE_FIXED_STEP (1.0 / 60.0)

// The longest reason sample_host_create writes, with its NUL.
#define SAMPLE_REASON_SIZE 256

typedef struct sample_app sample_app;

// ---------------------------------------------------------------------------
// Input, in the framework's own types
// ---------------------------------------------------------------------------

// A key, by the value Win32's virtual-key code gives it, as the originals'
// OnKeyDown(UINT8) reads them: a letter is its capital ('A' to 'Z'), a digit
// itself ('0' to '9'). By the key's meaning on the keyboard's layout, not
// its position. Only the keys a sample or the framework reads are named.
typedef uint32_t SAMPLE_KEY;
enum {
	SAMPLE_KEY_NONE      = 0x00,
	SAMPLE_KEY_RETURN    = 0x0D, // VK_RETURN
	SAMPLE_KEY_ESCAPE    = 0x1B, // VK_ESCAPE
	SAMPLE_KEY_SPACE     = 0x20, // VK_SPACE
	SAMPLE_KEY_LEFT      = 0x25, // VK_LEFT
	SAMPLE_KEY_UP        = 0x26, // VK_UP
	SAMPLE_KEY_RIGHT     = 0x27, // VK_RIGHT
	SAMPLE_KEY_DOWN      = 0x28, // VK_DOWN
	SAMPLE_KEY_0         = 0x30, // '0' to '9': SAMPLE_KEY_0 + n
	SAMPLE_KEY_A         = 0x41, // 'A' to 'Z': SAMPLE_KEY_A + n
	SAMPLE_KEY_C         = 0x43,
	SAMPLE_KEY_D         = 0x44,
	SAMPLE_KEY_G         = 0x47,
	SAMPLE_KEY_L         = 0x4C,
	SAMPLE_KEY_M         = 0x4D,
	SAMPLE_KEY_S         = 0x53,
	SAMPLE_KEY_W         = 0x57,
	SAMPLE_KEY_Z         = 0x5A,
	SAMPLE_KEY_ADD       = 0x6B, // VK_ADD: the keypad's +
	SAMPLE_KEY_SUBTRACT  = 0x6D, // VK_SUBTRACT: the keypad's -
	SAMPLE_KEY_OEM_PLUS  = 0xBB, // VK_OEM_PLUS: the =/+ key
	SAMPLE_KEY_OEM_MINUS = 0xBD, // VK_OEM_MINUS: the -/_ key
};

// Modifier keys held, a mask.
typedef uint32_t SAMPLE_MOD;
enum {
	SAMPLE_MOD_NONE    = 0,
	SAMPLE_MOD_SHIFT   = 1u << 0,
	SAMPLE_MOD_CONTROL = 1u << 1,
	SAMPLE_MOD_ALT     = 1u << 2,
};

// A key went down or up. Frozen: what a host sends and a sample reads.
typedef struct sample_key_event {
	SAMPLE_KEY key;
	SAMPLE_MOD mod;
	// Down, or up.
	bool down;
	// A repeat of a key held down.
	bool repeat;
	// Sent by sample_push_scripted_key, not by a person: the only keys a
	// deterministic run (--frames, --capture) takes.
	bool scripted;
} sample_key_event;

// What a pointer did.
typedef uint32_t SAMPLE_POINTER_EVENT_TYPE;
enum {
	SAMPLE_POINTER_DOWN = 1, // a button went down at (x, y)
	SAMPLE_POINTER_UP   = 2, // a button went up at (x, y)
	SAMPLE_POINTER_MOVE = 3, // moved to (x, y), by (dx, dy)
	// Not in Microsoft's (SAMPLES_TODO.md M7, rule 3): the camera turned by
	// (dx, dy) radians of yaw and pitch, from the host's gyro
	// (sample_host_look). Never sent in a deterministic run.
	SAMPLE_POINTER_LOOK = 4,
};

// Which button: the left is the one the camera drags with.
typedef uint32_t SAMPLE_BUTTON;
enum {
	SAMPLE_BUTTON_NONE   = 0,
	SAMPLE_BUTTON_LEFT   = 1,
	SAMPLE_BUTTON_MIDDLE = 2,
	SAMPLE_BUTTON_RIGHT  = 3,
};

// A pointer event. Frozen: what a host sends and a sample reads. Positions
// and moves are in the window's points, as the mouse's (a touch's, on a
// host with no mouse); LOOK's dx and dy are radians.
typedef struct sample_pointer_event {
	SAMPLE_POINTER_EVENT_TYPE type;
	SAMPLE_BUTTON button; // DOWN and UP; NONE otherwise
	float x;
	float y;
	float dx;
	float dy;
} sample_pointer_event;

// A key a sample reads, for the host to show: the desktop's --help lists
// them, an app's row of keys sends them. Frozen.
typedef struct sample_key_binding {
	SAMPLE_KEY key;
	SAMPLE_MOD mod;
	// What it does, a few words ("Toggle MSAA").
	const char *label;
} sample_key_binding;

// The camera's keys (sample_camera.h), as one list's entries: a sample with
// the camera puts these in its own list.
#define SAMPLE_CAMERA_KEY_BINDINGS                                                                                                          \
	{SAMPLE_KEY_W, SAMPLE_MOD_NONE, "Forward"}, {SAMPLE_KEY_S, SAMPLE_MOD_NONE, "Back"}, {SAMPLE_KEY_A, SAMPLE_MOD_NONE, "Left"},         \
	    {SAMPLE_KEY_D, SAMPLE_MOD_NONE, "Right"}, {SAMPLE_KEY_LEFT, SAMPLE_MOD_NONE, "Turn left"},                                        \
	    {SAMPLE_KEY_RIGHT, SAMPLE_MOD_NONE, "Turn right"}, {SAMPLE_KEY_UP, SAMPLE_MOD_NONE, "Look up"},                                   \
	    {SAMPLE_KEY_DOWN, SAMPLE_MOD_NONE, "Look down"}

// ---------------------------------------------------------------------------
// The sample's side
// ---------------------------------------------------------------------------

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
	// frame it captures; to TRANSFER_SRC alone with no surface).
	CRGPU_IMAGE_LAYOUT back_buffer_layout;
	// The value this frame's submission signals sample_frame_fence() to once
	// it has run: what another thread of the sample waits for before it
	// writes something this frame reads.
	uint64_t fence_value;
	// Fences of the sample's own the frame's submission waits on, each until
	// it reaches its value in wait_fence_values, beside the swap chain's
	// sync: work the sample submitted to another queue that this frame
	// reads. Set by render; none by default. Work on another queue that
	// waits for this frame waits on sample_frame_fence() at #fence_value.
	crgpu_fence wait_fences[SAMPLE_MAX_FRAME_WAITS];
	uint64_t wait_fence_values[SAMPLE_MAX_FRAME_WAITS];
	uint32_t wait_fence_count;
	// Command lists of the sample's own, closed, submitted in this order
	// before `cmd` in the frame's one submission (so after the swap chain's
	// image is acquired, and before the framework's last barriers on the
	// back buffer, which it records into `cmd`): what a sample records on
	// threads of its own. Set by render; none by default.
	crgpu_command_list lists_before[SAMPLE_MAX_FRAME_LISTS];
	uint32_t list_before_count;
} sample_frame;

// What a sample needs of its host beyond a surface (sample_desc::needs),
// a mask. A host without one refuses the sample with
// SAMPLE_EXIT_FEATURE_MISSING and the reason, as for a GPU feature
// (SAMPLES_TODO.md M7, rule 5).
typedef uint32_t SAMPLE_HOST_NEEDS;
enum {
	SAMPLE_HOST_NEEDS_NONE = 0,
	// A desktop window that goes full screen, and the display's mode
	// (sample_toggle_fullscreen, sample_is_fullscreen, sample_display_size).
	SAMPLE_HOST_NEEDS_FULLSCREEN = 1u << 0,
};

// What a sample is. Zero what doesn't apply.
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
	// added by the framework where the host gives a surface. The adapter is
	// the first that has all of them, or the one --device names.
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
	// The keys the sample reads (its key callback's), for the host to show;
	// borrowed for the sample's life. None: NULL and 0.
	const sample_key_binding *keys;
	uint32_t key_count;
	// Where a key acts only with some of the sample's arguments (a mode
	// whose original reads it, as Raytracing's procedural keys): beside
	// `keys`, key_count entries, each the arguments it acts with,
	// space-separated and in order ("--mode procedural"), or NULL for
	// always. NULL: every key always. A host shows a key only where
	// sample_host_key_active says so.
	const char *const *key_only_with;
	// What the sample needs of its host (SAMPLE_HOST_NEEDS_*).
	SAMPLE_HOST_NEEDS needs;
} sample_desc;

// What the framework calls. Each takes the `user` pointer the entry gave.
// Only render is required.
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
	void (*key)(sample_app *app, void *user, const sample_key_event *event);
	// A pointer moved, a button went down or up, or (the extension) the
	// camera's look turned.
	void (*mouse)(sample_app *app, void *user, const sample_pointer_event *event);
	// With no frame in flight, before the device goes. Destroys what init
	// and the frames made; it may run after a failed init, so it takes NULL
	// handles.
	void (*destroy)(sample_app *app, void *user);
} sample_callbacks;

// A sample, as its entry hands it to a host. Frozen.
typedef struct sample_entry {
	const sample_desc *desc;
	const sample_callbacks *callbacks;
	// The sample's state, passed to every callback; static in the entry
	// function and set to its starting values by each call of it, so a host
	// may run the sample again (one at a time). May be NULL.
	void *user;
} sample_entry;

// A sample's exported entry: fills *out with what the sample is and sets
// its state to its start. Returns SAMPLE_EXIT_SUCCESS.
typedef int (*sample_entry_fn)(sample_entry *out);

// The body of an entry ends with this: it writes the three into *out and
// returns SAMPLE_EXIT_SUCCESS.
int sample_entry_set(sample_entry *out, const sample_desc *desc, const sample_callbacks *callbacks, void *user);

// SAMPLE_ENTRY(Name) { ...; return sample_entry_set(sample_entry_out, &desc,
// &callbacks, &state); } defines the sample's exported entry,
// sample_entry_<Name>(sample_entry *sample_entry_out), and, unless the build
// defines SAMPLE_NO_MAIN (a binary holding every sample), the desktop's
// one-line main(): return sample_main(sample_entry_<Name>, argc, argv).
// The one place a sample names its main().
#ifdef SAMPLE_NO_MAIN
#define SAMPLE_ENTRY(name) int sample_entry_##name(sample_entry *sample_entry_out)
#else
#define SAMPLE_ENTRY(name)                                                                                                                   \
	int sample_entry_##name(sample_entry *sample_entry_out);                                                                                 \
	int main(int argc, char **argv) { return sample_main(sample_entry_##name, argc, argv); }                                                 \
	int sample_entry_##name(sample_entry *sample_entry_out)
#endif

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
CRGPU_FORMAT sample_back_buffer_format(const sample_app *app);
// The back buffers' size now.
uint32_t sample_width(const sample_app *app);
uint32_t sample_height(const sample_app *app);
// The frames kept in flight (--frames-in-flight, 2 by default).
uint32_t sample_frames_in_flight(const sample_app *app);
// Whether the run is deterministic: --frames or --capture given (the fixed
// step, no input but scripted keys).
bool sample_is_deterministic(const sample_app *app);

// A draw's or dispatch's result, which Carrottus GPU checks against what the
// list has bound (cards S55 and S56): true when it was recorded; otherwise
// [call] and the result printed, and false, for the sample's render to stop.
bool sample_recorded(CR_RESULT result, const char *call);
// Toggles borderless fullscreen (the host's; SDL's desktop mode on the
// desktop); Alt+Enter does it, and a sample whose original takes Space
// calls it too. In a deterministic run the host waits for the compositor to
// apply it, so the frames after it are drawn at the new size. Nothing on a
// host without SAMPLE_HOST_NEEDS_FULLSCREEN.
void sample_toggle_fullscreen(sample_app *app);
// Whether the window is full screen now, as the host reports it (false on a
// host without SAMPLE_HOST_NEEDS_FULLSCREEN).
bool sample_is_fullscreen(sample_app *app);
// The window's display's desktop mode in pixels. False, printed, where the
// host can't tell (or has no SAMPLE_HOST_NEEDS_FULLSCREEN).
bool sample_display_size(sample_app *app, uint32_t *out_width, uint32_t *out_height);
// Sends a key press and release to the sample, marked as scripted, so a
// sample can test its keys unattended: a deterministic run ignores every
// real key, but not these, which reach the framework's keys (Escape,
// Alt+Enter) and the sample's `key` callback as a real key would, at the
// next frame. Nothing is sent to any other window. False, printed, if the
// host refused it.
bool sample_push_scripted_key(sample_app *app, SAMPLE_KEY key, SAMPLE_MOD mod);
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

// ---------------------------------------------------------------------------
// The host's side
// ---------------------------------------------------------------------------

// What a host gives the framework. Zero what the host hasn't; every
// callback takes `user`.
typedef struct sample_host_desc {
	void *user;
	// The surface, one of three:
	// - create_surface: the host makes it on the framework's instance (the
	//   desktop's SDL host: crgpu_sdl3.h). False stops the run.
	// - window_handle (and display_handle where the platform needs one): as
	//   crgpu_surface_create() takes them (a CAMetalLayer* on Apple
	//   platforms), for a host that calls no Carrottus itself (an app).
	// - neither: no surface. The frames are drawn into an image of the
	//   framework's own at the desc's size, never presented
	//   (CRGPU_FEATURE_PRESENT not asked for), and still captured.
	bool (*create_surface)(void *user, crgpu_instance instance, crgpu_surface *out_surface);
	void *window_handle;
	void *display_handle;
	// The drawable's size in pixels now, at creation (the window's, for a
	// resizable sample without --scaling); 0 by 0 takes the desc's size.
	uint32_t width;
	uint32_t height;
	// The folder sample_file_read() reads from, ending in its separator
	// ("/"); NULL or empty: the working directory. Copied.
	const char *file_folder;
	// What the host has beyond a surface (SAMPLE_HOST_NEEDS_*). Its
	// callbacks below are given where it has them.
	SAMPLE_HOST_NEEDS has;
	// Sets the window's title; NULL where there is none.
	void (*set_title)(void *user, const char *title);
	// SAMPLE_HOST_NEEDS_FULLSCREEN's three: toggle the window between full
	// screen (borderless) and not, waiting for it to apply when `wait`;
	// whether it is full screen now; the display's desktop mode in pixels.
	void (*toggle_fullscreen)(void *user, bool wait);
	bool (*is_fullscreen)(void *user);
	bool (*display_size)(void *user, uint32_t *out_width, uint32_t *out_height);
	// Queues a scripted key press and release into the host's own events,
	// delivered back through sample_host_key with `scripted` set, so they
	// reach the sample in the order the host's events do. NULL: the
	// framework queues them itself and delivers them at the start of the
	// next sample_host_frame. False if refused.
	bool (*push_scripted_key)(void *user, SAMPLE_KEY key, SAMPLE_MOD mod);
} sample_host_desc;

// The framework's arguments, as parsed (sample_host_options): the host
// reads its own from here. Frozen.
typedef struct sample_options {
	// UINT32_MAX: the first adapter with every feature.
	uint32_t device_index;
	// 0: until the host stops.
	uint64_t frame_limit;
	const char *capture_path;
	const char *capture_selftest_path;
	bool resize_test;
	uint32_t frames_in_flight;
	// --window's, else the desc's.
	uint32_t window_width;
	uint32_t window_height;
	CRGPU_PRESENT_SCALING present_scaling;
	bool scaling_given;
	// The back buffers stay the desc's size whatever the window: a sample
	// that isn't resizable, or --scaling given.
	bool fixed_back_buffers;
} sample_options;

// Calls the entry and parses argv as sample_host_create does, into
// *out_options, for a host that needs them before it makes its window. Its
// paths point into argv, valid while argv is. The
// same returns and reason as sample_host_create's for the arguments.
int sample_host_parse(sample_entry_fn entry, int argc, char **argv, sample_options *out_options, char *reason, size_t reason_size);

// Whether the sample can run on the host, without making it: calls the
// entry, checks what the sample needs of the host (desc->needs) and, on an
// instance made and destroyed here, whether an adapter has every feature
// it needs (and presents, where the host gives a surface). No device is
// made. SAMPLE_EXIT_SUCCESS, or SAMPLE_EXIT_FEATURE_MISSING (or another
// SAMPLE_EXIT_*) with the reason written as sample_host_create writes it.
// For a host's list of samples (shown unavailable with the reason,
// SAMPLES_TODO.md M7, rule 5). Never while that sample is alive: the entry
// sets its state to its start.
int sample_host_check(sample_entry_fn entry, const sample_host_desc *host, char *reason, size_t reason_size);

// Creates the sample on the host: argv is borrowed for the call alone (what
// is kept of it is copied). Calls the entry, parses argv (argv[0]
// the program's name, the framework's arguments then the sample's), checks
// the host and the adapters for what the sample needs, makes the instance,
// the device, the surface and the swap chain (or the head-less image), and
// calls init. Returns SAMPLE_EXIT_SUCCESS with *out_app set, or another
// SAMPLE_EXIT_* with *out_app NULL and, when `reason` is given, a line for
// the person written into it (cut to reason_size, at most
// SAMPLE_REASON_SIZE): the usage, the feature missing, what failed.
// --capture-selftest runs here and returns its result, with no app.
int sample_host_create(sample_entry_fn entry, const sample_host_desc *host, int argc, char **argv, sample_app **out_app, char *reason,
                       size_t reason_size);

// What a frame came to.
typedef uint32_t SAMPLE_FRAME_RESULT;
enum {
	// Rendered and presented (captured, on --capture's last frame).
	SAMPLE_FRAME_DONE = 1,
	// Nothing to render into yet (a size of 0, a swap chain being made
	// again): call again after the host's next events.
	SAMPLE_FRAME_SKIPPED = 2,
	// Stopped: a callback returned false, or a Carrottus call failed
	// (printed). sample_host_destroy next.
	SAMPLE_FRAME_FAILED = 3,
	// --frames' last frame is done (and captured), or the sample asked to
	// close (Escape): sample_host_destroy next.
	SAMPLE_FRAME_FINISHED = 4,
};

// One frame: the scripted keys the framework queued, update and render,
// the submission and the present. `now_ns` is the host's clock in
// nanoseconds (a deterministic run steps by SAMPLE_FIXED_STEP instead).
SAMPLE_FRAME_RESULT sample_host_frame(sample_app *app, uint64_t now_ns);
// A deterministic frame captured to `capture_path` (NULL: not captured),
// whatever --frames says, and nothing else of sample_host_frame's (no
// scripted keys, no title): the desktop host's --resize-test, which
// captures the frame of its choosing.
SAMPLE_FRAME_RESULT sample_host_frame_captured(sample_app *app, const char *capture_path);
// The drawable's new size in pixels; the swap chain follows at the next
// frame (with no frame in flight). 0 by 0: nothing is rendered until the
// next size. Ignored for fixed back buffers.
void sample_host_resize(sample_app *app, uint32_t width, uint32_t height);
// A key: Escape asks to close, Alt+Enter toggles fullscreen, the rest go to
// the sample. Real keys are ignored in a deterministic run.
void sample_host_key(sample_app *app, const sample_key_event *event);
// A pointer event, for the sample (ignored in a deterministic run).
void sample_host_pointer(sample_app *app, const sample_pointer_event *event);
// Not in Microsoft's (SAMPLES_TODO.md M7, rule 3): the gyro look. The host
// turns its device's rotation into turns about the screen's own axes, as
// only it knows how the screen is held: `yaw` radians about the screen's up
// axis (positive turns the view left) and `pitch` about its right axis
// (positive turns it up), since the last call. Sent to the sample as one
// SAMPLE_POINTER_LOOK event; nothing when both are 0, and nothing in a
// deterministic run.
void sample_host_look(sample_app *app, float yaw, float pitch);
// The parsed arguments.
const sample_options *sample_host_options(const sample_app *app);
// Whether the desc's key at `index` acts in this run: its key_only_with words
// are in argv, in order (as sample_host_create was given it), or it has
// none. False past the desc's key list.
bool sample_host_key_active(const sample_app *app, uint32_t index);
// The sample's desc, for the host to show (its name, its keys).
const sample_desc *sample_host_sample_desc(const sample_app *app);
// Waits for the GPU, calls the sample's destroy and destroys everything;
// takes NULL.
void sample_host_destroy(sample_app *app);

// The desktop's host (sample_sdl.c): an SDL3 window over the calls above,
// its events translated to the framework's, --resize-test, and the run's
// exit code (SAMPLE_EXIT_*).
int sample_main(sample_entry_fn entry, int argc, char **argv);

#endif
