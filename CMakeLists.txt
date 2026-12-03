cmake_minimum_required(VERSION 3.21)
project(RevisitedEngine VERSION 0.1.0 LANGUAGES C CXX)

# Revisited Engine: the general-purpose layers of GT3 Revisited's engine (platform, input,
# rendering, VR, the UI's text and widgets), for apps built on it. An app adds it with
# add_subdirectory and links revisited::engine (and revisited::ui for the UI toolkit).
# The code keeps GT3 Revisited's paths and its gt3r namespace, so that project's fixes to these
# files still apply (docs/UPSTREAM.md).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(REVISITED_DIR ${CMAKE_CURRENT_SOURCE_DIR})

option(GT3R_BUILD_TESTS "Build the engine's unit tests (when it is the top-level project)" ${PROJECT_IS_TOP_LEVEL})

if(IOS)
  set(CMAKE_XCODE_ATTRIBUTE_GCC_WARN_64_TO_32_BIT_CONVERSION NO)
  # libtool notes every file that compiles to nothing without its option (src/xr without GT3R_XR).
  set(GT3R_LIBTOOL_QUIET -no_warning_for_no_symbols)
endif()

include(cmake/Dependencies.cmake)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /MP)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# Engine library: every src/<area>/*.cpp except src/app (the UI toolkit, below).
# ---------------------------------------------------------------------------
file(GLOB_RECURSE GT3R_ENGINE_SOURCES CONFIGURE_DEPENDS ${REVISITED_DIR}/src/*.cpp)
list(FILTER GT3R_ENGINE_SOURCES EXCLUDE REGEX "/src/app/")
add_library(gt3r_engine STATIC ${GT3R_ENGINE_SOURCES})
add_library(revisited::engine ALIAS gt3r_engine)
target_include_directories(gt3r_engine PUBLIC ${REVISITED_DIR}/src)
target_include_directories(gt3r_engine SYSTEM PRIVATE ${REVISITED_DIR}/third_party/stb)
target_link_libraries(gt3r_engine PUBLIC SDL3::SDL3 ZLIB::ZLIB)
if(GT3R_LIBTOOL_QUIET)
  set_target_properties(gt3r_engine PROPERTIES STATIC_LIBRARY_OPTIONS ${GT3R_LIBTOOL_QUIET})
endif()
if(ANDROID)
  target_link_libraries(gt3r_engine PUBLIC mediandk) # formats/mp4_writer.cpp (MediaCodec, MediaMuxer)
endif()
if(APPLE)
  target_link_libraries(gt3r_engine PUBLIC objc) # platform/mac_layer.cpp, mac_dialog.cpp, ios_files.cpp
endif()
if(APPLE AND NOT IOS)
  target_link_libraries(gt3r_engine PUBLIC "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
    "-framework CoreFoundation") # formats/mp4_writer.cpp
endif()
if(IOS)
  target_link_libraries(gt3r_engine PUBLIC "-framework UniformTypeIdentifiers") # ios_files.cpp (UTType)
endif()
# VR headsets (src/xr, docs/dev/VR.md). The code compiles to nothing without GT3R_XR.
if(GT3R_XR)
  target_compile_definitions(gt3r_engine PUBLIC GT3R_XR=1)
  target_include_directories(gt3r_engine SYSTEM PUBLIC ${GT3R_OPENXR_INCLUDE_DIR})
endif()
if(WIN32)
  target_link_libraries(gt3r_engine PUBLIC ws2_32 mfplat mfreadwrite mfuuid ole32) # src/net, mp4_writer
endif()
# The OpenGL ES 3.0 renderer (src/render/gpu_gles.*, docs/dev/RENDERING.md "OpenGL ES"): the
# fallback for PCs whose GPU SDL_GPU has no backend for. It compiles to nothing without GT3R_GLES.
if(WIN32 OR (UNIX AND NOT APPLE AND NOT ANDROID))
  set(_gt3r_gles_default ON)
else()
  set(_gt3r_gles_default OFF)
endif()
option(GT3R_GLES "OpenGL ES 3.0 fallback renderer" ${_gt3r_gles_default})
if(GT3R_GLES)
  target_compile_definitions(gt3r_engine PUBLIC GT3R_GLES=1)
  target_include_directories(gt3r_engine SYSTEM PRIVATE ${REVISITED_DIR}/third_party/khronos)
endif()

# The engine's version (base/app_identity.h's default; an app sets its own name and version).
set(GT3R_VERSION "${PROJECT_VERSION}")
configure_file(${REVISITED_DIR}/cmake/gt3r_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/gt3r_version.h @ONLY)
target_include_directories(gt3r_engine PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ---------------------------------------------------------------------------
# UI fonts, compiled in and rasterised at runtime with stb_truetype (public domain):
# Barlow (SIL OFL 1.1, third_party/fonts/barlow) and the button glyphs of PromptFont
# (SIL OFL 1.1, third_party/fonts/promptfont).
# ---------------------------------------------------------------------------
set(GT3R_UI_FONTS
  ${REVISITED_DIR}/third_party/fonts/barlow/BarlowSemiCondensed-Medium.ttf
  ${REVISITED_DIR}/third_party/fonts/barlow/BarlowCondensed-SemiBold.ttf
  ${REVISITED_DIR}/third_party/fonts/promptfont/promptfont.ttf)
set(GT3R_UI_FONT_SRC ${CMAKE_CURRENT_BINARY_DIR}/generated/ui_font_data.cpp)
list(JOIN GT3R_UI_FONTS "|" _ui_font_files)
add_custom_command(OUTPUT ${GT3R_UI_FONT_SRC}
  COMMAND ${CMAKE_COMMAND} -DOUT=${GT3R_UI_FONT_SRC} -DNAMESPACE=gt3r::font_data
          -DNAMES=kBody|kTitle|kPrompt -DFILES=${_ui_font_files}
          -P ${REVISITED_DIR}/cmake/EmbedFiles.cmake
  DEPENDS ${GT3R_UI_FONTS} ${REVISITED_DIR}/cmake/EmbedFiles.cmake
  COMMENT "Embedding UI fonts"
  VERBATIM)
add_library(gt3r_ui_fonts STATIC ${GT3R_UI_FONT_SRC})
add_library(revisited::ui_fonts ALIAS gt3r_ui_fonts)

# The UI toolkit (src/app: text, widgets, button prompts, the touch overlay, the OpenGL ES probe).
file(GLOB GT3R_UI_SOURCES CONFIGURE_DEPENDS ${REVISITED_DIR}/src/app/*.cpp)
add_library(gt3r_ui STATIC ${GT3R_UI_SOURCES})
add_library(revisited::ui ALIAS gt3r_ui)
target_link_libraries(gt3r_ui PUBLIC gt3r_engine gt3r_ui_fonts)
target_include_directories(gt3r_ui SYSTEM PRIVATE ${REVISITED_DIR}/third_party/stb)

# Windows VR builds: the OpenXR loader an app copies next to its executable (cmake/Dependencies.cmake).
if(GT3R_OPENXR_LOADER AND NOT PROJECT_IS_TOP_LEVEL)
  set(GT3R_OPENXR_LOADER ${GT3R_OPENXR_LOADER} PARENT_SCOPE)
endif()

if(GT3R_BUILD_TESTS AND NOT ANDROID AND NOT IOS)
  enable_testing()
  file(GLOB GT3R_TEST_SOURCES CONFIGURE_DEPENDS ${REVISITED_DIR}/tests/*.cpp)
  add_executable(gt3r_tests ${GT3R_TEST_SOURCES})
  target_link_libraries(gt3r_tests PRIVATE gt3r_ui)
  target_include_directories(gt3r_tests SYSTEM PRIVATE ${REVISITED_DIR}/third_party/stb)
  target_compile_definitions(gt3r_tests PRIVATE GT3R_SOURCE_DIR="${REVISITED_DIR}")
  add_test(NAME unit COMMAND gt3r_tests)
endif()
