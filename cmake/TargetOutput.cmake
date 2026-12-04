# Mirror a target's runtime output to the directory of its main source file.
#
# Callers pass a path relative to their own source directory, so a tools/
# subdirectory calling with `wcasctl.cpp` gets `<build>/tools/wcasctl`, while
# tests/ calling with `Proxy/Linux/input.cpp` gets `<build>/tests/Proxy/Linux`.
#
# A layout such as `tools/wcasctl/main.cpp` would otherwise produce
# `<build>/tools/wcasctl/wcasctl`, making the output directory share its name
# with the executable.  Older builds may already have `<build>/tools/wcasctl`
# as a regular file, so collapse that trailing component and keep the binary
# at `<build>/tools/wcasctl` instead.
include_guard(GLOBAL)

function(wcas_source_output_dir target source)
    get_filename_component(_source_dir "${source}" DIRECTORY)
    if(_source_dir)
        get_filename_component(_source_leaf "${_source_dir}" NAME)
        if(_source_leaf STREQUAL "${target}")
            get_filename_component(_source_dir "${_source_dir}" DIRECTORY)
        endif()
    endif()
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_source_dir}")
endfunction()
