# A sample on the framework (card S81): its main.c and its own copy of
# Framework/, in C17 that MSVC's C compiler takes too (no C23, no GNU
# extension, which GCC would take silently and the Windows port pass would
# not).
#
# crgpusamples_check_framework() runs at configure time and fails it, naming
# the file, when a sample's copy differs from Framework/ (as
# check_framework.sh does): a copy is never edited in place.

include_guard(GLOBAL)

set(CRGPUSAMPLES_ROOT ${CMAKE_CURRENT_LIST_DIR}/..)

function(crgpusamples_check_framework)
    file(STRINGS ${CRGPUSAMPLES_ROOT}/Framework/files.txt files REGEX "^[^#].*")
    file(STRINGS ${CRGPUSAMPLES_ROOT}/Framework/samples.txt samples REGEX "^[^#].*")
    foreach(sample IN LISTS samples)
        foreach(file IN LISTS files)
            set(source ${CRGPUSAMPLES_ROOT}/Framework/${file})
            set(copy ${CRGPUSAMPLES_ROOT}/Samples/${sample}/Framework/${file})
            if(NOT EXISTS ${copy})
                message(FATAL_ERROR "Samples/${sample}/Framework/${file} is missing: run ./sync_framework.sh ${sample}")
            endif()
            file(SHA256 ${source} source_hash)
            file(SHA256 ${copy} copy_hash)
            if(NOT source_hash STREQUAL copy_hash)
                message(FATAL_ERROR "Samples/${sample}/Framework/${file} differs from Framework/${file}: a copy is never edited in place (edit Framework/, then ./sync_framework.sh)")
            endif()
            # Configure again when either changes.
            set_property(DIRECTORY ${CRGPUSAMPLES_ROOT} APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${source} ${copy})
        endforeach()
    endforeach()
endfunction()

# crgpusamples_add_sample(<target> <source>...): the executable, from its
# sources and the .c files of its Framework/ copy, linked with carrottus and
# SDL3.
function(crgpusamples_add_sample target)
    file(GLOB framework_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Framework/*.c)
    add_executable(${target} ${ARGN} ${framework_sources})
    set_target_properties(${target} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Framework)
    target_link_libraries(${target} PRIVATE carrottus SDL3::SDL3)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        # The math library, for the camera's sinf and the rest.
        target_link_libraries(${target} PRIVATE m)
    endif()
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE_DIR:${target}>")
    endif()
endfunction()
