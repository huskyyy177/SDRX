# Mandatory inputs in the portable Windows profile. Test fixtures that cannot
# be distributed are checked separately by SDRX_REQUIRE_LOCAL_FIXTURES.
foreach(file IN ITEMS
        sdrx.exe SdrxSharpBridge.exe SdrxSharpBridge32.exe
        SoapySDR.dll libusb-1.0.dll rtlsdr.dll fftw3f.dll libliquid.dll
        sdrx_dvoice.dll sdrx_opus.dll libcodec2.dll sdrx_dab.dll sdrx_drm.dll
        sdrx_terrestrial.dll sdrx_eti.dll sdrx_dvbs_rx.exe sdrx_dvbs_tx.exe
        sdrx_dvbs2_rx.exe sdrx_dvbs2_tx.exe
        Qt6Multimedia.dll Qt6MultimediaQuick.dll avcodec-61.dll
        qml/QtMultimedia/quickmultimediaplugin.dll sqldrivers/qsqlite.dll
        plugins/burst_statistics.dll plugins/cw_decoder.dll plugins/demo_agc.dll
        plugins/dtmf_monitor.dll plugins/envelope_demod.dll
        receivers/pager/multimon-ng.exe receivers/p25/dsd-fme.exe
        receivers/hfdl/dumphfdl.exe receivers/vdl2/sdrx_vdl2.exe
        demo/dab_sdrx.eti demo/demo_nfm_240k.wav demo/rtty_sdrx.sdriq demo/television.ts)
    if(NOT EXISTS "${ROOT}/${file}")
        message(FATAL_ERROR "Missing bundled runtime file: ${file}")
    endif()
endforeach()
if(NOT EXISTS "${MODULE}")
    message(FATAL_ERROR "Missing RTL-SDR driver: ${MODULE}")
endif()
foreach(file IN ITEMS golden_demo_nfm_spectrum.csv ft8-110145.wav lora-sf7-250k.ci8
        nxdn-cal-1031.bin p25-phase1-tone.bin p25-phase2-1031.ci8 angel61-wb-cells.bin rs41-position.hex)
    if(NOT EXISTS "${PROJECT_ROOT}/tests/data/${file}")
        message(FATAL_ERROR "Missing bundled reference sample: ${file}")
    endif()
endforeach()
