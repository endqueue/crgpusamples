# The tools run_all.sh uses, built with the samples, in the samples' C17.

# imgcmp: compares two captures within a tolerance. No Carrottus.
add_executable(imgcmp imgcmp.c)
set_target_properties(imgcmp PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
if(NOT MSVC)
    target_compile_options(imgcmp PRIVATE -Wall -Wextra -Wpedantic)
endif()

# crgpu_adapters: what each adapter is and has, for choosing references and
# the samples each adapter is expected to run.
add_executable(crgpu_adapters crgpu_adapters.c)
set_target_properties(crgpu_adapters PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_link_libraries(crgpu_adapters PRIVATE carrottus)
if(NOT MSVC)
    target_compile_options(crgpu_adapters PRIVATE -Wall -Wextra -Wpedantic)
endif()
