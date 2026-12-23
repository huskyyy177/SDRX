// Replay one recording through the production demodulator. Side files are
// little-endian float32 (interleaved LR audio and, for WFM, mono multiplex).
#include "dsp/Demodulator.h"
#include "dsp/Simd.h"
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc < 9) {
        std::cerr << "sdrx_rx_replay input cu8|cf32 sample_rate offset_hz WFM|AM width_hz bypass|echo|sync|fade output_prefix [--dump-if] [--exercise] [--if-notch offset_hz width_hz]\n";
        return 2;
    }
    try {
        const std::string format=argv[2], mode=argv[5], feature=argv[7], prefix=argv[8];
        if ((format!="cu8" && format!="cf32") || (mode!="AM" && mode!="WFM") ||
            (feature!="bypass" && feature!="echo" && feature!="sync" && feature!="fade")) throw std::invalid_argument("invalid replay mode");
        const double rate=std::stod(argv[3]);
        sdrx::DemodParams p;
        p.mode=sdrx::demodModeFromString(mode); p.offsetHz=std::stod(argv[4]); p.bandwidthHz=std::stod(argv[6]);
        p.multipath=feature=="echo"; p.lockCarrier=feature=="sync" || feature=="fade";
        p.antiFading=p.stickyLock=feature=="fade"; p.deemphasisUs=50; p.squelchEnabled=false;
        p.rdsEnabled=mode=="WFM";
        p.tunedHz=95000000;
        p.agc=false;p.volume=.7;p.wfmStereo=true;
        bool writeIf = false, exercise=false;
        for (int i = 9; i < argc; ++i) {
            const std::string option = argv[i];
            if (option == "--dump-if") writeIf = true;
            else if (option=="--exercise") exercise=true;
            else if (option == "--if-notch" && i + 2 < argc) {
                const double offset = std::stod(argv[++i]);
                const double width = std::stod(argv[++i]);
                if (!std::isfinite(offset) || std::abs(offset) >= rate/2 || !std::isfinite(width) || width < 1 || width > 2e6)
                    throw std::invalid_argument("invalid IF notch offset or width");
                p.ifSettings.notchEnabled = true;
                p.ifSettings.notchCount = 1;
                p.ifSettings.notches[0] = {offset, width, 60.0};
            } else throw std::invalid_argument("unknown or incomplete replay option: " + option);
        }
        sdrx::Demodulator demod(rate,p);
        std::ifstream input(argv[1],std::ios::binary);
        std::ofstream audio(prefix+".lr",std::ios::binary), stats(prefix+".csv");
        std::ofstream mpx, ifOutput;
        if (writeIf) ifOutput.open(prefix+".if", std::ios::binary);
        if (mode=="WFM") mpx.open(prefix+".mpx",std::ios::binary);
        if (!input || !audio || !stats || (writeIf && !ifOutput) || (mode=="WFM" && !mpx)) throw std::runtime_error("unable to open replay files");
        stats << "input_samples,if_rate,channel_dbfs,locked,blend,rds_pi,rds_groups,rds_bad,audio_frames\n";
        std::vector<sdrx::cf32> iq(16384);
        std::vector<unsigned char> bytes(iq.size()*2);
        std::vector<float> lr;
        std::size_t total=0;
        for (;;) {
            char* destination = format=="cu8" ? reinterpret_cast<char*>(bytes.data()) : reinterpret_cast<char*>(iq.data());
            const std::size_t stride = format=="cu8" ? 2 : sizeof(sdrx::cf32);
            input.read(destination,iq.size()*stride);
            if (input.bad() || input.gcount()%stride) throw std::runtime_error("incomplete IQ file");
            const auto n=static_cast<std::size_t>(input.gcount())/stride;
            if (!n) break;
            if (format=="cu8") for (std::size_t i=0;i<n;++i) iq[i] = {(bytes[2*i]-127.5f)/128,(bytes[2*i+1]-127.5f)/128};
            if (exercise) {
                const auto phase=int(total*4/rate);
                p.squelchEnabled=(phase%2)==1;
                p.squelchDb=-120;
                p.notchEnabled=phase%3==1;p.notchHz=3300;
                p.noiseReduction=phase%4>=2;p.noiseReductionStrength=.15;
                demod.setParams(p);
            }
            demod.processStereo(iq.data(),n,lr);
            if (writeIf) {
                const auto& channel = demod.processedIf();
                ifOutput.write(reinterpret_cast<const char*>(channel.data()), channel.size()*sizeof(sdrx::cf32));
            }
            audio.write(reinterpret_cast<const char*>(lr.data()),lr.size()*sizeof(float));
            if (mode=="WFM") {
                const auto& multiplex=demod.wfmMultiplex();
                mpx.write(reinterpret_cast<const char*>(multiplex.data()),multiplex.size()*sizeof(float));
            }
            total+=n;
            const auto rds=demod.rdsStatus();
            stats << total << ',' << demod.channelRate() << ',' << demod.channelPowerDb() << ',' << demod.stereoLocked() << ',' << demod.stereoBlend()
                  << ',' << rds.pi << ',' << rds.goodGroups << ',' << rds.badBlocks << ',' << lr.size()/2 << '\n';
        }
        if (!total || !audio || !stats || (writeIf && !ifOutput) || (mode=="WFM" && !mpx)) throw std::runtime_error("empty input or failed output write");
        std::cout << (sdrx::detail::firKernels().avx2 ? "AVX2" : "scalar FIR") << ", " << total << " IQ samples\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
