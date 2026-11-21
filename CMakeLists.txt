cmake_minimum_required(VERSION 3.25)

project(gyldan-fsmon
    VERSION 0.1.0
    DESCRIPTION "Activity hints for one directory from the native change-notification API"
    LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(GYLDAN_FSMON_BUILD_TESTS "Build the gyldan-fsmon tests" ${PROJECT_IS_TOP_LEVEL})
option(GYLDAN_FSMON_INSTALL "Generate the gyldan-fsmon install rules" ${PROJECT_IS_TOP_LEVEL})

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()
if(NOT GYLDAN_DEPENDENCY_ROOT)
    get_filename_component(GYLDAN_DEPENDENCY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
endif()

# gyldan-files supplies FolderPath, the PhysicalFile identity encoding and the
# error types. An installed package is preferred; otherwise the sibling source.
if(NOT TARGET gyldan::files)
    find_package(gyldan-files CONFIG QUIET)
    if(NOT TARGET gyldan::files)
        set(GYLDAN_FILES_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GYLDAN_FILES_INSTALL ${GYLDAN_FSMON_INSTALL} CACHE BOOL "" FORCE)
        add_subdirectory(${GYLDAN_DEPENDENCY_ROOT}/gyldan-files ${CMAKE_CURRENT_BINARY_DIR}/files)
    endif()
endif()
find_package(Threads REQUIRED)

# One native backend per system, chosen here rather than in the source.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(native_system linux)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(native_system macos)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(native_system windows)
else()
    message(FATAL_ERROR "gyldan-fsmon has no backend for ${CMAKE_SYSTEM_NAME}")
endif()
set(GYLDAN_FSMON_NATIVE_SYSTEM ${native_system} CACHE INTERNAL "The compiled fsmon backend")

add_library(gyldan_fsmon STATIC
    src/directory_watch.cpp
    platform/${native_system}/directory_watch.cpp)
add_library(gyldan::fsmon ALIAS gyldan_fsmon)
set_target_properties(gyldan_fsmon PROPERTIES EXPORT_NAME fsmon CXX_EXTENSIONS OFF)
target_compile_features(gyldan_fsmon PUBLIC cxx_std_23)
target_include_directories(gyldan_fsmon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gyldan_fsmon PUBLIC gyldan::files PRIVATE Threads::Threads)
if(WIN32)
    target_compile_options(gyldan_fsmon PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
    target_compile_definitions(gyldan_fsmon PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
else()
    target_compile_options(gyldan_fsmon PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(native_system STREQUAL "macos")
    target_link_libraries(gyldan_fsmon PUBLIC "-framework CoreServices")
endif()

if(GYLDAN_FSMON_INSTALL)
    set(config_dir ${CMAKE_INSTALL_DATADIR}/cmake/gyldan-fsmon)
    install(TARGETS gyldan_fsmon EXPORT gyldan-fsmon-targets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT gyldan-fsmon-targets NAMESPACE gyldan:: DESTINATION ${config_dir})
    configure_package_config_file(cmake/gyldan-fsmon-config.cmake.in
        ${PROJECT_BINARY_DIR}/gyldan-fsmon-config.cmake
        INSTALL_DESTINATION ${config_dir})
    write_basic_package_version_file(${PROJECT_BINARY_DIR}/gyldan-fsmon-config-version.cmake
        COMPATIBILITY SameMinorVersion)
    install(FILES
        ${PROJECT_BINARY_DIR}/gyldan-fsmon-config.cmake
        ${PROJECT_BINARY_DIR}/gyldan-fsmon-config-version.cmake
        DESTINATION ${config_dir})
endif()

if(GYLDAN_FSMON_BUILD_TESTS)
    enable_testing()
    if(NOT TARGET gyldan::testing)
        find_package(gyldan-testing CONFIG QUIET)
        if(NOT TARGET gyldan::testing)
            set(GYLDAN_TESTING_BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(GYLDAN_TESTING_INSTALL OFF CACHE BOOL "" FORCE)
            add_subdirectory(${GYLDAN_DEPENDENCY_ROOT}/gyldan-testing ${CMAKE_CURRENT_BINARY_DIR}/testing)
        endif()
    endif()
    add_subdirectory(tests)
endif()
