# Only the import closure of the four receivers invoked by StreamDecoder.
# Extra executables and unrelated libraries in upstream binary packs stay out.
function(sdrx_install_receiver folder)
    set(destination "receivers/${folder}")
    set(optional_flag OPTIONAL)
    if(SDRX_REQUIRE_BUNDLED)
        set(optional_flag "")
    endif()
    foreach(name IN LISTS ARGN)
        install(FILES "${sdrx_runtime}/${destination}/${name}" DESTINATION "${destination}"
            CONFIGURATIONS Release COMPONENT Runtime ${optional_flag})
    endforeach()
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/licenses/${destination}/" DESTINATION "${destination}"
        CONFIGURATIONS Release COMPONENT Runtime)
endfunction()
sdrx_install_receiver(p25
    cygasyncns-0.dll cygcodec2-1.2.dll cygdbus-1-3.dll cygFLAC-8.dll
    cyggcc_s-seh-1.dll cygiconv-2.dll cygintl-8.dll cygmbe-1.dll
    cygmp3lame-0.dll cygmpg123-0.dll cygncursesw-10.dll cygogg-0.dll
    cygopus-0.dll cygpulse-0.dll cygpulse-simple-0.dll cygpulsecommon-17.0.dll
    cygrtlsdr-0.dll cygsndfile-1.dll cygstdc++-6.dll cygusb-1.0.dll
    cygvorbis-0.dll cygvorbisenc-2.dll cygwin1.dll cygXau-6.dll
    cygxcb-1.dll cygXdmcp-6.dll dsd-fme.exe)
sdrx_install_receiver(pager
    multimon-ng.exe)
sdrx_install_receiver(hfdl
    dumphfdl.exe libacars-2.dll libconfig-15.dll libfftw3f-3.dll
    libfftw3f_threads-3.dll libgcc_s_seh-1.dll libSoapySDR.dll libstdc++-6.dll
    libwinpthread-1.dll systable.conf)
sdrx_install_receiver(vdl2
    libacars-2.dll libglib-2.0-0.dll libiconv-2.dll libintl-8.dll
    libpcre2-8-0.dll libwinpthread-1.dll sdrx_vdl2.exe zlib1.dll)
