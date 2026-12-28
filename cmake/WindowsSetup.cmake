# Stage only deployed application files. Test programs share the build's bin directory.
set(sdrx_runtime "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
set(sdrx_release_args DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "$<TARGET_FILE:sdrx>" ${sdrx_release_args})
install(DIRECTORY "${sdrx_runtime}/" ${sdrx_release_args} FILES_MATCHING
    PATTERN "*.dll" PATTERN "sdrx_dvbs*_rx.exe" PATTERN "sdrx_dvbs*_tx.exe"
    REGEX "/(companions|demo|generic|iconengines|imageformats|licenses|multimedia|networkinformation|platforms|plugins|qml|qmltooling|receivers|sqldrivers|tls)(/|$)" EXCLUDE
    REGEX "/Qt6QuickControls2(FluentWinUI3|Fusion|Imagine|Material|Universal|Windows).*\\.dll$" EXCLUDE)
foreach(dir demo generic iconengines imageformats licenses multimedia networkinformation platforms plugins tls)
    install(DIRECTORY "${sdrx_runtime}/${dir}" ${sdrx_release_args} OPTIONAL)
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/ReceiverPrograms.cmake")
install(DIRECTORY "${CMAKE_SOURCE_DIR}/licenses/qt" "${CMAKE_SOURCE_DIR}/licenses/ffmpeg"
    "${CMAKE_SOURCE_DIR}/licenses/helper-libraries"
    DESTINATION licenses CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/licenses/receivers/libacars.md"
    DESTINATION licenses/receivers CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${sdrx_runtime}/sqldrivers/qsqlite.dll" DESTINATION sqldrivers CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/qt.conf" ${sdrx_release_args})
install(DIRECTORY "${sdrx_runtime}/qml" ${sdrx_release_args}
    PATTERN "*.qmltypes" EXCLUDE PATTERN "tooling" EXCLUDE
    REGEX "/Controls/(FluentWinUI3|Fusion|Imagine|Material|Universal|Windows)(/|$)" EXCLUDE
    REGEX "/quickimpl/qml/[+](Fusion|Imagine|Material|Universal)(/|$)" EXCLUDE)

set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
if(MSVC AND NOT CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
    message(WARNING "The Windows installer requires the MSVC x64 redistributable DLLs")
endif()
install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} ${sdrx_release_args})
if(SDRX_WITH_SOAPY AND SoapySDR_FOUND)
    set(sdrx_module_subdir "lib/SoapySDR/modules${SOAPY_SDR_ABI_VERSION}")
    set(SDRX_RTLSDR_MODULE "${CMAKE_BINARY_DIR}/bin/${sdrx_module_subdir}/rtlsdrSupport.dll" CACHE FILEPATH "Optional Windows SoapyRTLSDR module to ship with the receiver")
    install(FILES "${SDRX_RTLSDR_MODULE}" DESTINATION "${sdrx_module_subdir}" RENAME rtlsdrSupport.dll CONFIGURATIONS Release COMPONENT Runtime OPTIONAL)
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/licenses/rtl-sdr" DESTINATION licenses CONFIGURATIONS Release COMPONENT Runtime)
endif()
install(FILES "${CMAKE_SOURCE_DIR}/api/receiver.proto" "${CMAKE_SOURCE_DIR}/api/mcp.md"
    "${CMAKE_SOURCE_DIR}/api/mcp-client.json" "${CMAKE_SOURCE_DIR}/api/mcp-tools.json"
    DESTINATION api CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/tools/rx-bench.json" "${CMAKE_SOURCE_DIR}/tools/audio-bench.json"
    "${CMAKE_SOURCE_DIR}/tools/fc0013-signals.json"
    "${CMAKE_SOURCE_DIR}/tools/tdoa_export.py" "${CMAKE_SOURCE_DIR}/tools/read_shared_iq.py" DESTINATION tools CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/src/plugin/PluginApi.h" DESTINATION sdk/include CONFIGURATIONS Release COMPONENT Runtime)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/plugins/monitor_tools" DESTINATION sdk CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/plugins/SDK.md" DESTINATION sdk CONFIGURATIONS Release COMPONENT Runtime)
# Rebuild the small analyzer from source with the consumer's toolchain instead
# of distributing compiler-version-specific /GL libraries from the host.
set(audio_sdk CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/AudioSdk.cmake"
    DESTINATION sdk/audio RENAME CMakeLists.txt ${audio_sdk})
install(FILES "${CMAKE_SOURCE_DIR}/tools/audio-analysis-example/main.cpp" "${CMAKE_SOURCE_DIR}/tools/audio-analysis-example/README.md"
    DESTINATION sdk/audio ${audio_sdk})
install(DIRECTORY "${CMAKE_SOURCE_DIR}/src/analysis" DESTINATION sdk/audio/src ${audio_sdk}
    FILES_MATCHING PATTERN "*.h" PATTERN "*.cpp" PATTERN "CMakeLists.txt")
install(FILES "${CMAKE_SOURCE_DIR}/src/core/Types.h" "${CMAKE_SOURCE_DIR}/src/core/SpscRingBuffer.h"
    DESTINATION sdk/audio/src/core ${audio_sdk})
foreach(file Fft.h Fft.cpp DspUtil.h DspUtil.cpp StreamKernels.h StreamScalar.cpp StreamAvx2.cpp)
    install(FILES "${CMAKE_SOURCE_DIR}/src/dsp/${file}" DESTINATION sdk/audio/src/dsp ${audio_sdk})
endforeach()
get_target_property(fftw_includes FFTW3::fftw3f INTERFACE_INCLUDE_DIRECTORIES)
find_file(SDRX_FFTW_HEADER fftw3.h HINTS ${fftw_includes} REQUIRED)
install(FILES "${SDRX_FFTW_HEADER}" "$<TARGET_LINKER_FILE:FFTW3::fftw3f>"
    DESTINATION sdk/audio/fftw ${audio_sdk})
install(DIRECTORY "${CMAKE_SOURCE_DIR}/release/" DESTINATION release CONFIGURATIONS Release COMPONENT Runtime
    FILES_MATCHING PATTERN "v*.md")
install(DIRECTORY "${CMAKE_SOURCE_DIR}/verification/2.0.0" "${CMAKE_SOURCE_DIR}/verification/2.1.0"
    "${CMAKE_SOURCE_DIR}/verification/2.2.0"
    "${CMAKE_SOURCE_DIR}/verification/2.3.0"
    "${CMAKE_SOURCE_DIR}/verification/2.4.0"
    "${CMAKE_SOURCE_DIR}/verification/${PROJECT_VERSION}"
    DESTINATION verification CONFIGURATIONS Release COMPONENT Runtime
    FILES_MATCHING PATTERN "*.json" PATTERN "*.csv")
# SDK paths differ in a staged package. Preserve the source tree's links for
# developers, and show source-only paths as text in the portable manuals.
function(sdrx_runtime_guide relative)
    set(source "${CMAKE_SOURCE_DIR}/${relative}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" guide)
    string(REPLACE "(plugins/SDK.md)" "(sdk/SDK.md)" guide "${guide}")
    if(relative STREQUAL "CODECS.md" OR relative STREQUAL "SDRX_AUDIT.zh-CN.md")
        # Point readers to the corresponding source archive without requiring
        # a matching release tag to already exist on GitHub.
        string(REGEX REPLACE "\\[([^]]+)\\]\\(((src|qml|tests|cmake)/[^)]+|tools/audio_scenarios\\.py)\\)"
            "\\1 (`\\2`)" guide "${guide}")
    endif()
    foreach(path tests/data/README.md CMakePresets.json .github/workflows/ci.yml
                 ../audio/AudioStreamBus.h ../audio/TapRecorder.cpp ../app/AudioAnalyzerModel.cpp
                 ../ui/AudioPlot.cpp ../ui/AudioWaterfall.cpp)
        string(FIND "${guide}" "](${path})" found)
        if(NOT found EQUAL -1)
            string(REPLACE "." "\\." pattern "${path}")
            string(REGEX REPLACE "\\[([^]]+)\\]\\(${pattern}\\)" "\\1 (`${path}`)" guide "${guide}")
        endif()
    endforeach()
    foreach(header AudioStream.h AnalysisEngine.h Alignment.h ToneFit.h)
        string(REPLACE "](${header})" "](../../sdk/audio/src/analysis/${header})" guide "${guide}")
    endforeach()
    get_filename_component(folder "${relative}" DIRECTORY)
    if(NOT folder)
        set(folder ".")
    endif()
    set(staged "${CMAKE_CURRENT_BINARY_DIR}/runtime-docs/${relative}")
    file(WRITE "${staged}" "${guide}")
    install(FILES "${staged}" DESTINATION "${folder}" CONFIGURATIONS Release COMPONENT Runtime)
endfunction()
foreach(guide README.md README.zh-CN.md VALIDATION.md src/analysis/README.md CODECS.md SDRX_AUDIT.zh-CN.md)
    sdrx_runtime_guide("${guide}")
endforeach()
install(DIRECTORY "${CMAKE_SOURCE_DIR}/docs/" DESTINATION docs CONFIGURATIONS Release COMPONENT Runtime
    FILES_MATCHING PATTERN "*.png" PATTERN "*.md")
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/COPYING.md" "${CMAKE_SOURCE_DIR}/CHANGELOG.md" DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/tools/noise_figure.py" "${CMAKE_SOURCE_DIR}/tools/noise_example.json"
    "${CMAKE_SOURCE_DIR}/tools/rtl_carrier_calibration.py" "${CMAKE_SOURCE_DIR}/tools/fm_pilot_survey.py"
    DESTINATION tools CONFIGURATIONS Release COMPONENT Runtime)
if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/fftw3/copyright"
        DESTINATION licenses/fftw3 CONFIGURATIONS Release COMPONENT Runtime)
endif()
foreach(dep fmt miniaudio soapysdr spdlog tomlplusplus abseil c-ares grpc ixwebsocket openssl protobuf re2 utf8-range xsimd zlib)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${dep}/copyright"
        DESTINATION "licenses/${dep}" CONFIGURATIONS Release COMPONENT Runtime OPTIONAL)
endforeach()
configure_file("${CMAKE_CURRENT_LIST_DIR}/SDRX.iss.in" "${CMAKE_BINARY_DIR}/SDRX.iss" @ONLY)
