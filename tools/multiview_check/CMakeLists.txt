# The multiview check: cmake -S tools/multiview_check -B build-mv -DSDL_SOURCE=<SDL with the multiview patch>
cmake_minimum_required(VERSION 3.21)
project(multiview_check C)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory(${SDL_SOURCE} sdl EXCLUDE_FROM_ALL)
add_executable(multiview_check main.c)
target_link_libraries(multiview_check PRIVATE SDL3::SDL3-static)
find_program(GLSLANG glslangValidator REQUIRED)
foreach(s mv.vert mv.frag plain.vert)
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/${s}.spv
    COMMAND ${GLSLANG} -V --target-env vulkan1.1 -o ${CMAKE_BINARY_DIR}/${s}.spv ${CMAKE_CURRENT_SOURCE_DIR}/${s}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${s})
  list(APPEND SPV ${CMAKE_BINARY_DIR}/${s}.spv)
endforeach()
add_custom_target(multiview_shaders ALL DEPENDS ${SPV})
