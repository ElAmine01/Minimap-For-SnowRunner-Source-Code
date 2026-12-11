cmake_minimum_required(VERSION 3.20)
project(SnowMapTests LANGUAGES CXX)

enable_testing()
add_executable(player_heading player_heading.cpp ../src/asi/game/PlayerState.cpp)
target_compile_features(player_heading PRIVATE cxx_std_17)
add_test(NAME player_heading COMMAND player_heading)


set(JSON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/json/single_include" CACHE PATH
    "Directory containing nlohmann/json.hpp")
add_subdirectory(map_settings)

add_executable(native_route_save native_route_save_test.cpp ../src/asi/game/NativeRouteSave.cpp)
target_compile_features(native_route_save PRIVATE cxx_std_17)
target_include_directories(native_route_save PRIVATE "${JSON_DIR}")
if(MSVC)
    target_compile_options(native_route_save PRIVATE /UNDEBUG)
else()
    target_compile_options(native_route_save PRIVATE -UNDEBUG)
endif()
add_test(NAME native_route_save COMMAND native_route_save)

add_executable(map_locations map_locations.cpp ../src/asi/game/MapLocations.cpp)
target_compile_features(map_locations PRIVATE cxx_std_17)
target_compile_definitions(map_locations PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME map_locations COMMAND map_locations "${CMAKE_CURRENT_BINARY_DIR}/map-locations-fixture.pak")

# Pass -DIMGUI_DIR when the application dependencies live outside third_party.
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imgui" CACHE PATH "ImGui source directory")
if(EXISTS "${IMGUI_DIR}/imgui.h")
    add_executable(map_background map_background.cpp
        "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp")
    target_compile_features(map_background PRIVATE cxx_std_17)
    target_include_directories(map_background PRIVATE "${IMGUI_DIR}")
    add_test(NAME map_background COMMAND map_background)
else()
    message(STATUS "Set IMGUI_DIR to the project's Dear ImGui checkout to run map_background")
endif()

add_executable(live_route_format live_route_format.cpp)
target_compile_features(live_route_format PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(live_route_format PRIVATE /UNDEBUG)
else()
    target_compile_options(live_route_format PRIVATE -UNDEBUG)
endif()
add_test(NAME live_route_format COMMAND live_route_format)

if(WIN32)
    add_executable(live_route_display live_route_display.cpp
        ../src/asi/game/Waypoints.cpp ../src/asi/game/NativeRouteSave.cpp)
    target_compile_features(live_route_display PRIVATE cxx_std_17)
    target_compile_definitions(live_route_display PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(live_route_display PRIVATE "${JSON_DIR}")
    if(MSVC)
        target_compile_options(live_route_display PRIVATE /UNDEBUG)
    else()
        target_compile_options(live_route_display PRIVATE -UNDEBUG)
    endif()
    add_test(NAME live_route_display COMMAND live_route_display)
endif()
