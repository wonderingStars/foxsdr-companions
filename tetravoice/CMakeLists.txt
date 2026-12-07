# FoxSDR "tetravoice" companion: TETRA speech frames in, 8 kHz sound out, through a speech library THE USER installs
# (mbelib-neo), loaded at run time. Licence: GPL-2.0-or-later (see LICENSE, UPSTREAM.md). NO codec code, NO ETSI
# material, NO decryption.
#
#   cmake -S tetravoice -B <build dir> -G "Visual Studio 17 2022" -A x64
#   cmake --build <build dir> --config Release --parallel 4
#   ctest --test-dir <build dir> -C Release --output-on-failure
cmake_minimum_required(VERSION 3.15)
project(tetravoice_helper CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# the program needs no Visual C++ runtime of its own
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(MANIFEST ${CMAKE_CURRENT_SOURCE_DIR}/tetravoice.helper.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MANIFEST})
file(READ ${MANIFEST} MANIFEST_TEXT)
string(REPLACE "\\" "\\\\" MANIFEST_TEXT "${MANIFEST_TEXT}")
string(REPLACE "\"" "\\\"" MANIFEST_TEXT "${MANIFEST_TEXT}")
string(REPLACE "\n" "\\n\" \\\n\"" MANIFEST_TEXT "${MANIFEST_TEXT}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/helper_manifest.h
     "/* generated from tetravoice.helper.json by CMakeLists.txt */\n#define HELPER_MANIFEST_JSON \"${MANIFEST_TEXT}\"\n")

add_executable(tetravoice-helper src/main.cpp)
set_target_properties(tetravoice-helper PROPERTIES OUTPUT_NAME tetravoice)
target_include_directories(tetravoice-helper PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
if(MSVC)
  target_compile_options(tetravoice-helper PRIVATE /W4 /utf-8)
endif()

# --- stand-in speech libraries for the tests (ours; not shipped) ---------------------------------------------------
add_library(tetravoice-standin SHARED standin/standin_codec.cpp)
set_target_properties(tetravoice-standin PROPERTIES OUTPUT_NAME standin-mbe-neo)
add_library(tetravoice-standin-old SHARED standin/standin_old.cpp)
set_target_properties(tetravoice-standin-old PROPERTIES OUTPUT_NAME standin-mbelib-old)

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME tetravoice_protocol COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test/test_tetravoice.py
           $<TARGET_FILE:tetravoice-helper> $<TARGET_FILE:tetravoice-standin> $<TARGET_FILE:tetravoice-standin-old>
           ${CMAKE_CURRENT_BINARY_DIR}/work)
  set_tests_properties(tetravoice_protocol PROPERTIES TIMEOUT 300)
endif()
