add_executable(sdrx_audio_tests test_audio_analysis.cpp)
target_link_libraries(sdrx_audio_tests PRIVATE sdrx_audio_analysis Catch2::Catch2WithMain)
set_target_properties(sdrx_audio_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
add_test(NAME sdrx_audio_tests COMMAND sdrx_audio_tests)

add_executable(sdrx_instrument_tests test_instruments.cpp test_signal_measurements.cpp test_mission.cpp)
target_link_libraries(sdrx_instrument_tests PRIVATE sdrx_core Catch2::Catch2WithMain Qt6::Core)
set_target_properties(sdrx_instrument_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
add_test(NAME sdrx_instrument_tests COMMAND sdrx_instrument_tests)

# Keep the test processor out of the application's plugin search path.
add_executable(sdrx_spectrum_bench EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/tools/spectrum_bench.cpp")
target_link_libraries(sdrx_spectrum_bench PRIVATE sdrx_core FFTW3::fftw3f)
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

add_library(sdrx_test_slow MODULE test_slow_plugin.cpp)
target_include_directories(sdrx_test_slow PRIVATE "${CMAKE_SOURCE_DIR}/src/plugin")
target_compile_definitions(sdrx_test_slow PRIVATE SDRX_PLUGIN_BUILD)
set_target_properties(sdrx_test_slow PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fixture-plugins/$<CONFIG>")
add_executable(sdrx_test_decoder decoder_tail.cpp)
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
    SDRX_TEST_DECODER="$<TARGET_FILE:sdrx_test_decoder>"
    SDRX_TEST_SLOW_PLUGIN="$<TARGET_FILE:sdrx_test_slow>"
    SDRX_TEST_GAIN_PLUGIN="$<TARGET_FILE:sdrx_test_gain>"
)

set_target_properties(sdrx_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
)

add_dependencies(sdrx_tests sdrx sdrx_audio_tests sdrx_instrument_tests sdrx_test_gain sdrx_test_decoder sdrx_test_slow)

add_test(NAME sdrx_tests COMMAND sdrx_tests)
add_test(NAME sdrx_controller_tests COMMAND sdrx --self-test -platform offscreen)
set_tests_properties(sdrx_tests sdrx_controller_tests PROPERTIES TIMEOUT 240)
if(SDRX_REQUIRE_BUNDLED)
    add_test(NAME sdrx_runtime_manifest COMMAND "${CMAKE_COMMAND}" "-DROOT=$<TARGET_FILE_DIR:sdrx>"
        "-DMODULE=${CMAKE_BINARY_DIR}/bin/lib/SoapySDR/modules${SOAPY_SDR_ABI_VERSION}/rtlsdrSupport.dll" "-DPROJECT_ROOT=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Runtime.cmake")
endif()

add_test(NAME sdrx_workbench_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/native-workbench-ui" --verify-native-radio -platform offscreen)
add_test(NAME sdrx_mission_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-ui" --verify-mission -platform offscreen)
add_test(NAME sdrx_mission_pass COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-pass" --verify-geo-session -platform offscreen)
add_test(NAME sdrx_mission_apt COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-apt" --verify-mission-apt -platform offscreen)
add_test(NAME sdrx_mission_packet COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-packet" --verify-mission-packet -platform offscreen)
add_test(NAME sdrx_mission_delayed COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-delayed" --verify-mission-delayed -platform offscreen)
add_test(NAME sdrx_mission_review COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/mission-review" --verify-mission-review -platform offscreen)
set(mission_checks sdrx_mission_ui sdrx_mission_pass sdrx_mission_apt sdrx_mission_packet sdrx_mission_delayed sdrx_mission_review)
find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME sdrx_mission_mcp COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_CURRENT_SOURCE_DIR}/mission_mcp.py" "$<TARGET_FILE:sdrx>")
    list(APPEND mission_checks sdrx_mission_mcp)
endif()
set_tests_properties(${mission_checks} PROPERTIES TIMEOUT 70 ENVIRONMENT "QT_QUICK_BACKEND=software")
if(Python3_Interpreter_FOUND)
    set_tests_properties(sdrx_mission_mcp PROPERTIES TIMEOUT 150)
endif()
set_tests_properties(sdrx_workbench_ui PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QUICK_BACKEND=software")

if(WIN32)
    set_property(TEST ${mission_checks} sdrx_workbench_ui APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
endif()

add_test(NAME sdrx_analysis_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/analysis-ui" --verify-analysis -platform offscreen)
add_test(NAME sdrx_ofdm_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/ofdm-ui" --verify-ofdm -platform offscreen)
add_test(NAME sdrx_update_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/update-ui" --verify-releases -platform offscreen)
add_test(NAME sdrx_instrument_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/instrument-ui" --verify-instruments -platform offscreen)
add_test(NAME sdrx_external_audio COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/external-audio-ui" --verify-external-audio -platform offscreen)
add_test(NAME sdrx_coherent_pair COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/coherent-pair-ui" --verify-coherent-pair -platform offscreen)
add_test(NAME sdrx_event_archive COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/event-archive-ui" --verify-event-archive -platform offscreen)
add_test(NAME sdrx_reference_vsa COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/reference-vsa" --verify-reference-vsa -platform offscreen)
add_test(NAME sdrx_metrology_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/metrology-ui" --verify-metrology -platform offscreen)
set_tests_properties(sdrx_instrument_ui sdrx_external_audio sdrx_update_ui sdrx_ofdm_ui sdrx_metrology_ui sdrx_reference_vsa sdrx_event_archive sdrx_coherent_pair PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QUICK_BACKEND=software")
if(WIN32)
    set_property(TEST sdrx_instrument_ui sdrx_external_audio sdrx_update_ui sdrx_ofdm_ui sdrx_metrology_ui sdrx_reference_vsa sdrx_event_archive sdrx_coherent_pair APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
endif()
add_test(NAME sdrx_audio_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-ui" --verify-audio-analyzer -platform offscreen)
add_test(NAME sdrx_audio_reference COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-reference" --verify-audio-reference -platform offscreen)
add_test(NAME sdrx_audio_response COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-response" --verify-audio-response -platform offscreen)
set_tests_properties(sdrx_analysis_ui sdrx_audio_ui sdrx_audio_reference sdrx_audio_response PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QUICK_BACKEND=software")
add_test(NAME sdrx_receiver_settings_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/receiver-settings-ui" --verify-receiver-settings -platform offscreen)
add_test(NAME sdrx_network_timeout_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/network-timeout-ui" --verify-network-timeout -platform offscreen)
set_tests_properties(sdrx_receiver_settings_ui sdrx_network_timeout_ui PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QUICK_BACKEND=software")
if(WIN32)
    add_test(NAME sdrx_audio_clips COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-clips" --verify-audio-clips -platform offscreen)
    add_test(NAME sdrx_audio_capture COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-capture" --verify-tap-recording -platform offscreen)
    set_tests_properties(sdrx_audio_clips sdrx_audio_capture PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
    set_property(TEST sdrx_receiver_settings_ui sdrx_network_timeout_ui sdrx_analysis_ui sdrx_audio_ui sdrx_audio_reference sdrx_audio_response APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
    # The software Qt Quick backend skips QQuickRhiItem and never uploads rows.
    add_test(NAME sdrx_waterfall_ui COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/waterfall-ui" --verify-waterfall -platform offscreen)
    add_test(NAME sdrx_audio_gpu COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-gpu" --verify-audio-gpu -platform offscreen)
    add_test(NAME sdrx_audio_palette COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-palette" --verify-audio-palette -platform offscreen)
    add_test(NAME sdrx_measurement_filter COMMAND sdrx --smoke-test "${CMAKE_BINARY_DIR}/audio-filter" --verify-measurement-filter -platform offscreen)
    set_tests_properties(sdrx_waterfall_ui sdrx_audio_gpu sdrx_audio_palette sdrx_measurement_filter PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QUICK_BACKEND=rhi;QSG_RHI_BACKEND=d3d11;QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
endif()

# Without windeployqt the executable still has app-local Qt DLLs. Qt
# resolves its prefix there, so PATH alone does not locate the kit plugins.
if(WIN32 AND NOT SDRX_DEPLOY_QT)
    get_target_property(sdrx_test_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(sdrx_test_bin "${sdrx_test_qmake}" DIRECTORY)
    get_filename_component(sdrx_test_qt "${sdrx_test_bin}" DIRECTORY)
    set_property(TEST ${mission_checks} APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${sdrx_test_bin}"
        "QT_PLUGIN_PATH=path_list_prepend:${sdrx_test_qt}/plugins"
        "QML_IMPORT_PATH=path_list_prepend:${sdrx_test_qt}/qml")
    set_property(TEST sdrx_tests sdrx_controller_tests sdrx_workbench_ui sdrx_receiver_settings_ui sdrx_network_timeout_ui sdrx_analysis_ui sdrx_instrument_ui sdrx_external_audio sdrx_update_ui sdrx_ofdm_ui sdrx_metrology_ui sdrx_reference_vsa sdrx_event_archive sdrx_coherent_pair sdrx_audio_ui sdrx_audio_reference sdrx_audio_response sdrx_audio_clips sdrx_audio_capture sdrx_waterfall_ui sdrx_audio_gpu sdrx_audio_palette sdrx_measurement_filter
        APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${sdrx_test_bin}"
        "QT_PLUGIN_PATH=path_list_prepend:${sdrx_test_qt}/plugins"
        "QML_IMPORT_PATH=path_list_prepend:${sdrx_test_qt}/qml")
endif()

target_compile_definitions(sdrx_tests PRIVATE
    SDRX_REQUIRE_BUNDLED=$<BOOL:${SDRX_REQUIRE_BUNDLED}>
    SDRX_REQUIRE_LOCAL_FIXTURES=$<BOOL:${SDRX_REQUIRE_LOCAL_FIXTURES}>)
if(WIN32)
    # The fixture host gets its own application directory. Never put fake
    # codecs in the receiver, the plugin directory or the installation.
    set(fault_dir "${CMAKE_CURRENT_BINARY_DIR}/codec-faults/$<CONFIG>")
    add_library(sdrx_broken_codec MODULE bad_codec.cpp)
    add_library(sdrx_wrong_abi MODULE bad_codec.cpp)
    target_compile_definitions(sdrx_wrong_abi PRIVATE WRONG_ABI=1)
    set_target_properties(sdrx_broken_codec PROPERTIES OUTPUT_NAME sdrx_dvoice)
    set_target_properties(sdrx_wrong_abi sdrx_broken_codec PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${fault_dir}")
    add_executable(sdrx_codec_faults codec_faults.cpp)
    target_link_libraries(sdrx_codec_faults PRIVATE sdrx_core Qt6::Core)
    set_target_properties(sdrx_codec_faults PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${fault_dir}")
    add_dependencies(sdrx_codec_faults sdrx_wrong_abi sdrx_broken_codec)
    add_dependencies(sdrx_tests sdrx_codec_faults)
    add_test(NAME sdrx_codec_faults COMMAND sdrx_codec_faults)
    set_tests_properties(sdrx_codec_faults PROPERTIES TIMEOUT 10
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:sdrx>")
endif()
