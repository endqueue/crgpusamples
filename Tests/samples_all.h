//
// The single binary's list of samples, written at configure time
// (Tests/CMakeLists.txt): each sample's name, its entry, and the folder its
// files are copied to.
//

#ifndef SAMPLES_ALL_H
#define SAMPLES_ALL_H

#include "sample_framework.h"

typedef struct samples_all_sample {
	const char *name;
	sample_entry_fn entry;
	const char *file_folder;
} samples_all_sample;

extern const samples_all_sample samples_all_list[];
extern const unsigned samples_all_count;

#endif
