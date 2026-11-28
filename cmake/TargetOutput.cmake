# Mirror a target's runtime output to the directory of its main source file.
#
# Callers pass a path relative to their own source directory, so a tools/
# subdirectory calling with `wcasctl.cpp` gets `<build>/tools/wcasctl`, while
# tests/ calling with `Proxy/Linux/input.cpp` gets `<build>/tests/Proxy/Linux`.
include_guard(GLOBAL)

function(wcas_source_output_dir target source)
    get_filename_component(_source_dir "${source}" DIRECTORY)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_source_dir}")
endfunction()
