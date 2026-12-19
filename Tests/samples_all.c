//
// Every sample this build has, in one binary (card S122, SAMPLES_TODO.md
// M7a, the single-binary form): the framework's core built once, each
// sample's entry, each variant (Samples/<sample>/runs.txt) run head-less
// through the host-driven calls for a few frames, one at a time. A sample
// the head-less host can't run (it needs a window, or a feature the adapter
// lacks) is listed unavailable with its reason, never a failure.
// --capture-dir writes DIR/<sample>/<variant>.png, the layout
// run_all.sh --against reads: the macOS captures the app's tests compare
// with (M7b, rule 4).
//
// Usage: samples_all [--frames N] [--capture-dir DIR] [sample...]
// Exit: 0 every sample ran or was unavailable; 1 one failed; 2 bad usage.
//

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "samples_list.h"

// A folder, made if missing; false, printed, if it can't be.
static bool make_folder(const char *path) {
	if (mkdir(path, 0755) == 0 || errno == EEXIST)
		return true;
	fprintf(stderr, "samples_all: %s can't be made\n", path);
	return false;
}

int main(int argc, char **argv) {
	const char *frames      = "3";
	const char *capture_dir = NULL;
	int first_name          = argc;
	for (int i = 1; i < argc; ++i) {
		if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
			frames = argv[++i];
		} else if (strcmp(argv[i], "--capture-dir") == 0 && i + 1 < argc) {
			capture_dir = argv[++i];
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "usage: samples_all [--frames N] [--capture-dir DIR] [sample...]\n");
			return 2;
		} else {
			first_name = i;
			break;
		}
	}
	if (capture_dir && !make_folder(capture_dir))
		return 2;
	int failed      = 0;
	int ran         = 0;
	int unavailable = 0;
	for (unsigned s = 0; s < samples_count; ++s) {
		const samples_list_sample *sample = &samples_list[s];
		if (first_name < argc) {
			bool named = false;
			for (int i = first_name; i < argc; ++i)
				named = named || strcmp(argv[i], sample->name) == 0;
			if (!named)
				continue;
		}
		for (unsigned v = 0; v < sample->variant_count; ++v) {
			const samples_list_variant *variant = &sample->variants[v];
			char capture[1024];
			char *run_argv[5 + SAMPLES_LIST_MAX_VARIANT_ARGUMENTS] = {(char *) sample->name, "--frames", (char *) frames};
			int run_argc                                         = 3;
			if (capture_dir) {
				snprintf(capture, sizeof(capture), "%s/%s", capture_dir, sample->name);
				if (!make_folder(capture))
					return 2;
				snprintf(capture, sizeof(capture), "%s/%s/%s.png", capture_dir, sample->name, variant->name);
				run_argv[run_argc++] = "--capture";
				run_argv[run_argc++] = capture;
			}
			for (unsigned a = 0; a < variant->argument_count; ++a)
				run_argv[run_argc++] = (char *) variant->arguments[a];
			const sample_host_desc host = {.file_folder = sample->file_folder};
			char reason[SAMPLE_REASON_SIZE];
			sample_app *app = NULL;
			const int code  = sample_host_create(sample->entry, &host, run_argc, run_argv, &app, reason, sizeof(reason));
			if (code == SAMPLE_EXIT_FEATURE_MISSING) {
				printf("UNAVAILABLE %s %s: %s\n", sample->name, variant->name, reason);
				++unavailable;
				continue;
			}
			if (code != SAMPLE_EXIT_SUCCESS) {
				printf("FAIL        %s %s: %s\n", sample->name, variant->name, reason);
				++failed;
				continue;
			}
			SAMPLE_FRAME_RESULT result = SAMPLE_FRAME_DONE;
			uint64_t frames_done       = 0;
			for (int i = 0; i < 1000000 && result != SAMPLE_FRAME_FINISHED && result != SAMPLE_FRAME_FAILED; ++i) {
				result = sample_host_frame(app, 0);
				if (result == SAMPLE_FRAME_DONE || result == SAMPLE_FRAME_FINISHED)
					++frames_done;
			}
			sample_host_destroy(app);
			if (result == SAMPLE_FRAME_FINISHED) {
				printf("PASS        %s %s: %llu frames head-less\n", sample->name, variant->name, (unsigned long long) frames_done);
				++ran;
			} else {
				printf("FAIL        %s %s: frame %llu failed\n", sample->name, variant->name, (unsigned long long) frames_done);
				++failed;
			}
		}
	}
	printf("samples_all: %d ran, %d unavailable, %d failed\n", ran, unavailable, failed);
	return failed ? 1 : 0;
}
