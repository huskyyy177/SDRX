set(SDRX_ORBIT_SOURCES CoordGeodetic CoordTopocentric DateTime DecayedException Eci Globals Observer OrbitalElements SatelliteException SGP4 SolarPosition TimeSpan Tle TleException Util Vector)
list(TRANSFORM SDRX_ORBIT_SOURCES APPEND ".cpp")
list(TRANSFORM SDRX_ORBIT_SOURCES PREPEND "${CMAKE_SOURCE_DIR}/third_party/libsgp4/")
add_library(sdrx_orbit STATIC ${SDRX_ORBIT_SOURCES})
target_include_directories(sdrx_orbit PUBLIC "${CMAKE_SOURCE_DIR}/third_party/libsgp4")

set(FT8_DIR "${CMAKE_SOURCE_DIR}/third_party/ft8")
add_library(sdrx_ft8 STATIC
    "${FT8_DIR}/constants.c" "${FT8_DIR}/crc.c" "${FT8_DIR}/decode.c"
    "${FT8_DIR}/ldpc.c" "${FT8_DIR}/message.c" "${FT8_DIR}/text.c")
set_target_properties(sdrx_ft8 PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(sdrx_ft8 INTERFACE "${FT8_DIR}")

add_library(sdrx_geo STATIC radio/Navigation.cpp geo/OrbitCatalog.cpp geo/GeoArchive.cpp geo/MissionDocument.cpp)
target_include_directories(sdrx_geo PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sdrx_geo PUBLIC Qt6::Core Qt6::Sql PRIVATE sdrx_orbit)

set(SDRX_CORE_SOURCES
    radio/Rotator.cpp
    radio/ShuttleDial.cpp
    core/SerialPort.cpp
    radio/RadioInput.cpp
    radio/RemoteFrames.cpp
    radio/M17Modem.cpp
    radio/DigitalVoice.cpp
    radio/FreeDv.cpp
    radio/Transmit.cpp
    radio/TxOutput.cpp
    radio/Packet.cpp
    radio/PacketTrial.cpp
    radio/Dsc.cpp
    radio/Aircraft.cpp
    radio/AcarsReceiver.cpp
    radio/AprsNetwork.cpp
    radio/StreamDecoder.cpp
    radio/AisBurst.cpp
    radio/ChirpModem.cpp
    radio/DvbTransport.cpp
    radio/Terrestrial.cpp
    radio/Navtex.cpp
    radio/Narrowband.cpp
    radio/RadioClock.cpp
    radio/DroneBurstMeter.cpp
    radio/Observatory.cpp
    radio/AnalogTelevision.cpp
    radio/Ft8Receiver.cpp
    radio/BroadcastReceiver.cpp
    radio/BroadcastApps.cpp
    radio/GeoReceivers.cpp
    radio/NativeChannel.cpp
    radio/SignalAnalysis.cpp
    radio/AngelVoice.cpp
    core/SampleSource.cpp
    core/RecordingTimeline.cpp
    core/BurstCapture.cpp
    core/IqTrigger.cpp
    core/CoherentCapture.cpp
    core/PairSpectrum.cpp
    core/SoapySource.cpp
    core/RxBuffers.cpp
    core/RtlTcpSource.cpp
    core/NetworkIqSource.cpp
    core/AorIqSource.cpp
    core/SharedIq.cpp
    core/ReceiverEngine.cpp
    dsp/Simd.cpp
    dsp/SimdAvx2.cpp
    dsp/GpuFft.cpp
    dsp/SpectrumEngine.cpp
    dsp/SpectrumDensity.cpp
    dsp/SpectrumEvents.cpp
    dsp/SignalSurvey.cpp
    dsp/Fir.cpp
    dsp/Resampler.cpp
    dsp/ChannelProbe.cpp
    dsp/ZoomSpectrum.cpp
    dsp/Constellation.cpp
    dsp/FrequencySymbols.cpp
    dsp/VectorAnalyzer.cpp
    dsp/OfdmAnalyzer.cpp
    dsp/SpectralCorrelation.cpp
    dsp/IfProcessor.cpp
    dsp/Demodulator.cpp
    dsp/LiquidDsp.cpp
    dsp/WfmStereoDecoder.cpp
    dsp/SignalConditioner.cpp
    dsp/RdsDecoder.cpp
    dsp/RdsGroups.cpp
    dsp/SignalClassifier.cpp
    audio/AudioOutput.cpp
    audio/AudioStreamBus.cpp
    audio/AnalysisInput.cpp
    audio/TapRecorder.cpp
    audio/AudioClip.cpp
    audio/AudioIqSource.cpp
    audio/VstEffect.cpp
    audio/FuncubeControl.cpp
    audio/MiniaudioImpl.cpp
    config/AppConfig.cpp
    log/Log.cpp
    log/Metrics.cpp
    plugin/PluginManager.cpp
    plugin/PluginWorker.cpp
)

find_package(xsimd CONFIG REQUIRED)
add_subdirectory(analysis)
add_library(sdrx_core STATIC ${SDRX_CORE_SOURCES})
target_include_directories(sdrx_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${CMAKE_SOURCE_DIR}/third_party/vst3-api")
target_link_libraries(sdrx_core PUBLIC sdrx_geo spdlog::spdlog tomlplusplus::tomlplusplus sdrx_audio_analysis
                                  PRIVATE xsimd Qt6::Network sdrx_orbit sdrx_ft8)
if(SDRX_WITH_LIQUID AND WIN32)
    target_compile_definitions(sdrx_core PRIVATE SDRX_WITH_LIQUID=1)
else()
    target_compile_definitions(sdrx_core PRIVATE SDRX_WITH_LIQUID=0)
endif()
if(SDRX_WITH_SOAPY AND SoapySDR_FOUND)
    target_compile_definitions(sdrx_core PUBLIC SDRX_HAS_SOAPY=1)
    target_link_libraries(sdrx_core PUBLIC SoapySDR)
else()
    target_compile_definitions(sdrx_core PUBLIC SDRX_HAS_SOAPY=0)
endif()

find_path(MINIAUDIO_INCLUDE_DIR NAMES miniaudio.h REQUIRED)
target_include_directories(sdrx_core PRIVATE "${MINIAUDIO_INCLUDE_DIR}")

if(MSVC)
    set_source_files_properties(dsp/SimdAvx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2;$<$<CONFIG:Release>:/GL->")
else()
    set_source_files_properties(dsp/SimdAvx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;$<$<CONFIG:Release>:-fno-lto>")
endif()

if(WIN32)
    find_path(SDRX_CUDA_HEADERS cufft.h HINTS "$ENV{CUDA_PATH}/include")
    if(SDRX_CUDA_HEADERS AND EXISTS "${SDRX_CUDA_HEADERS}/cuda_runtime_api.h")
        target_include_directories(sdrx_core SYSTEM PRIVATE "${SDRX_CUDA_HEADERS}")
        target_compile_definitions(sdrx_core PRIVATE SDRX_CUFFT_HEADERS=1)
    endif()
    target_link_libraries(sdrx_core PRIVATE ole32 winmm setupapi hid avrt windowsapp)
endif()

set(SDRX_QML_FILES
    "${CMAKE_SOURCE_DIR}/qml/Main.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/Card.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ControlDeck.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SoapyControls.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/DiagnosticsDrawer.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ReceiverCheck.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PluginList.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/FlatButton.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/FrequencyDialog.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/FrequencyWheelField.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/LabeledSlider.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/RefreshRateSlider.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SelectField.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/NumberField.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/InputField.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SignalTools.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ZoomView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/VectorView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/MeasurementTrace.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/OfdmView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PairView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/BitComparison.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/AudioAnalyzer.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/AudioInputPanel.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SpectrumDensityView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SpectrumEventsView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/TriggerView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ProbePlot.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ChannelPlot.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SettingsDialog.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/WorkspaceWindow.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/NetworkCheckPanel.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/ReleasePanel.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/RadioWorkbench.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/GeoWorkspace.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/MissionCenter.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SignalEvidence.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/DecoderHub.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PassQueue.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PropagationPanel.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/RotatorControls.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/StationHardware.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/StationMap.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/MapCallout.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SkyView.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PassPlot.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/TsVideo.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/TransportViewer.qml"
    "${CMAKE_SOURCE_DIR}/qml/maps/earth.png"
    "${CMAKE_SOURCE_DIR}/qml/maps/relief.jpg"
    "${CMAKE_SOURCE_DIR}/qml/maps/chart-lines.bin"
    "${CMAKE_SOURCE_DIR}/qml/maps/places.json"
    "${CMAKE_SOURCE_DIR}/qml/components/RtlTcpControls.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/NetworkIqControls.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/LocalIqControls.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/RawFileDialog.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/PanadapterCard.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/SegmentedControl.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/StationManager.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/BookmarkEditor.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/StatusBar.qml"
    "${CMAKE_SOURCE_DIR}/qml/components/TopBar.qml"
)

qt_add_executable(sdrx
    app/main.cpp
    app/ReceiverBenchmark.cpp
    app/AudioBenchmark.cpp
    app/AppController.cpp
    app/AudioAnalyzerModel.cpp
    app/NetworkCheck.cpp
    app/ReleaseCheck.cpp
    app/PairAnalyzer.cpp
    app/StationInstruments.cpp
    app/AppControllerDevice.cpp
    app/ReceiverCheck.cpp
    app/AppControllerSource.cpp
    app/AppControllerFileSource.cpp
    app/AppControllerRecording.cpp
    app/AppControllerSchedule.cpp
    app/NearbyStations.cpp app/NearbyStations.h
    app/AppControllerBursts.cpp
    app/AppControllerBank.cpp
    app/AppControllerRadio.cpp
    app/GeoService.cpp
    app/MissionSurvey.cpp
    app/MissionCenter.cpp
    app/MissionReport.cpp
    app/McpServer.cpp
    app/McpTools.cpp
    app/AppControllerCalibration.cpp
    app/AppControllerCat.cpp
    app/AppControllerBookmarks.cpp
    app/AppControllerWorkspace.cpp
    app/CatSerial.cpp
    app/RigControl.cpp
    app/RemoteControl.cpp
    app/AppControllerTdoa.cpp
    app/AppControllerAnalysis.cpp
    app/AppControllerInstruments.cpp
    app/SpectrumMonitor.cpp
    app/AppControllerTrigger.cpp
    app/AppControllerSettings.cpp
    app/SmokeTest.cpp
    app/ReceiverBench.cpp
    ui/EarthSurface.cpp
    ui/RasterTiles.cpp
    ui/ProgrammeGuide.cpp
    ui/AudioPlot.cpp
    ui/AudioWaterfall.cpp
    ui/SpectrumItem.cpp
    ui/ScfPlot.h
    ui/Palette.cpp
    ui/Theme.cpp
)

find_package(gRPC CONFIG REQUIRED)
find_package(Protobuf CONFIG REQUIRED)
find_package(ixwebsocket CONFIG REQUIRED)
set(receiver_proto_dir "${CMAKE_SOURCE_DIR}/api")
set(receiver_proto_cc "${CMAKE_CURRENT_BINARY_DIR}/receiver.pb.cc" "${CMAKE_CURRENT_BINARY_DIR}/receiver.grpc.pb.cc")
add_custom_command(OUTPUT ${receiver_proto_cc} "${CMAKE_CURRENT_BINARY_DIR}/receiver.pb.h" "${CMAKE_CURRENT_BINARY_DIR}/receiver.grpc.pb.h"
    COMMAND protobuf::protoc "--proto_path=${receiver_proto_dir}" "--cpp_out=${CMAKE_CURRENT_BINARY_DIR}"
            "--grpc_out=${CMAKE_CURRENT_BINARY_DIR}" "--plugin=protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>" receiver.proto
    DEPENDS "${receiver_proto_dir}/receiver.proto" protobuf::protoc gRPC::grpc_cpp_plugin VERBATIM)
target_sources(sdrx PRIVATE ${receiver_proto_cc})
target_include_directories(sdrx PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(sdrx PRIVATE
    gRPC::grpc++ protobuf::libprotobuf ixwebsocket::ixwebsocket
    sdrx_core
    Qt6::Core
    Qt6::Concurrent
    Qt6::Gui
    Qt6::Network
    Qt6::Sql
    Qt6::GuiPrivate
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
)

if(WIN32)
    find_program(SDRX_FRAMEWORK_CSC NAMES csc.exe HINTS "$ENV{SystemRoot}/Microsoft.NET/Framework64/v4.0.30319" NO_DEFAULT_PATH)
    if(SDRX_FRAMEWORK_CSC)
        set(bridge_exe "${CMAKE_CURRENT_BINARY_DIR}/managed/SdrxSharpBridge.exe")
        set(bridge_x86 "${CMAKE_CURRENT_BINARY_DIR}/managed/SdrxSharpBridge32.exe")
        add_custom_command(OUTPUT "${bridge_exe}" "${bridge_x86}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/managed"
            COMMAND "${SDRX_FRAMEWORK_CSC}" /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001
                /reference:System.Windows.Forms.dll /reference:System.Drawing.dll "/out:${bridge_exe}"
                SharpBridge.cs
            COMMAND "${SDRX_FRAMEWORK_CSC}" /nologo /target:winexe /platform:x86 /optimize+ /codepage:65001
                /reference:System.Windows.Forms.dll /reference:System.Drawing.dll "/out:${bridge_x86}" SharpBridge.cs
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/tools/sharp-bridge"
            DEPENDS "${CMAKE_SOURCE_DIR}/tools/sharp-bridge/SharpBridge.cs" VERBATIM)
        add_custom_target(sdrx_sharp_bridge DEPENDS "${bridge_exe}" "${bridge_x86}")
        add_dependencies(sdrx sdrx_sharp_bridge)
        add_custom_command(TARGET sdrx POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${bridge_exe}" "${bridge_x86}" "$<TARGET_FILE_DIR:sdrx>")
        install(FILES "${bridge_exe}" "${bridge_x86}" DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
    endif()
endif()

target_compile_definitions(sdrx PRIVATE SDRX_VERSION="${PROJECT_VERSION}")

find_package(Qt6 REQUIRED COMPONENTS LinguistTools)
qt_add_lrelease(sdrx TS_FILES "${CMAKE_SOURCE_DIR}/i18n/sdrx_en.ts" QM_FILES_OUTPUT_VARIABLE sdrx_qm)
qt_add_resources(sdrx "sdrx_translations" PREFIX "/i18n" BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${sdrx_qm})

# The supplied artwork contains SVG data under its original .png filename.
set(sdrx_crest "${CMAKE_SOURCE_DIR}/Real_Madrid_CF.png")
set_source_files_properties("${sdrx_crest}" PROPERTIES QT_RESOURCE_ALIAS crest.svg)
qt_add_resources(sdrx "sdrx_brand" PREFIX "/brand" FILES "${sdrx_crest}")
qt_add_resources(sdrx "broadcast_codes" PREFIX "/schedule" BASE "${CMAKE_CURRENT_SOURCE_DIR}/app" FILES app/eibi-codes.json)

qt_add_resources(sdrx "sdrx_qml"
    PREFIX "/qml"
    BASE "${CMAKE_SOURCE_DIR}/qml"
    FILES ${SDRX_QML_FILES}
)

qt6_add_shaders(sdrx "sdrx_shaders"
    PREFIX "/shaders"
    BASE "${CMAKE_SOURCE_DIR}/shaders"
    FILES
        "${CMAKE_SOURCE_DIR}/shaders/panadapter.vert"
        "${CMAKE_SOURCE_DIR}/shaders/panadapter.frag"
        "${CMAKE_SOURCE_DIR}/shaders/audio-waterfall.frag"
    GLSL 440
    HLSL 50
)

set_target_properties(sdrx PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:sdrx>"
    WIN32_EXECUTABLE TRUE
)

if(SDRX_WITH_SOAPY AND SoapySDR_FOUND)
    add_custom_command(TARGET sdrx POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/licenses/libairspy.txt"
            "$<TARGET_FILE_DIR:sdrx>/licenses/libairspy.txt"
        VERBATIM
    )
endif()

if(SDRX_WITH_LIQUID AND WIN32)
    if(EXISTS "${SDRX_LIQUID_DLL}")
        add_custom_command(TARGET sdrx POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_LIQUID_DLL}"
                "$<TARGET_FILE_DIR:sdrx>/libliquid.dll"
            COMMENT "Deploying optional liquid-dsp FM backend"
        )
        get_filename_component(SDRX_LIQUID_BIN_DIR "${SDRX_LIQUID_DLL}" DIRECTORY)
        if(EXISTS "${SDRX_LIQUID_BIN_DIR}/../share/liquid-dsp/LICENSE")
            add_custom_command(TARGET sdrx POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses/liquid-dsp"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${SDRX_LIQUID_BIN_DIR}/../share/liquid-dsp/LICENSE"
                    "$<TARGET_FILE_DIR:sdrx>/licenses/liquid-dsp/LICENSE"
            )
        endif()
        message(STATUS "SDRX: deploying liquid-dsp from ${SDRX_LIQUID_DLL}")
    else()
        message(STATUS "SDRX: liquid-dsp DLL not found; native FM fallback enabled (see tools/build_liquid.ps1)")
    endif()
endif()

add_custom_command(TARGET sdrx POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/demo"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/demo/demo_nfm_240k.wav"
        "$<TARGET_FILE_DIR:sdrx>/demo/demo_nfm_240k.wav"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/demo/rtty_sdrx.sdriq" "${CMAKE_SOURCE_DIR}/demo/television.ts" "${CMAKE_SOURCE_DIR}/demo/dab_sdrx.eti"
        "${CMAKE_SOURCE_DIR}/demo/vsa-16qam.sigmf-meta" "${CMAKE_SOURCE_DIR}/demo/vsa-16qam.sigmf-data"
        "${CMAKE_SOURCE_DIR}/demo/ofdm-pilots.sigmf-meta" "${CMAKE_SOURCE_DIR}/demo/ofdm-pilots.sigmf-data"
        "$<TARGET_FILE_DIR:sdrx>/demo"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FT8_DIR}/LICENSE" "$<TARGET_FILE_DIR:sdrx>/licenses/ft8-lib.txt"
    COMMENT "Copying demo IQ recordings"
)

if(WIN32)
    configure_file(app/sdrx-version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/sdrx-version.rc" @ONLY)
    target_sources(sdrx PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sdrx-version.rc")
    add_custom_command(TARGET sdrx POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:sdrx> "$<TARGET_FILE_DIR:sdrx>"
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()

set(SDRX_ETI_DLL "${CMAKE_BINARY_DIR}/eti-target/release/sdrx_eti.dll" CACHE FILEPATH "Optional DAB Mode I ensemble modulator built by build_eti.py")
if(WIN32 AND EXISTS "${SDRX_ETI_DLL}")
    add_custom_target(sdrx_eti_runtime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_ETI_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_eti.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/licenses/dab-tx" "$<TARGET_FILE_DIR:sdrx>/licenses/dab-tx" VERBATIM)
    add_dependencies(sdrx sdrx_eti_runtime)
endif()
set(SDRX_TERRESTRIAL_DLL "${CMAKE_BINARY_DIR}/terrestrial-target/release/sdrx_terrestrial.dll" CACHE FILEPATH "Optional DVB-T/T2 modem built by build_terrestrial.py")
if(WIN32 AND EXISTS "${SDRX_TERRESTRIAL_DLL}")
    add_custom_target(sdrx_terrestrial_runtime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_TERRESTRIAL_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_terrestrial.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/licenses/dvbt" "$<TARGET_FILE_DIR:sdrx>/licenses/dvbt" VERBATIM)
    add_dependencies(sdrx sdrx_terrestrial_runtime)
endif()
set(SDRX_DVBS_DIR "${CMAKE_BINARY_DIR}/dvb-modem" CACHE PATH "DVB-S helpers built by build_dvbs.py")
if(WIN32 AND EXISTS "${SDRX_DVBS_DIR}/sdrx_dvbs_rx.exe" AND EXISTS "${SDRX_DVBS_DIR}/sdrx_dvbs_tx.exe")
    add_custom_target(sdrx_dvbs_runtime
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_DVBS_DIR}/sdrx_dvbs_rx.exe" "${SDRX_DVBS_DIR}/sdrx_dvbs_tx.exe" "$<TARGET_FILE_DIR:sdrx>" VERBATIM)
    add_dependencies(sdrx sdrx_dvbs_runtime)
endif()
if(WIN32 AND EXISTS "${SDRX_DVBS_DIR}/sdrx_dvbs2_rx.exe" AND EXISTS "${SDRX_DVBS_DIR}/sdrx_dvbs2_tx.exe")
    add_custom_target(sdrx_dvbs2_runtime
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_DVBS_DIR}/sdrx_dvbs2_rx.exe" "${SDRX_DVBS_DIR}/sdrx_dvbs2_tx.exe" "$<TARGET_FILE_DIR:sdrx>" VERBATIM)
    add_dependencies(sdrx sdrx_dvbs2_runtime)
endif()
if(TARGET sdrx_dvbs_runtime OR TARGET sdrx_dvbs2_runtime)
    # DVB-S and DVB-S2 share these files. Give the directory a single writer.
    add_custom_target(sdrx_dvbs_licenses
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/licenses/dvbs" "$<TARGET_FILE_DIR:sdrx>/licenses/dvbs" VERBATIM)
    add_dependencies(sdrx sdrx_dvbs_licenses)
endif()
set(SDRX_DRM_DLL "${CMAKE_BINARY_DIR}/drm-target/release/sdrx_drm.dll" CACHE FILEPATH "Optional DRM30 runtime built by build_drm.py")
if(WIN32 AND EXISTS "${SDRX_DRM_DLL}")
    add_custom_target(sdrx_drm_runtime
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses/drm"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_DRM_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_drm.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/licenses/drm" "$<TARGET_FILE_DIR:sdrx>/licenses/drm"
        VERBATIM)
    add_dependencies(sdrx sdrx_drm_runtime)
endif()
set(SDRX_DAB_DLL "${CMAKE_BINARY_DIR}/broadcast-dab/sdrx_dab.dll" CACHE FILEPATH "Optional in-process DAB decoder built by build_dab.py")
if(WIN32 AND EXISTS "${SDRX_DAB_DLL}")
    set_property(TARGET sdrx APPEND PROPERTY LINK_DEPENDS "${SDRX_DAB_DLL}")
    add_custom_target(sdrx_dab_runtime
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses/dab"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_DAB_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_dab.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/licenses/dab" "$<TARGET_FILE_DIR:sdrx>/licenses/dab"
        VERBATIM)
    add_dependencies(sdrx sdrx_dab_runtime)
endif()

if(WIN32 AND SDRX_DEPLOY_QT)
    get_target_property(SDRX_QMAKE Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(SDRX_QT_BIN_DIR "${SDRX_QMAKE}" DIRECTORY)
    find_program(SDRX_WINDEPLOYQT windeployqt HINTS "${SDRX_QT_BIN_DIR}")
    if(SDRX_WINDEPLOYQT)
        add_custom_command(TARGET sdrx POST_BUILD
            COMMAND "${SDRX_WINDEPLOYQT}" --qmldir "${CMAKE_SOURCE_DIR}/qml"
                --no-translations "$<TARGET_FILE:sdrx>"
            COMMENT "Deploying Qt runtime"
        )
        if(EXISTS "${SDRX_QT_BIN_DIR}/../plugins/platforms/qoffscreen.dll")
            add_custom_command(TARGET sdrx POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/platforms"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${SDRX_QT_BIN_DIR}/../plugins/platforms/qoffscreen$<$<CONFIG:Debug>:d>.dll"
                    "$<TARGET_FILE_DIR:sdrx>/platforms/"
                COMMENT "Deploying offscreen platform for headless reception"
            )
        endif()
    else()
        message(WARNING "windeployqt not found; run the app with Qt's bin directory on PATH")
    endif()
endif()

set(sdrx_codec_files)
set(sdrx_codec_licenses)
if(WIN32 AND EXISTS "${SDRX_CODEC2_DLL}")
    list(APPEND sdrx_codec_files COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SDRX_CODEC2_DLL}" "$<TARGET_FILE_DIR:sdrx>/libcodec2.dll")
    list(APPEND sdrx_codec_licenses "${CMAKE_SOURCE_DIR}/licenses/codec2.txt")
endif()
if(WIN32 AND EXISTS "${SDRX_DVOICE_DLL}")
    list(APPEND sdrx_codec_files COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SDRX_DVOICE_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_dvoice.dll")
    foreach(codec dsdcc mbelib libm17)
        list(APPEND sdrx_codec_licenses "${CMAKE_SOURCE_DIR}/licenses/${codec}.txt")
    endforeach()
endif()
if(sdrx_codec_licenses)
    set(sdrx_deploy_codec_licenses COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${sdrx_codec_licenses} "$<TARGET_FILE_DIR:sdrx>/licenses/")
endif()
# Also update optional runtimes on incremental builds that do not relink the GUI.
add_custom_target(sdrx_radio_runtime
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses"
    ${sdrx_codec_files}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/libsgp4/LICENSE" "$<TARGET_FILE_DIR:sdrx>/licenses/libsgp4.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/vst3-api/LICENSE.txt" "$<TARGET_FILE_DIR:sdrx>/licenses/vst3-api.txt"
    ${sdrx_deploy_codec_licenses}
    VERBATIM)
add_dependencies(sdrx sdrx_radio_runtime)

# A matching Qt Multimedia kit may live in the normal Qt prefix or in a private overlay.
if(WIN32 AND SDRX_DEPLOY_QT)
    set(SDRX_MEDIA_PREFIX "${CMAKE_BINARY_DIR}/qt-media" CACHE PATH "Optional Qt Multimedia kit matching Qt6::Core")
    if(IS_DIRECTORY "${SDRX_MEDIA_PREFIX}/qml/QtMultimedia")
        file(GLOB media_codecs "${SDRX_MEDIA_PREFIX}/bin/av*.dll" "${SDRX_MEDIA_PREFIX}/bin/sw*.dll")
        set(media_dir "$<TARGET_FILE_DIR:sdrx>")
        add_custom_target(sdrx_tv_player_runtime
            COMMAND ${CMAKE_COMMAND} -E make_directory "${media_dir}/multimedia" "${media_dir}/qml/QtMultimedia" "${media_dir}/licenses/qt-media"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${media_codecs} "${SDRX_MEDIA_PREFIX}/bin/Qt6Multimedia$<$<CONFIG:Debug>:d>.dll" "${SDRX_MEDIA_PREFIX}/bin/Qt6MultimediaQuick$<$<CONFIG:Debug>:d>.dll" "${media_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_MEDIA_PREFIX}/plugins/multimedia/ffmpegmediaplugin$<$<CONFIG:Debug>:d>.dll" "${media_dir}/multimedia"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_MEDIA_PREFIX}/qml/QtMultimedia/qmldir" "${SDRX_MEDIA_PREFIX}/qml/QtMultimedia/Video.qml" "${SDRX_MEDIA_PREFIX}/qml/QtMultimedia/quickmultimediaplugin$<$<CONFIG:Debug>:d>.dll" "${media_dir}/qml/QtMultimedia"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${SDRX_MEDIA_PREFIX}/sbom" "${media_dir}/licenses/qt-media" VERBATIM)
        add_dependencies(sdrx sdrx_tv_player_runtime)
    endif()
endif()

# Receive-only helper processes have independent DLL search directories.
set(SDRX_RECEIVER_CODECS "${CMAKE_BINARY_DIR}/receiver-codecs" CACHE PATH "Optional standalone radio decoder runtimes")
if(IS_DIRECTORY "${SDRX_RECEIVER_CODECS}")
    add_custom_target(sdrx_receive_runtime
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${SDRX_RECEIVER_CODECS}" "$<TARGET_FILE_DIR:sdrx>/receivers"
        VERBATIM)
    add_dependencies(sdrx sdrx_receive_runtime)
endif()

set(SDRX_OPUS_DLL "${CMAKE_BINARY_DIR}/angel-audio/Release/opus.dll" CACHE FILEPATH "Optional Opus audio runtime")
if(WIN32 AND EXISTS "${SDRX_OPUS_DLL}")
    add_custom_target(sdrx_opus_runtime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDRX_OPUS_DLL}" "$<TARGET_FILE_DIR:sdrx>/sdrx_opus.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sdrx>/licenses/angel61"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/licenses/opus.txt" "${CMAKE_SOURCE_DIR}/third_party/angel61-wire/NOTICE.txt" "${CMAKE_SOURCE_DIR}/third_party/angel61-wire/COPYING" "$<TARGET_FILE_DIR:sdrx>/licenses/angel61/" VERBATIM)
    add_dependencies(sdrx sdrx_opus_runtime)
endif()
