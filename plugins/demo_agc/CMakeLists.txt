add_library(demo_agc MODULE demo_agc.cpp)

target_include_directories(demo_agc PRIVATE "${CMAKE_SOURCE_DIR}/src/plugin")
target_compile_definitions(demo_agc PRIVATE SDRX_PLUGIN_BUILD)

set_target_properties(demo_agc PROPERTIES
    PREFIX ""
    OUTPUT_NAME "demo_agc"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins"
)
