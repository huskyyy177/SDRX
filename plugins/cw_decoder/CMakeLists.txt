add_library(cw_decoder MODULE cw_decoder.cpp)
target_include_directories(cw_decoder PRIVATE "${CMAKE_SOURCE_DIR}/src/plugin")
target_compile_definitions(cw_decoder PRIVATE SDRX_PLUGIN_BUILD)
set_target_properties(cw_decoder PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins")
