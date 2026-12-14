cmake_minimum_required(VERSION 3.28)
project(perlin_ui_visual_jsonui LANGUAGES CXX)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PerlinJsonUi.cmake")
get_target_property(jsonui_source jsonui SOURCE_DIR)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/jsonui-paths.txt"
    CONTENT "${jsonui_source}/include\n$<TARGET_FILE:jsonui>\n")
