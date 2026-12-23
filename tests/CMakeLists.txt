cmake_minimum_required(VERSION 3.20)
project(SnowMapRouteTests LANGUAGES CXX)

enable_testing()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# These tests use standard assertions, including in Release builds.
if(MSVC)
    add_compile_options(/UNDEBUG)
else()
    add_compile_options(-UNDEBUG)
endif()

set(JSON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/json/single_include"
    CACHE PATH "Directory containing nlohmann/json.hpp")
set(GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src/asi/game")

add_executable(native_route_save native_route_save_test.cpp "${GAME_DIR}/NativeRouteSave.cpp")
target_include_directories(native_route_save PRIVATE "${JSON_DIR}")
add_test(NAME native_route_save COMMAND native_route_save)

add_executable(live_route_format live_route_format.cpp)
add_test(NAME live_route_format COMMAND live_route_format)

if(WIN32)
    add_executable(live_route_display live_route_display.cpp
        "${GAME_DIR}/Waypoints.cpp" "${GAME_DIR}/NativeRouteSave.cpp")
    target_compile_definitions(live_route_display PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(live_route_display PRIVATE "${JSON_DIR}")
    add_test(NAME live_route_display COMMAND live_route_display)
endif()

add_executable(player_heading player_heading.cpp "${GAME_DIR}/PlayerState.cpp")
add_test(NAME player_heading COMMAND player_heading)
