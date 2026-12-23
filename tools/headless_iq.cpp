// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/SampleSource.h"
#include "core/SoapySource.h"
#include "dsp/SpectrumEngine.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <spdlog/spdlog.h>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <stdexcept>

using namespace sdrx;
int main(int argc, char** argv) try {
    QCoreApplication app(argc,argv);
    app.setApplicationVersion(SDRX_VERSION);
    QCommandLineParser args;
    args.setApplicationDescription("Receive-only CPU spectrum measurement. Select one input.");
    args.addHelpOption();
    args.addVersionOption();
    args.addOptions({
        {"demo","Built-in NFM demo."},
        {"wav","IQ WAV/RF64 recording.","file"},
        {"soapy","SoapySDR device arguments (Bias-T off).","arguments"},
        {"rate","Requested hardware rate in complex samples/s.","Hz","2048000"},
        {"center","Requested hardware center frequency.","Hz","94770000"},
        {"points","FFT length, power of two.","N","32768"},
        {"frames","Complete disjoint windows to acquire.","count","4"}
    });
    args.process(app);
    if (!args.positionalArguments().empty() || args.isSet("demo")+args.isSet("wav")+args.isSet("soapy")!=1)
        args.showHelp(2);
    const auto n=args.value("points").toUInt(), wanted=args.value("frames").toUInt();
    if (!std::has_single_bit(n) || n<kMinDisplayFftSize || n>kMaxFftSize || !wanted || wanted>100000)
        throw std::invalid_argument("Invalid FFT length or frame count");
    spdlog::set_level(spdlog::level::warn);
    std::unique_ptr<ISampleSource> source;
    if (args.isSet("wav")) {
        source=std::make_unique<WavIqSource>(std::filesystem::path(args.value("wav").toStdU16String()),false,false);
    } else if (args.isSet("soapy")) {
        if (!SoapySource::available()) throw std::runtime_error("This build has no SoapySDR support");
        SoapySourceSettings settings;
        settings.deviceArgs=args.value("soapy").toStdString();
        settings.sampleRate=args.value("rate").toDouble();
        settings.centerFrequency=args.value("center").toDouble();
        if (settings.deviceArgs.empty() || !(settings.sampleRate>=1000 && settings.sampleRate<=1.e8)
            || !validReceiveFrequency(settings.centerFrequency)) throw std::invalid_argument("Invalid hardware options");
        source=std::make_unique<SoapySource>(settings);
    } else source=std::make_unique<DemoSource>(DemoMode::NfmTone,240000,false);
    std::string error;
    if (!source->start(&error)) throw std::runtime_error(error);
    SpectrumConfig cfg;
    cfg.fftSize=n;
    cfg.gpuFft=false;
    cfg.smoothing=0;
    const auto rate=source->streamSampleRate();
    SpectrumEngine engine(rate,cfg);
    unsigned frames=0;
    std::array<cf32,4096> block;
    double hz=0, db=-1e6, center=source->streamInfo().centerFrequency;
    qint64 gaps=0, samples=0;
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while (frames<wanted && !source->endOfStream()) {
        const auto count=source->readBlock(block.data(),std::min<std::size_t>(n,block.size()));
        if (count<0 || count>std::ptrdiff_t(block.size())) throw std::runtime_error(source->lastError());
        const auto gap=source->lastReadGap().value_or(SampleGap{});
        const auto next=source->lastReadCenterFrequency();
        if (gap || center!=next) {engine.discardPartial(gap.samples); ++gaps; center=next;}
        if (!count) {
            if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("Input stalled");
            continue;
        }
        deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        samples+=count;
        engine.processOwned(block.data(),std::size_t(count),[&](SpectrumFrameLease f){
            ++frames;
            if (f->peakDb>db) {db=f->peakDb; hz=center+(double(f->peakBin)-n/2)*rate/n;}
        });
    }
    source->stop();
    if (!frames) throw std::runtime_error("No complete IQ window");
    const QJsonObject result{{"version",SDRX_VERSION},{"sample_rate",rate},{"points",int(n)},
        {"frames",int(frames)},{"samples",samples},{"boundaries",gaps},{"peak_hz",hz},{"peak_dbfs",db}};
    std::puts(QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"SDRX: %s\n",e.what());
    return 1;
}
