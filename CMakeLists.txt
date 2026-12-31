cmake_minimum_required(VERSION 3.16)
project(Palette VERSION 0.1.1 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
include(cmake/sp16plugins.cmake)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/assets.cpp
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/assets.py
  DEPENDS tools/assets.py src/bank.h art/plate.rgb565 art/title.alpha VERBATIM)
sp16plugins_add_plugin(Palette src/plugin_base.cpp src/canvas.cpp src/bank.cpp
  src/flac.c src/sfz.cpp src/soundfont.cpp src/studies.cpp src/engine.cpp src/plugin.cpp src/panel.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/assets.cpp)
set_target_properties(Palette PROPERTIES OUTPUT_NAME "Palette" MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.hdslave.palette")
target_compile_options(Palette PRIVATE -ffp-contract=off $<$<CONFIG:Release>:-O3> -Wall -Wextra -Wno-unused-parameter)
add_executable(probe tests/probe.cpp)
target_include_directories(probe PRIVATE external/clap/include external/sp16plugins)
target_link_libraries(probe PRIVATE ${CMAKE_DL_LIBS} pthread)
if(SP16PLUGINS_UNIT)
  target_compile_definitions(Palette PRIVATE _FILE_OFFSET_BITS=64)
  target_link_options(probe PRIVATE -no-pie)
endif()

# Compare the general mixer and the fast paths without changing the resampler.
option(PALETTE_REFERENCE "Disable sustain and repeated automation shortcuts" OFF)
if(PALETTE_REFERENCE)
  target_compile_definitions(Palette PRIVATE PALETTE_REFERENCE)
endif()
