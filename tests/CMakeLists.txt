# Keep the test processor out of the application's plugin search path.
add_executable(sdrx_spectrum_bench EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/tools/spectrum_bench.cpp")
target_link_libraries(sdrx_spectrum_bench PRIVATE sdrx_core)
set_target_properties(sdrx_spectrum_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")

add_library(sdrx_test_gain MODULE test_gain_plugin.c)
target_include_directories(sdrx_test_gain PRIVATE "${CMAKE_SOURCE_DIR}/src/plugin")
target_compile_definitions(sdrx_test_gain PRIVATE SDRX_PLUGIN_BUILD)
set_target_properties(sdrx_test_gain PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixture-plugins/$<CONFIG>"
)

add_executable(sdrx_rx_replay "${CMAKE_SOURCE_DIR}/tools/rx_replay.cpp")
target_link_libraries(sdrx_rx_replay PRIVATE sdrx_core)
set_target_properties(sdrx_rx_replay PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")

add_executable(sdrx_tests
    test_workflows.cpp
    test_workbench.cpp
    test_narrowband.cpp
    test_radio_input.cpp
    test_rotator.cpp
    test_dsc.cpp
    test_vst.cpp
    test_fft.cpp
    test_signal_tools.cpp
    test_cat.cpp
    test_ring.cpp
    test_stream_kernels.cpp
    test_dsp.cpp
    test_wav.cpp
    test_golden.cpp
    test_config.cpp
    test_plugin.cpp
    test_engine.cpp
    test_soapy.cpp
    test_liquid.cpp
    test_stereo.cpp
    test_conditioner.cpp
    test_rds.cpp
    test_rds_groups.cpp
    test_raw.cpp
    test_sigmf.cpp
    test_recording_features.cpp
    test_receiver_features.cpp
    test_iq_correction.cpp
    test_bandplan.cpp
    test_classifier.cpp
)

target_link_libraries(sdrx_tests PRIVATE sdrx_core Catch2::Catch2WithMain Qt6::Core Qt6::Network)

target_compile_definitions(sdrx_tests PRIVATE
    SDRX_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
    SDRX_DEMO_WAV="${CMAKE_SOURCE_DIR}/demo/demo_nfm_240k.wav"
    SDRX_DEMO_PLUGIN="$<TARGET_FILE:demo_agc>"
    SDRX_TEST_GAIN_PLUGIN="$<TARGET_FILE:sdrx_test_gain>"
)

set_target_properties(sdrx_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

add_dependencies(sdrx_tests sdrx sdrx_test_gain)

add_test(NAME sdrx_tests COMMAND sdrx_tests)
add_test(NAME sdrx_controller_tests COMMAND sdrx --self-test -platform offscreen)
set_tests_properties(sdrx_tests sdrx_controller_tests PROPERTIES TIMEOUT 120)

add_test(NAME sdrx_workbench_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/native-workbench-ui" --verify-native-radio -platform offscreen)
set_tests_properties(sdrx_workbench_ui PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QUICK_BACKEND=software")

if(WIN32)
    set_property(TEST sdrx_workbench_ui APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
endif()

add_test(NAME sdrx_receiver_settings_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/receiver-settings-ui" --verify-receiver-settings -platform offscreen)
set_tests_properties(sdrx_receiver_settings_ui PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QUICK_BACKEND=software")
if(WIN32)
    set_property(TEST sdrx_receiver_settings_ui APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
endif()
