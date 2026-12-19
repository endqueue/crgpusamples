# crgpusamples_write_list(<output.c> <with folders>): the list of every
# sample this build has (apple/CSamples/samples_list.h): its entry, its
# files' folder (the sample's executable's, when <with folders> is ON; ""
# otherwise, for a host that names its own) and its variants from
# Samples/<sample>/runs.txt. Written per configuration with file(GENERATE).
include_guard(GLOBAL)

function(crgpusamples_write_list output with_folders)
    get_property(entries GLOBAL PROPERTY CRGPUSAMPLES_ENTRIES)
    set(declarations "")
    set(variant_tables "")
    set(rows "")
    foreach(sample IN LISTS entries)
        string(APPEND declarations "int sample_entry_${sample}(sample_entry *out);\n")
        set(variants "")
        set(runs ${CRGPUSAMPLES_ROOT}/Samples/${sample}/runs.txt)
        if(EXISTS ${runs})
            set_property(DIRECTORY ${CRGPUSAMPLES_ROOT} APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${runs})
            file(STRINGS ${runs} lines REGEX "^[^#]")
            foreach(line IN LISTS lines)
                string(STRIP "${line}" line)
                if(line STREQUAL "")
                    continue()
                endif()
                separate_arguments(words UNIX_COMMAND "${line}")
                list(POP_FRONT words name)
                list(LENGTH words count)
                if(count GREATER 4)
                    message(FATAL_ERROR "Samples/${sample}/runs.txt: ${name}: more than 4 arguments")
                endif()
                set(arguments "")
                foreach(word IN LISTS words)
                    string(APPEND arguments "\"${word}\", ")
                endforeach()
                if(arguments STREQUAL "")
                    set(arguments "0")
                endif()
                string(APPEND variants "    {\"${name}\", {${arguments}}, ${count}},\n")
            endforeach()
        endif()
        if(variants STREQUAL "")
            set(variants "    {\"default\", {0}, 0},\n")
        endif()
        string(APPEND variant_tables "static const samples_list_variant ${sample}_variants[] = {\n${variants}};\n")
        if(with_folders)
            set(folder "$<TARGET_FILE_DIR:${sample}>/")
        else()
            set(folder "")
        endif()
        string(APPEND rows "    {\"${sample}\", sample_entry_${sample}, \"${folder}\", ${sample}_variants,\n"
            "     sizeof(${sample}_variants) / sizeof(${sample}_variants[0])},\n")
    endforeach()
    file(GENERATE OUTPUT ${output} CONTENT
"// Written at configure time by cmake/crgpusamples_list.cmake: not by hand.
#include \"samples_list.h\"

${declarations}
${variant_tables}
const samples_list_sample samples_list[] = {
${rows}};
const unsigned samples_count = sizeof(samples_list) / sizeof(samples_list[0]);
")
endfunction()
