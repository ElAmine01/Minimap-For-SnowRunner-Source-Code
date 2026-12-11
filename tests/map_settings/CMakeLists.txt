cmake_minimum_required(VERSION 3.20)
project(SnowMapSettingsTest LANGUAGES CXX)

enable_testing()
set(JSON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/json" CACHE PATH
    "Directory containing nlohmann/json.hpp")
add_executable(map_settings
    map_settings.cpp
    ../../src/asi/core/Config.cpp
    ../../src/asi/core/Logger.cpp
)
target_compile_features(map_settings PRIVATE cxx_std_17)
target_compile_definitions(map_settings PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(map_settings PRIVATE "${JSON_DIR}")
target_link_libraries(map_settings PRIVATE shlwapi)
add_test(NAME map_settings COMMAND map_settings "${CMAKE_CURRENT_BINARY_DIR}/map-settings-test.json")
