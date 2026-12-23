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
install(FILES "${CMAKE_SOURCE_DIR}/api/receiver.proto" DESTINATION api CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/tools/tdoa_export.py" "${CMAKE_SOURCE_DIR}/tools/read_shared_iq.py" DESTINATION tools CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/src/plugin/PluginApi.h" DESTINATION sdk/include CONFIGURATIONS Release COMPONENT Runtime)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/plugins/monitor_tools" DESTINATION sdk CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/plugins/SDK.md" DESTINATION sdk CONFIGURATIONS Release COMPONENT Runtime)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/verification/${PROJECT_VERSION}"
    DESTINATION verification CONFIGURATIONS Release COMPONENT Runtime
    FILES_MATCHING PATTERN "*.json" PATTERN "*.csv")
install(FILES "${CMAKE_SOURCE_DIR}/CODECS.md" "${CMAKE_SOURCE_DIR}/SDRX_AUDIT.zh-CN.md"
    DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/COPYING.md" "${CMAKE_SOURCE_DIR}/README.md" "${CMAKE_SOURCE_DIR}/README.zh-CN.md" "${CMAKE_SOURCE_DIR}/CHANGELOG.md" "${CMAKE_SOURCE_DIR}/VALIDATION.md" DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${CMAKE_SOURCE_DIR}/tools/noise_figure.py" "${CMAKE_SOURCE_DIR}/tools/noise_example.json" "${CMAKE_SOURCE_DIR}/tools/rtl_carrier_calibration.py" DESTINATION tools CONFIGURATIONS Release COMPONENT Runtime)
if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/fftw3/copyright"
        DESTINATION licenses/fftw3 CONFIGURATIONS Release COMPONENT Runtime)
endif()
foreach(dep fmt miniaudio soapysdr spdlog tomlplusplus abseil c-ares grpc ixwebsocket openssl protobuf re2 utf8-range xsimd zlib)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${dep}/copyright"
        DESTINATION "licenses/${dep}" CONFIGURATIONS Release COMPONENT Runtime OPTIONAL)
endforeach()
configure_file("${CMAKE_CURRENT_LIST_DIR}/SDRX.iss.in" "${CMAKE_BINARY_DIR}/SDRX.iss" @ONLY)
