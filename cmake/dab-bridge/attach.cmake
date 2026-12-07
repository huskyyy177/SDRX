# Add the SDRX adapter to the same DLL as the C++ receiver.
function(sdrx_dab_target)
    set_property(TARGET dab_lib PROPERTY CXX_STANDARD 17)
    target_sources(dab_lib PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/bridge.cpp" "${CMAKE_SOURCE_DIR}/../devices/device-handler.cpp")
    set_target_properties(dab_lib PROPERTIES PREFIX "" OUTPUT_NAME "sdrx_dab")
    target_link_options(dab_lib PRIVATE -static -static-libgcc -static-libstdc++)
endfunction()
cmake_language(DEFER CALL sdrx_dab_target)
