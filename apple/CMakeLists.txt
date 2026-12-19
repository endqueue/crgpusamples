# The app's library on iOS and iPadOS (SAMPLES_TODO.md M7b): every sample's
# entry (each sample a static library there, crgpusamples_add_sample) and
# their list, CSamples/samples_list.h. apple/make-xcframework.sh merges it
# with the samples', the framework's and carrottus' into one archive a slice.
include(${CRGPUSAMPLES_ROOT}/cmake/crgpusamples_list.cmake)
crgpusamples_write_list(${CMAKE_CURRENT_BINARY_DIR}/samples_list.c OFF)

get_property(entries GLOBAL PROPERTY CRGPUSAMPLES_ENTRIES)
add_library(crgpusamples_ios STATIC ${CMAKE_CURRENT_BINARY_DIR}/samples_list.c)
set_target_properties(crgpusamples_ios PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(crgpusamples_ios PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/CSamples)
target_link_libraries(crgpusamples_ios PUBLIC crgpusamples_framework ${entries})
target_compile_options(crgpusamples_ios PRIVATE -Wall -Wextra -Wpedantic)
