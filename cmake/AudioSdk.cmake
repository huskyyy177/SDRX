# Installed as sdk/audio/CMakeLists.txt in the Windows x64 portable package.
cmake_minimum_required(VERSION 3.24)
project(SdrxAudioSdk LANGUAGES CXX)

if(MSVC)
    add_compile_options(/utf-8 /permissive-)
endif()

if(WIN32 AND NOT TARGET FFTW3::fftw3f)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "The SDRX portable FFTW import library requires Windows x64")
    endif()
    # The SDK normally shares the host DLL. When relocating just the SDK,
    # copy that DLL into fftw/ alongside its import library.
    find_file(SDRX_FFTW_DLL fftw3f.dll PATHS "${CMAKE_CURRENT_SOURCE_DIR}/fftw"
        "${CMAKE_CURRENT_SOURCE_DIR}/../.." NO_DEFAULT_PATH REQUIRED)
    add_library(FFTW3::fftw3f SHARED IMPORTED)
    set_target_properties(FFTW3::fftw3f PROPERTIES
        IMPORTED_LOCATION "${SDRX_FFTW_DLL}"
        IMPORTED_IMPLIB "${CMAKE_CURRENT_SOURCE_DIR}/fftw/fftw3f.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/fftw")
endif()

add_subdirectory(src/analysis)
if(PROJECT_IS_TOP_LEVEL)
    add_executable(audio_example main.cpp)
    target_link_libraries(audio_example PRIVATE sdrx_audio_analysis)
    if(WIN32)
        add_custom_command(TARGET audio_example POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "$<TARGET_FILE:FFTW3::fftw3f>" "$<TARGET_FILE_DIR:audio_example>"
            VERBATIM)
    endif()
endif()
