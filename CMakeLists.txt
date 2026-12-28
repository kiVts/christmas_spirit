cmake_minimum_required(VERSION 3.24)
project(christmas_spirit LANGUAGES C CXX)

# Needs the SWML repo: cmake -B build -A x64 -DSWML_SDK_DIR=path/to/swml/sdk -DSWML_GAME_DATA_DIR=path/to/generated/headers
set(SWML_SDK_DIR "" CACHE PATH "SWML SDK folder (the one with SwmlMod.cmake)")
if(NOT EXISTS "${SWML_SDK_DIR}/SwmlMod.cmake")
  message(FATAL_ERROR "Set SWML_SDK_DIR to the SWML SDK folder")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_subdirectory("${SWML_SDK_DIR}" swml_sdk)

swml_add_mod(christmas_spirit SOURCES
  src/snow_mod.cpp
  src/snow_steps.cpp
  src/snow_feet.cpp
  src/snow_render.cpp
  src/snow_light.cpp
  src/snow_extras.cpp
  src/snow_ground.cpp
  src/snow_share_link.cpp
  src/snow_melt.cpp
  src/snow_spray.cpp
  src/snow_pile_view.cpp
  src/snow_aurora.cpp
  src/snow_season.cpp
  src/snow_who.cpp
)
target_include_directories(christmas_spirit PRIVATE src)
