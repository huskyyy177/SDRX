# A receive-only command line target with no Quick, audio, CUDA or desktop
# dependencies. Qt Core handles the recording timeline and JSON output.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
find_package(spdlog CONFIG REQUIRED)
find_package(Threads REQUIRED)
add_executable(sdrx_iq
    tools/headless_iq.cpp src/core/SampleSource.cpp src/core/RecordingTimeline.cpp
    src/core/SoapySource.cpp src/core/RxBuffers.cpp src/core/CoherentCapture.cpp src/dsp/Fir.cpp src/dsp/Simd.cpp src/dsp/Fft.cpp
    src/dsp/GpuFft.cpp src/dsp/StreamScalar.cpp src/dsp/DspUtil.cpp src/dsp/SpectrumEngine.cpp)
target_include_directories(sdrx_iq PRIVATE src)
target_compile_definitions(sdrx_iq PRIVATE SDRX_SCALAR_ONLY=1 SDRX_VERSION="${PROJECT_VERSION}")
target_link_libraries(sdrx_iq PRIVATE Qt6::Core spdlog::spdlog)
if(WIN32)
    find_package(FFTW3f CONFIG REQUIRED)
    target_link_libraries(sdrx_iq PRIVATE FFTW3::fftw3f)
else()
    # On Linux fftwf_init_threads lives in its own library.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
    find_library(FFTW3F_THREADS NAMES fftw3f_threads REQUIRED)
    target_link_libraries(sdrx_iq PRIVATE "${FFTW3F_THREADS}" PkgConfig::FFTW3F Threads::Threads)
endif()
if(SDRX_WITH_SOAPY)
    find_package(SoapySDR CONFIG REQUIRED)
    target_link_libraries(sdrx_iq PRIVATE SoapySDR)
    target_compile_definitions(sdrx_iq PRIVATE SDRX_HAS_SOAPY=1)
else()
    target_compile_definitions(sdrx_iq PRIVATE SDRX_HAS_SOAPY=0)
endif()
if(SDRX_BUILD_TESTS)
    enable_testing()
    add_test(NAME iq_demo COMMAND sdrx_iq --demo --frames 5)
    add_test(NAME iq_recording COMMAND sdrx_iq --wav "${CMAKE_SOURCE_DIR}/demo/demo_nfm_240k.wav" --frames 5)
    set_tests_properties(iq_demo iq_recording PROPERTIES
        PASS_REGULAR_EXPRESSION "\"frames\":5" TIMEOUT 15)
    add_test(NAME iq_reject_invalid COMMAND sdrx_iq --demo --points 1234)
    set_tests_properties(iq_reject_invalid PROPERTIES WILL_FAIL TRUE)
    if(WIN32)
        set_property(TEST iq_demo iq_recording iq_reject_invalid APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
endif()
install(TARGETS sdrx_iq RUNTIME DESTINATION bin)
