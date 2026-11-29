cmake_minimum_required(VERSION 3.16)

set(ENV{PYTHONUTF8} 1)
set(EXTRA_COMPONENT_DIRS "components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(shackclock)

# LVGL's default assert handler spins forever, which freezes the screen with no clue why.
# Abort instead (see tools/lvgl_include/shackclock_lv_assert.h): the panic handler prints a
# backtrace and the board restarts.
idf_component_get_property(lvgl_lib lvgl__lvgl COMPONENT_LIB)
target_include_directories(${lvgl_lib} PUBLIC "${CMAKE_SOURCE_DIR}/tools/lvgl_include")
