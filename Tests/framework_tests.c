//
// The framework's tests (card S122, SAMPLES_TODO.md M7a): the host-driven
// calls with no SDL window, a sample's key bindings read back, a refusal
// with its reason, and the input types. Plain C, no framework: CHECK, a
// failure count, exit 1 on failure.
//
// Linked with the framework's core (no SDL) and three samples' entries,
// built with SAMPLE_NO_MAIN: HelloTriangle, Multisample, Fullscreen.
//
// Usage: framework_tests <scratch folder>   (a capture is written there)
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_framework.h"

int sample_entry_HelloTriangle(sample_entry *out);
int sample_entry_Multisample(sample_entry *out);
int sample_entry_Fullscreen(sample_entry *out);

static int failures;

#define CHECK(condition)                                                                                                                     \
	do {                                                                                                                                     \
		if (!(condition)) {                                                                                                                  \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition);                                                   \
			++failures;                                                                                                                      \
		}                                                                                                                                    \
	} while (0)

// The keys are Win32's virtual-key codes, as the originals' OnKeyDown
// reads them.
static void test_key_types(void) {
	CHECK(SAMPLE_KEY_SPACE == 0x20);
	CHECK(SAMPLE_KEY_LEFT == 0x25 && SAMPLE_KEY_UP == 0x26 && SAMPLE_KEY_RIGHT == 0x27 && SAMPLE_KEY_DOWN == 0x28);
	CHECK(SAMPLE_KEY_A == 'A' && SAMPLE_KEY_M == 'M' && SAMPLE_KEY_W == 'W' && SAMPLE_KEY_Z == 'Z');
	CHECK(SAMPLE_KEY_0 == '0');
	CHECK(SAMPLE_KEY_RETURN == 0x0D && SAMPLE_KEY_ESCAPE == 0x1B);
	CHECK(SAMPLE_KEY_OEM_PLUS == 0xBB && SAMPLE_KEY_OEM_MINUS == 0xBD && SAMPLE_KEY_ADD == 0x6B && SAMPLE_KEY_SUBTRACT == 0x6D);
}

// The camera reads the framework's key and pointer events: W moves it
// forward (down -Z at its start), a left drag turns it by mouse_speed a
// point, a LOOK turns it by its radians.
static void test_camera_input(void) {
	sample_camera camera;
	sample_camera_init(&camera, 0.0f, 0.0f, 10.0f);

	const sample_key_event w_down = {.key = SAMPLE_KEY_W, .down = true};
	sample_camera_on_key(&camera, &w_down);
	sample_camera_update(&camera, 0.5f);
	CHECK(camera.position[2] < 10.0f - 9.0f && camera.position[2] > 10.0f - 11.0f); // 20 units a second
	const sample_key_event w_up = {.key = SAMPLE_KEY_W, .down = false};
	sample_camera_on_key(&camera, &w_up);
	const float z = camera.position[2];
	sample_camera_update(&camera, 0.5f);
	CHECK(camera.position[2] == z);

	const float yaw = camera.yaw;
	const sample_pointer_event move_free = {.type = SAMPLE_POINTER_MOVE, .dx = 10.0f};
	sample_camera_on_mouse(&camera, &move_free);
	CHECK(camera.yaw == yaw); // not dragging
	const sample_pointer_event down = {.type = SAMPLE_POINTER_DOWN, .button = SAMPLE_BUTTON_LEFT};
	const sample_pointer_event drag = {.type = SAMPLE_POINTER_MOVE, .dx = 10.0f, .dy = 0.0f};
	const sample_pointer_event up   = {.type = SAMPLE_POINTER_UP, .button = SAMPLE_BUTTON_LEFT};
	sample_camera_on_mouse(&camera, &down);
	sample_camera_on_mouse(&camera, &drag);
	sample_camera_on_mouse(&camera, &up);
	CHECK(camera.yaw == yaw - 10.0f * camera.mouse_speed);

	const sample_pointer_event look = {.type = SAMPLE_POINTER_LOOK, .dx = 0.25f, .dy = 10.0f};
	const float yaw_before = camera.yaw;
	sample_camera_on_mouse(&camera, &look);
	CHECK(camera.yaw == yaw_before + 0.25f);
	CHECK(camera.pitch > 0.785f && camera.pitch < 0.786f); // held at a quarter turn up
}

// A sample's key bindings, read back from its entry with nothing created.
static void test_binding_list(void) {
	sample_entry entry;
	memset(&entry, 0, sizeof(entry));
	CHECK(sample_entry_Multisample(&entry) == SAMPLE_EXIT_SUCCESS);
	CHECK(entry.desc && entry.callbacks && entry.user);
	if (!entry.desc)
		return;
	CHECK(entry.desc->key_count == 1);
	CHECK(entry.desc->keys && entry.desc->keys[0].key == SAMPLE_KEY_M && entry.desc->keys[0].mod == SAMPLE_MOD_NONE);
	CHECK(entry.desc->keys && entry.desc->keys[0].label && entry.desc->keys[0].label[0] != '\0');

	memset(&entry, 0, sizeof(entry));
	CHECK(sample_entry_HelloTriangle(&entry) == SAMPLE_EXIT_SUCCESS);
	CHECK(entry.desc && entry.desc->key_count == 0 && entry.desc->keys == NULL);
}

// A test sample needing every feature there is: no adapter has them all.
static bool never_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	(void) user;
	(void) frame;
	return false;
}

static int sample_entry_EveryFeature(sample_entry *out) {
	static const sample_desc desc = {
	    .name               = "every feature",
	    .width              = 64,
	    .height             = 64,
	    .required_features  = ~(CRGPU_FEATURES) 0,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    .max_descriptors    = 16,
	    .max_samplers       = 4,
	};
	static const sample_callbacks callbacks = {.render = never_render};
	return sample_entry_set(out, &desc, &callbacks, NULL);
}

// Refusals before anything is made, each with a reason for the person:
// what the host lacks (Fullscreen needs a window that goes full screen),
// what the adapters lack.
static void test_refusals(void) {
	const sample_host_desc headless = {.width = 0, .height = 0};
	char *argv[]                    = {"framework_tests", NULL};
	char reason[SAMPLE_REASON_SIZE];
	sample_app *app = (sample_app *) &reason; // must be cleared

	reason[0] = '\0';
	int code  = sample_host_create(sample_entry_Fullscreen, &headless, 1, argv, &app, reason, sizeof(reason));
	CHECK(code == SAMPLE_EXIT_FEATURE_MISSING);
	CHECK(app == NULL);
	CHECK(strstr(reason, "full screen") != NULL);
	printf("Fullscreen, head-less: refused: %s\n", reason);

	app       = (sample_app *) &reason;
	reason[0] = '\0';
	code      = sample_host_create(sample_entry_EveryFeature, &headless, 1, argv, &app, reason, sizeof(reason));
	CHECK(code == SAMPLE_EXIT_FEATURE_MISSING);
	CHECK(app == NULL);
	CHECK(strstr(reason, "feature") != NULL);
	printf("every feature: refused: %s\n", reason);

	// The reason is cut to the size given, NUL-terminated.
	char small[8];
	memset(small, 'x', sizeof(small));
	code = sample_host_create(sample_entry_EveryFeature, &headless, 1, argv, &app, small, sizeof(small));
	CHECK(code == SAMPLE_EXIT_FEATURE_MISSING);
	CHECK(small[sizeof(small) - 1] == '\0' && strlen(small) == sizeof(small) - 1);

	// The check, with nothing made: the same refusals, and a sample that runs.
	reason[0] = '\0';
	CHECK(sample_host_check(sample_entry_Fullscreen, &headless, reason, sizeof(reason)) == SAMPLE_EXIT_FEATURE_MISSING);
	CHECK(strstr(reason, "full screen") != NULL);
	CHECK(sample_host_check(sample_entry_EveryFeature, &headless, reason, sizeof(reason)) == SAMPLE_EXIT_FEATURE_MISSING);
	CHECK(strstr(reason, "feature") != NULL);
	CHECK(sample_host_check(sample_entry_HelloTriangle, &headless, reason, sizeof(reason)) == SAMPLE_EXIT_SUCCESS);
	CHECK(reason[0] == '\0');

	// A usage error is a refusal too, with its reason.
	char *bad_argv[] = {"framework_tests", "--frames", "zero", NULL};
	code             = sample_host_create(sample_entry_HelloTriangle, &headless, 3, bad_argv, &app, reason, sizeof(reason));
	CHECK(code == SAMPLE_EXIT_USAGE);
	CHECK(app == NULL);
	CHECK(strstr(reason, "--frames") != NULL);
}

// HelloTriangle driven by a host with no window and no SDL: 3 frames, the
// last captured, then FINISHED; real input ignored in the deterministic
// run.
static void test_headless_run(const char *folder) {
	char capture[1024];
	snprintf(capture, sizeof(capture), "%s/headless_hello_triangle.png", folder);
	remove(capture);
	char *argv[] = {"framework_tests", "--frames", "3", "--capture", capture, NULL};
	const sample_host_desc headless = {.width = 0, .height = 0};
	char reason[SAMPLE_REASON_SIZE];
	sample_app *app = NULL;
	const int code  = sample_host_create(sample_entry_HelloTriangle, &headless, 5, argv, &app, reason, sizeof(reason));
	CHECK(code == SAMPLE_EXIT_SUCCESS);
	if (code != SAMPLE_EXIT_SUCCESS) {
		fprintf(stderr, "head-less HelloTriangle: %s\n", reason);
		return;
	}
	CHECK(sample_host_sample_desc(app) != NULL && strcmp(sample_host_sample_desc(app)->name, "Carrottus GPU HelloTriangle") == 0);
	CHECK(sample_host_options(app)->frame_limit == 3);
	CHECK(sample_width(app) == 1280 && sample_height(app) == 720);
	CHECK(sample_is_deterministic(app));

	const sample_key_event escape = {.key = SAMPLE_KEY_ESCAPE, .down = true};
	sample_host_key(app, &escape); // a real key: ignored in a deterministic run

	uint32_t done           = 0;
	SAMPLE_FRAME_RESULT last = SAMPLE_FRAME_DONE;
	for (int i = 0; i < 10; ++i) {
		last = sample_host_frame(app, 0);
		if (last == SAMPLE_FRAME_DONE)
			++done;
		else
			break;
	}
	CHECK(last == SAMPLE_FRAME_FINISHED);
	CHECK(done == 2);
	sample_host_destroy(app);

	FILE *file = fopen(capture, "rb");
	CHECK(file != NULL);
	if (file) {
		unsigned char signature[8] = {0};
		CHECK(fread(signature, 1, 8, file) == 8 && signature[1] == 'P' && signature[2] == 'N' && signature[3] == 'G');
		fclose(file);
	}
	sample_host_destroy(NULL);
}

// The gyro look (rule 3's extension): a host's turn about the screen's up
// and right axes reaches the sample's mouse callback as one LOOK event of
// those radians, and none in a deterministic run.
static int look_events;
static float look_yaw;
static float look_pitch;

static bool look_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	(void) user;
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_UNDEFINED;
	return true;
}

static void look_mouse(sample_app *app, void *user, const sample_pointer_event *event) {
	(void) app;
	(void) user;
	if (event->type == SAMPLE_POINTER_LOOK) {
		++look_events;
		look_yaw += event->dx;
		look_pitch += event->dy;
	}
}

static bool look_parse(void *user, int argc, char **argv, int *i) {
	(void) user;
	if (strcmp(argv[*i], "--mode") == 0 && *i + 1 < argc) {
		*i += 1;
		return true;
	}
	return false;
}

static int sample_entry_Look(sample_entry *out) {
	static const sample_key_binding keys[] = {
	    {SAMPLE_KEY_SPACE, SAMPLE_MOD_NONE, "Always"},
	    {SAMPLE_KEY_C, SAMPLE_MOD_NONE, "Spin only"},
	};
	static const char *const only_with[] = {NULL, "--mode spin"};
	static const sample_desc desc = {
	    .name               = "look",
	    .width              = 64,
	    .height             = 64,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    .max_descriptors    = 16,
	    .max_samplers       = 4,
	    .keys               = keys,
	    .key_count          = 2,
	    .key_only_with      = only_with,
	};
	static const sample_callbacks callbacks = {.parse_argument = look_parse, .render = look_render, .mouse = look_mouse};
	return sample_entry_set(out, &desc, &callbacks, NULL);
}

static void test_look(void) {
	const sample_host_desc headless = {.width = 0, .height = 0};
	char reason[SAMPLE_REASON_SIZE];
	sample_app *app = NULL;
	char *argv[]    = {"framework_tests", NULL};
	CHECK(sample_host_create(sample_entry_Look, &headless, 1, argv, &app, reason, sizeof(reason)) == SAMPLE_EXIT_SUCCESS);
	if (!app)
		return;
	look_events = 0;
	look_yaw = look_pitch = 0.0f;
	sample_host_look(app, 0.25f, -0.125f);
	sample_host_look(app, 0.0f, 0.0f); // nothing turned: no event
	CHECK(look_events == 1 && look_yaw == 0.25f && look_pitch == -0.125f);
	sample_host_destroy(app);

	char *frames_argv[] = {"framework_tests", "--frames", "1", NULL};
	CHECK(sample_host_create(sample_entry_Look, &headless, 3, frames_argv, &app, reason, sizeof(reason)) == SAMPLE_EXIT_SUCCESS);
	if (!app)
		return;
	look_events = 0;
	sample_host_look(app, 0.25f, 0.25f);
	CHECK(look_events == 0);
	sample_host_destroy(app);
}

// A key that acts only with some of the sample's arguments (Raytracing's
// procedural keys): active when argv holds them, in order, else not.
static void test_key_only_with(void) {
	const sample_host_desc headless = {.width = 0, .height = 0};
	char reason[SAMPLE_REASON_SIZE];
	sample_app *app       = NULL;
	char *plain[]         = {"framework_tests", NULL};
	char *spin[]          = {"framework_tests", "--mode", "spin", NULL};
	char *other[]         = {"framework_tests", "--mode", "still", NULL};
	char **runs[3]        = {plain, spin, other};
	const int counts[3]   = {1, 3, 3};
	const bool second[3]  = {false, true, false};
	for (int r = 0; r < 3; ++r) {
		CHECK(sample_host_create(sample_entry_Look, &headless, counts[r], runs[r], &app, reason, sizeof(reason)) == SAMPLE_EXIT_SUCCESS);
		if (!app)
			continue;
		CHECK(sample_host_key_active(app, 0));
		CHECK(sample_host_key_active(app, 1) == second[r]);
		CHECK(!sample_host_key_active(app, 2)); // past the list
		sample_host_destroy(app);
	}
}

// argv is borrowed for sample_host_create alone: a host may free it before
// the first frame, and the capture still goes where it named.
static void test_argv_borrowed(const char *folder) {
	char capture[1024];
	snprintf(capture, sizeof(capture), "%s/argv_borrowed.png", folder);
	remove(capture);
	const char *words[] = {"framework_tests", "--frames", "2", "--capture", capture};
	char *argv[5];
	for (int i = 0; i < 5; ++i) {
		argv[i] = (char *) malloc(strlen(words[i]) + 1);
		strcpy(argv[i], words[i]);
	}
	const sample_host_desc headless = {.width = 0, .height = 0};
	char reason[SAMPLE_REASON_SIZE];
	sample_app *app = NULL;
	const int code  = sample_host_create(sample_entry_HelloTriangle, &headless, 5, argv, &app, reason, sizeof(reason));
	for (int i = 0; i < 5; ++i) {
		memset(argv[i], 'x', strlen(argv[i]));
		free(argv[i]);
	}
	CHECK(code == SAMPLE_EXIT_SUCCESS);
	if (code != SAMPLE_EXIT_SUCCESS)
		return;
	CHECK(strcmp(sample_host_options(app)->capture_path, capture) == 0);
	SAMPLE_FRAME_RESULT last = SAMPLE_FRAME_DONE;
	for (int i = 0; i < 10 && last == SAMPLE_FRAME_DONE; ++i)
		last = sample_host_frame(app, 0);
	CHECK(last == SAMPLE_FRAME_FINISHED);
	sample_host_destroy(app);
	FILE *file = fopen(capture, "rb");
	CHECK(file != NULL);
	if (file)
		fclose(file);
}

int main(int argc, char **argv) {
	if (argc != 2) {
		fprintf(stderr, "usage: framework_tests <scratch folder>\n");
		return 2;
	}
	test_key_types();
	test_camera_input();
	test_binding_list();
	test_refusals();
	test_headless_run(argv[1]);
	test_argv_borrowed(argv[1]);
	test_look();
	test_key_only_with();
	if (failures) {
		fprintf(stderr, "framework_tests: %d failure(s)\n", failures);
		return 1;
	}
	printf("framework_tests: passed\n");
	return 0;
}
