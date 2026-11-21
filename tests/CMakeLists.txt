add_executable(fsmon_tests directory_watch_test.cpp pending_test.cpp)
# Private headers: the report accumulator in src/ and each backend's event
# mapping in platform/<system>/.
target_include_directories(fsmon_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/platform/${GYLDAN_FSMON_NATIVE_SYSTEM})
target_link_libraries(fsmon_tests PRIVATE gyldan::fsmon gyldan::files_native gyldan::testing GTest::gtest_main)
set_target_properties(fsmon_tests PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(fsmon_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
    target_compile_definitions(fsmon_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
else()
    target_compile_options(fsmon_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
target_sources(fsmon_tests PRIVATE ${GYLDAN_FSMON_NATIVE_SYSTEM}_watch_test.cpp)
if(NOT WIN32)
    target_sources(fsmon_tests PRIVATE posix_fork_test.cpp)
endif()

include(GoogleTest)
gtest_discover_tests(fsmon_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 120)

gyldan_check_sources(SourceRules ${PROJECT_SOURCE_DIR})
gyldan_check_headers(fsmon_tests ${PROJECT_SOURCE_DIR})

# The same lexical rules for src/ and every platform/ backend, including the
# ones this build does not compile. The checker reads include/ and tests/, so
# the native sources are staged under tests/ of a build-tree root.
file(GLOB_RECURSE native_sources CONFIGURE_DEPENDS RELATIVE ${PROJECT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/src/*
    ${PROJECT_SOURCE_DIR}/platform/*)
set(native_stage ${CMAKE_CURRENT_BINARY_DIR}/native-source-rules)
file(REMOVE_RECURSE ${native_stage})
file(MAKE_DIRECTORY ${native_stage}/include)
foreach(source IN LISTS native_sources)
    if(NOT source MATCHES "\\.(h|cpp)$")
        message(FATAL_ERROR "Native source ${source} is not a .h or .cpp file the rule check reads")
    endif()
    configure_file(${PROJECT_SOURCE_DIR}/${source} ${native_stage}/tests/${source} COPYONLY)
endforeach()
gyldan_check_sources(SourceRules.Native ${native_stage})

gyldan_check_consumers(${PROJECT_SOURCE_DIR} ${PROJECT_BINARY_DIR})
