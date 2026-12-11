# Command-line programs. Built from the top-level project only when
# WCAS_BUILD_TOOLS is enabled.

add_library(
    wcasrun_core STATIC
    wcasrun/Options.cpp
    wcasrun/Profile.cpp
    wcasrun/Launch.cpp
    wcasrun/Support.cpp
    wcasrun/Shell.cpp
    wcasrun/ShellIpc.cpp
    wcasrun/ShellCommands.cpp
    ${PROJECT_SOURCE_DIR}/src/SKL/WCAS/Private/Harness/POSIX/ProfileConfig.cpp)
target_include_directories(wcasrun_core PRIVATE ${PROJECT_SOURCE_DIR}/tests/CLI)
target_link_libraries(
    wcasrun_core PUBLIC WCAS::CORE wcas-ipc wcas-sdm Boost::program_options ${WCAS_CMDLY_TARGET}
                         tomlplusplus::tomlplusplus)

add_executable(wcasrun wcasrun/main.cpp)
wcas_source_output_dir(wcasrun wcasrun/main.cpp)
target_link_libraries(wcasrun PRIVATE wcasrun_core)

add_executable(wcasctl wcasctl/main.cpp)
wcas_source_output_dir(wcasctl wcasctl/main.cpp)
target_link_libraries(wcasctl PRIVATE wcas-ipc wcas-sdm Boost::program_options fmt::fmt)
set_target_properties(wcasctl PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
install(TARGETS wcasctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
