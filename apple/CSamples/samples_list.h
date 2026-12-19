//
// The samples one binary holds, written at configure time from every sample
// the build has (cmake/crgpusamples_list.cmake): the app's on iOS and iPadOS
// (SAMPLES_TODO.md M7b) and the desktop's samples_all. Each one's name, its
// entry, the folder its files are in ("" where the host names it: the
// app's bundle), and its variants as run_all.sh runs them
// (Samples/<sample>/runs.txt; one, "default", with no arguments where it has
// none). The app reads only this and the framework's host calls
// (sample_framework.h); it calls no Carrottus.
//

#ifndef SAMPLES_LIST_H
#define SAMPLES_LIST_H

#include "sample_framework.h"

// The most arguments a variant gives.
#define SAMPLES_LIST_MAX_VARIANT_ARGUMENTS 4

typedef struct samples_list_variant {
	// Its name ("default", "hello", ...): the reference's suffix.
	const char *name;
	// Its arguments after the program's name, argument_count of them.
	const char *arguments[SAMPLES_LIST_MAX_VARIANT_ARGUMENTS];
	unsigned argument_count;
} samples_list_variant;

typedef struct samples_list_sample {
	const char *name;
	sample_entry_fn entry;
	const char *file_folder;
	const samples_list_variant *variants;
	unsigned variant_count;
} samples_list_sample;

extern const samples_list_sample samples_list[];
extern const unsigned samples_count;

// The i-th sample (below samples_count): for Swift, which imports no array
// of unknown size.
static inline const samples_list_sample *samples_list_at(unsigned i) { return &samples_list[i]; }

#endif
