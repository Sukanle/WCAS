# Command-line programs. Built from the top-level project only when
# WCAS_BUILD_TOOLS is enabled.

add_executable(wcasrun wcasrun.cpp ${PROJECT_SOURCE_DIR}/src/SKL/WCAS/Private/Harness/POSIX/ProfileConfig.cpp)
wcas_source_output_dir(wcasrun wcasrun.cpp)
target_link_libraries(
    wcasrun PRIVATE WCAS::CORE wcas-ipc wcas-sdm Boost::program_options ${WCAS_CMDLY_TARGET} tomlplusplus::tomlplusplus)

add_executable(wcasctl wcasctl.cpp)
wcas_source_output_dir(wcasctl wcasctl.cpp)
target_link_libraries(wcasctl PRIVATE wcas-ipc wcas-sdm Boost::program_options fmt::fmt)
set_target_properties(wcasctl PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
install(TARGETS wcasctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
