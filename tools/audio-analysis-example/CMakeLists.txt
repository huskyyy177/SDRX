cmake_minimum_required(VERSION 3.24)
project(AudioAnalysisExample LANGUAGES CXX)

if(MSVC)
    add_compile_options(/utf-8 /permissive-)
endif()

add_subdirectory("../../src/analysis" audio-analysis)
add_executable(audio_example main.cpp)
target_link_libraries(audio_example PRIVATE sdrx_audio_analysis)
