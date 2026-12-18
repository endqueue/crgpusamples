# The framework's tests and the single binary (card S122): both link the
# framework's core once (crgpusamples_framework) and samples' entries
# (<Sample>_entry, built with SAMPLE_NO_MAIN). Head-less: no SDL.
enable_testing()

get_property(entries GLOBAL PROPERTY CRGPUSAMPLES_ENTRIES)

# framework_tests: the host-driven calls with no window, a binding list read
# back, refusals with their reasons, the input types.
add_executable(framework_tests framework_tests.c
    $<TARGET_OBJECTS:HelloTriangle_entry>
    $<TARGET_OBJECTS:Multisample_entry>
    $<TARGET_OBJECTS:Fullscreen_entry>)
set_target_properties(framework_tests PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_link_libraries(framework_tests PRIVATE crgpusamples_framework)
if(NOT MSVC)
    target_compile_options(framework_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME framework_tests COMMAND framework_tests ${CMAKE_CURRENT_BINARY_DIR})

# samples_all: every sample this build has, in one binary, each run a few
# frames head-less (--capture-dir writes each one's last frame).
set(declarations "")
set(rows "")
foreach(sample IN LISTS entries)
    string(APPEND declarations "int sample_entry_${sample}(sample_entry *out);\n")
    string(APPEND rows "    {\"${sample}\", sample_entry_${sample}, \"$<TARGET_FILE_DIR:${sample}>/\"},\n")
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/samples_all_list_$<CONFIG>.c CONTENT
"// Written at configure time by Tests/CMakeLists.txt: not by hand.
#include \"samples_all.h\"

${declarations}
const samples_all_sample samples_all_list[] = {
${rows}};
const unsigned samples_all_count = sizeof(samples_all_list) / sizeof(samples_all_list[0]);
")
set(objects "")
foreach(sample IN LISTS entries)
    list(APPEND objects $<TARGET_OBJECTS:${sample}_entry>)
endforeach()
add_executable(samples_all samples_all.c ${CMAKE_CURRENT_BINARY_DIR}/samples_all_list_$<CONFIG>.c ${objects})
set_target_properties(samples_all PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(samples_all PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(samples_all PRIVATE crgpusamples_framework)
if(NOT MSVC)
    target_compile_options(samples_all PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME samples_all COMMAND samples_all)
