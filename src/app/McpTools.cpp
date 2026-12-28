// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/McpServer.h"
#include "app/AppController.h"
#include "app/GeoService.h"
#include "app/SpectrumMonitor.h"
#include "core/SourceCatalog.h"
#include "geo/OrbitCatalog.h"
#include "radio/Rotator.h"
#include "radio/Navigation.h"
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QTimeZone>
#include <QUuid>
#include <cmath>

namespace sdrx {
namespace {
using Schema=QJsonObject;
struct Field {const char* key;Schema schema;bool optional=false;};
Schema number(double low,double high) {return {{"type","number"},{"minimum",low},{"maximum",high}};}
Schema integer(double low,double high) {return {{"type","integer"},{"minimum",low},{"maximum",high}};}
Schema string(int limit=128) {return {{"type","string"},{"minLength",1},{"maxLength",limit}};}
Schema choices(QStringList names) {return {{"type","string"},{"enum",QJsonArray::fromStringList(names)}};}
QVariantMap failure(QString message) {return {{"error",message}};}
QString localCapture(const QString& directory,const QString& name) {
    if (name.isEmpty() || name.contains('/') || name.contains('\\') || name.contains(':') || name.contains("..")) return {};
    const QFileInfo info(QDir(directory).filePath(name));
    if (!info.isFile() || info.isSymLink() || info.canonicalPath()!=QDir(directory).canonicalPath()) return {};
    static const QStringList extensions={"wav","sigmf-meta","sdriq"};
    return extensions.contains(info.suffix().toLower()) ? info.canonicalFilePath() : QString();
}
const QStringList modes={"NFM","WFM","AM","USB","LSB","CW","DSB","RAW"};
const QStringList taps={"off","input","filtered","processed","audio","mpx","fine","vector","zoom","ofdm"};
const QStringList vectors={"auto","bpsk","qpsk","8psk","16qam","64qam","256qam","1024qam","16apsk","oqpsk","2fsk","4fsk","gmsk"};
const QStringList filters={"none","rrc","rc"};
const QStringList detectors={"peak","sample","rms","average"};
const QStringList measurements={"spectrum","carrier","two-tone","noise"};
const QStringList triggerTracks={"amplitude","phase","frequency"};
const QStringList triggerEdges={"rising","falling","level"};
const QStringList frontendFlags={"swap","mixer","bitpack","spyVerter"};
const QStringList frontendText={"host","inputId"};
const QStringList frontendNumbers={"port","decimation","format","gain","rate","bits","attenuation","frequencyShiftHz",
                                   "ppm","lna","ifGain","serialPort","antenna","attenuator","gainMode","gainIndex","spyVerterPpm"};
QUrl capturePath(const QString& directory,const QString& prefix) {
    QDir dir(directory);
    if (!dir.mkpath(".")) return {};
    const auto name=prefix+"_"+QUuid::createUuid().toString(QUuid::Id128)+".sigmf-data";
    return QUrl::fromLocalFile(dir.absoluteFilePath(name));
}
} // namespace

QJsonArray McpServer::list() const {
    QJsonArray result;
    auto add=[&](int level,const char* name,const char* description,std::initializer_list<Field> fields={}) {
        if (access_<level) return;
        QJsonArray required;
        QJsonObject properties;
        for (const auto& field:fields) {
            if (!field.optional) required.append(field.key);
            properties[field.key]=field.schema;
        }
        result.append(QJsonObject{{"name",QString("sdrx_")+name},{"description",description},
            {"annotations",QJsonObject{{"readOnlyHint",!level}}},
            {"inputSchema",QJsonObject{{"type","object"},{"properties",properties},{"required",required},{"additionalProperties",false}}}});
    };
    const Schema flag{{"type","boolean"}},scalar{{"type",QJsonArray{"number","string","boolean"}}};
    const auto hz=number(1,kMaxReceiveFrequencyHz),width=number(100,80000000),vfo=integer(0,kMaxVfos-1);
    const auto lat=number(-90,90),lon=number(-180,180),ms=integer(0,253402300799999.);
    const auto mode=choices(modes);
    const auto id=string(64);
    add(0,"state","Receiver, readback, VFOs, RF levels, capture status and resource owners.");
    add(0,"devices","Source IDs, discovered devices, gain stages, antennas, clocks, sample rates and driver limits.");
    add(0,"frontend","Selected source options, input devices, tuning status, sample rate and network packet loss. Airspy settings are in sdrx_devices.panel.");
    add(0,"diagnostics","Hardware readback, timing, FFT rates, losses and receiver health.");
    add(0,"settings","Current audio, display, recording, demodulator, input and IF options.");
    add(0,"band","Look up local band-plan entries for a frequency in Hz.",{{"hz",hz}});
    add(0,"bookmarks","List tuning presets and scan options.");
    add(0,"decoders","Available decoder keys and sample-rate limits plus mounted channels and decoded targets.");
    add(0,"signals","Latest passband detections, thresholds, candidate protocols, CFAR counts and trial results.");
    add(0,"analysis","Latest single-channel analysis. Poll busy and inspect synchronization and decode separately.");
    add(0,"events","Read current CFAR detections and the selected archive page.");
    add(0,"probe","Current instrument reading. Arrays and plots omitted unless traces is true.",{{"traces",flag,true}});
    add(0,"ofdm_carrier","Read a single signed OFDM bin from the current snapshot.",{{"bin",integer(-2048,2047)}});
    add(0,"scf","Read a horizontal or vertical cyclic spectrum slice. Select coherence or spectral correlation.",{
        {"index",integer(0,16383)},{"column",flag,true},{"coherence",flag,true}});
    add(0,"capture_state","IQ history, burst recording, channel bank and SNR logging status.");
    add(0,"trigger_view","Inspect the IQ trigger at a fractional cursor position. Optional points are interleaved normalized power, phase and frequency.",{
        {"cursor",number(0,1),true},{"zoom",integer(1,10000),true},{"traces",flag,true}});
    add(0,"missions","Live mission, queue, recording calendar, pass status and recent report summaries.");
    add(0,"archive","Search all mission summaries, 100 at a time, most recent first.",{
        {"text",string(),true},{"offset",integer(0,100000000),true}});
    add(0,"mission_events","Read one mission's decoded frames and positions in capture order.",{
        {"id",id},{"offset",integer(0,100000000),true},{"limit",integer(1,200),true}});
    add(0,"report","Retrieve mission timing, evidence and a page of IQ and audio segments. Default page size 100. Use segmentCount and audioSegmentCount for totals.",{
        {"id",id},{"offset",integer(0,100000),true},{"limit",integer(1,200),true}});
    add(0,"telemetry","Decoded packets and positions. Search text and filter by UTC milliseconds.",{
        {"text",string(),true},{"fromMs",ms,true},{"toMs",ms,true},{"limit",integer(1,200),true}});
    add(0,"targets","Map positions at UTC milliseconds or live targets if omitted. Supply an archived mission ID to isolate its tracks, defaulting to mission end.",
        {{"utcMs",ms,true},{"id",id,true}});
    add(0,"satellites","Saved observer and a page of local TLE/OMM records. Filter by NORAD or name.",{
        {"text",string(),true},{"offset",integer(0,1000000),true}});
    add(0,"passes","Read computed pass windows and pointing, timed Doppler and elevation for an optional index.",{
        {"index",integer(0,500),true}});
    add(0,"pointing","Compute azimuth and elevation for ground or airborne coordinates.",{
        {"lat",lat},{"lon",lon},{"targetLat",lat},{"targetLon",lon},{"altFt",number(-1500,98000),true}});
    add(0,"sky","Sun, Moon or celestial coordinates at UTC milliseconds. Right ascension in hours, declination in degrees.",{
        {"target",choices({"sun","moon","star"})},{"lat",lat},{"lon",lon},{"utcMs",ms,true},
        {"raHours",number(0,24),true},{"decDeg",lat,true}});
    add(0,"orbit","Compute an SGP4 position and Doppler using supplied or saved observer and elements.",{
        {"tle",string(2048),true},{"lat",lat,true},{"lon",lon,true},{"hz",hz,true},{"utcMs",ms,true}});
    add(0,"footprint","Geometric satellite horizon footprint from a subpoint and altitude.",{
        {"lat",lat},{"lon",lon},{"altKm",number(1,100000)}});
    add(0,"propagation","Great circle, horizon, free-space attenuation and single-layer MUF estimate. Heights in metres.",{
        {"lat",lat},{"lon",lon},{"targetLat",lat},{"targetLon",lon},{"hz",hz},{"txHeight",number(0,100000),true},
        {"rxHeight",number(0,100000),true},{"layerKm",number(10,1000),true},{"criticalMHz",number(.1,100),true},
        {"terrain",string(16384),true}});
    add(0,"tdoa","Solve for a source from three synchronized single-channel SigMF captures in the recording directory. Confirm a shared clock.",{
        {"fileA",string(240)},{"latA",lat},{"lonA",lon},{"fileB",string(240)},{"latB",lat},{"lonB",lon},
        {"fileC",string(240)},{"latC",lat},{"lonC",lon},{"commonClock",flag}});
    add(0,"rotator","Connected controller state and last reported antenna angles.");
    add(0,"tx_state","Inspect local transmitter state and available modes. Arming requires a local operator.");
    add(0,"recordings","List local IQ file names under the recording directory. No arbitrary file access.",{{"offset",integer(0,1000000),true}});
    add(1,"receive","Start or stop reception. Cancel an active mission by ID before stopping.",{{"enabled",flag}});
    add(1,"source","Select a configured source ID while stopped. Demo index 0..6 selects the built-in signal.",{
        {"source",string(32)},{"demo",integer(0,6),true}});
    add(1,"rtl_tcp","Configure a selected, stopped RTL-TCP receiver without starting it. Host must not include a scheme or port.",{
        {"host",string(253)},{"port",integer(1,65535)},{"rate",integer(225001,3200000)},{"gainDb",number(-20,60),true},
        {"ppm",integer(-200,200),true},{"agc",flag,true}});
    add(1,"refresh_devices","Begin device discovery while stopped. Poll devices until busy clears.");
    add(1,"refresh_frontend","Enumerate audio inputs or query the selected AOR IQ receiver while stopped.");
    add(1,"frontend_option","Change one supported input option while stopped. Read sdrx_frontend first. Bias power requires sdrx_bias_tee.",{
        {"key",choices(frontendText+frontendFlags+frontendNumbers)},{"value",scalar}});
    add(1,"device","Use a discovered SDR by its zero-based device index while stopped.",{{"index",integer(0,1023)}});
    add(1,"sample_rate","Request source sample rate in samples/s while stopped.",{{"rate",integer(24000,100000000)}});
    add(1,"gain","Set manual RX gain in dB, optionally for a named gain stage.",{{"db",number(-200,200)},{"stage",string(),true}});
    add(1,"agc","Set receiver hardware AGC where supported.",{{"enabled",flag}});
    add(1,"ppm","Set hardware frequency correction in ppm.",{{"ppm",number(-1000,1000)}});
    add(1,"antenna","Select an advertised receiver antenna.",{{"name",string()}});
    add(1,"rf_bandwidth","Set supported hardware receive bandwidth in Hz.",{{"hz",number(1,100000000)}});
    add(1,"hardware_input","Set one advertised hardware option while stopped. Pass PPS epoch as a decimal ns string.",{
        {"key",choices({"channel","referenceChannel","clock","time","ppsEpoch","tracking_filter","hdr"})},{"value",scalar}});
    add(1,"buffer","Set driver RX buffer mode, size or count while stopped.",{
        {"field",choices({"mode","size","count"})},{"value",integer(0,16777216)}});
    add(1,"center","Move receiver center frequency in Hz. Existing VFOs must fit.",{{"hz",hz}});
    add(1,"tune","Tune the active VFO in Hz. Optional built-in mode and channel width in Hz.",{
        {"hz",hz},{"mode",mode,true},{"width",width,true}});
    add(1,"vfo_add","Allocate and select another VFO.");
    add(1,"vfo_select","Select an existing VFO by zero-based index.",{{"vfo",vfo}});
    add(1,"vfo_remove","Remove an unoccupied secondary VFO.",{{"vfo",integer(1,kMaxVfos-1)}});
    add(1,"setting","Change a scalar RX, audio, display or recording setting returned by sdrx_settings.",{{"key",string()},{"value",scalar}});
    add(1,"if_option","Change an IF filter, blanker, AGC or noise option on the active VFO.",{{"key",string()},{"value",scalar}});
    add(1,"bookmark_add","Save current channel as a preset.",{{"name",string(64)}});
    add(1,"bookmark_recall","Recall a preset by zero-based index.",{{"index",integer(0,100000)}});
    add(1,"scan_range","Configure the scanner in Hz. Then call sdrx_scan.",{{"startHz",hz},{"endHz",hz},{"stepHz",hz}});
    add(1,"scan_options","Adjust a stopped scanner. Exclusions are comma-separated frequencies in Hz, empty clears them.",{
        {"mode",choices({"bookmarks","range"}),true},{"dwellMs",integer(20,10000),true},{"hangMs",integer(0,30000),true},
        {"peakSkip",flag,true},{"autoMode",flag,true},{"exclusions",Schema{{"type","string"},{"maxLength",16384}},true},
        {"recordOnHit",flag,true},{"holdSeconds",number(1,120),true}});
    add(1,"scan","Start or stop the configured scanner.",{{"enabled",flag}});
    add(1,"scan_skip","Skip the active scan candidate.");
    add(1,"record","Start or stop manual IQ or audio recording. Use mission_plan for bounded automation.",{
        {"kind",choices({"iq","audio"})},{"enabled",flag}});
    add(1,"open_iq","Load a local IQ capture by file name from sdrx_recordings.",{{"name",string(240)}});
    add(1,"seek","Seek the active recording to a time in seconds.",{{"seconds",number(0,1.e8)}});
    add(1,"replay_buffer","Enable or disable the rolling IQ history.",{{"enabled",flag}});
    add(1,"save_buffer","Save the current rolling IQ history to a new local WAV. Poll capture_state.");
    add(1,"trigger","Arm or stop a live IQ trigger. Threshold is in dBFS, degrees or Hz. Up to 12 MSa/s, single shot by default.",{
        {"enabled",flag},{"track",choices(triggerTracks),true},{"edge",choices(triggerEdges),true},
        {"threshold",number(-6000000,6000000),true},{"widthUs",integer(0,500000),true},
        {"holdMs",integer(0,60000),true},{"single",flag,true}});
    add(1,"save_trigger","Save a triggered IQ clip as a new local SigMF recording. Poll sdrx_trigger_view until busy clears.");
    add(1,"dual","Start or cancel coherent IQ capture with a configured reference channel. Poll sdrx_capture_state.dual for completion.",{{"enabled",flag}});
    add(1,"record_bank","Start or stop a bank of evenly spaced audio channels around the current VFO.",{
        {"enabled",flag},{"channels",integer(2,20),true},{"spacingHz",number(6000,48000),true},{"mode",choices({"AM","NFM"}),true}});
    add(1,"bursts","Start or stop automatic short AM or NFM audio clips.",{
        {"enabled",flag},{"mode",choices({"AM","NFM"}),true},{"marginDb",integer(8,50),true},{"limit",integer(1,4),true}});
    add(1,"snr_log","Toggle SNR CSV logging with an optional interval in seconds.",{{"enabled",flag},{"interval",number(.1,60),true}});
    add(1,"mount","Attach a decoder. Optional RTTY parameters, ADS-B reference or VOR site, service ID, TV symbols/s or kHz, integration seconds, or LoRa SF, BW in Hz and CR index.",{
        {"decoder",string(32)},{"newVfo",flag,true},{"baud",number(30,300),true},{"shift",number(50,1000),true},{"reverse",flag,true},
        {"lat",lat,true},{"lon",lon,true},{"name",string(32),true},{"declination",number(-180,180),true},
        {"service",string(64),true},{"symbols",integer(32000,2000000),true},{"tvKhz",integer(1000,10000),true},
        {"integration",number(.1,120),true},{"sf",integer(7,12),true},{"bw",integer(125000,500000),true},{"cr",integer(1,4),true}});
    add(1,"unmount","Detach a decoder from a VFO.",{{"vfo",vfo}});
    add(1,"discover","Start wideband survey on a running receiver. Capture defaults off. Two sightings required.",{
        {"minSnr",number(6,80),true},{"capture",flag,true},{"seconds",integer(2,3600),true},
        {"cooldown",integer(0,86400),true},{"limit",integer(1,100),true}});
    add(1,"stop_discovery","Stop surveying. Existing scheduled or active missions are retained.");
    add(1,"analyze","Queue analysis of an in-band channel, defaulting to active VFO. Poll sdrx_analysis.",{
        {"hz",hz,true},{"width",width,true}});
    add(1,"probe_select","Select an instrument and optional analysis VFO. Poll sdrx_probe, use off to release.",{
        {"tap",choices(taps)},{"vfo",vfo,true},{"integrate",flag,true},{"seconds",number(.1,120),true}});
    add(1,"vsa","Configure and select vector analysis. Baud 0 requests blind timing. Frequency-keyed modes require explicit baud.",{
        {"mode",choices(vectors),true},{"baud",number(0,10000000),true},{"equalize",flag,true},{"filter",choices(filters),true},
        {"rolloff",number(0,1),true},{"timing",flag,true},{"phase",flag,true},{"burst",flag,true},{"bt",number(.2,1),true}});
    add(1,"ofdm","Select prefix synchronization and cyclic spectra. Use zero for automatic FFT size and prefix divisor.",{
        {"useful",integer(0,4096),true},{"divisor",integer(0,32),true},{"lag",integer(-1,4096),true},
        {"scfBins",integer(0,1024),true},{"scfZoom",integer(1,4096),true},{"scfFocus",number(0,1e8),true}});
    add(1,"zoom","Select narrowband spectrum measurement. Frequencies are Hz relative to the VFO.",{
        {"offset",number(-2e7,2e7),true},{"span",number(10,2e7)},{"rbw",number(.01,1e5)},{"vbw",number(0,50),true},
        {"detector",choices(detectors),true},{"measurement",choices(measurements),true}});
    add(1,"hold","Freeze or resume VSA or OFDM samples.",{{"enabled",flag}});
    add(1,"slice","Slice processed IF samples into bits. Select processed first. Omit baud for automatic estimation.",{
        {"freeze",flag,true},{"fsk",flag,true},{"level",number(0,1),true},{"baud",number(0,50000000),true}});
    add(1,"cfar","Enable or disable spectrum event detection. Stop before changing detector parameters.",{
        {"enabled",flag},{"training",integer(4,128),true},{"guard",integer(0,64),true},{"exponent",integer(2,10),true},
        {"minHits",integer(1,30),true},{"holdMs",integer(0,10000),true}});
    add(1,"event_page","Request the previous or next page for the current event query.",{{"older",flag}});
    add(1,"event_plan","Schedule a new observation using an eventKey from sdrx_events.active or the current history page. Keeps the original RF evidence.",{
        {"eventKey",id},{"seconds",integer(2,86400)},{"startMs",ms,true},{"mode",mode,true},{"width",width,true},
        {"decoder",string(32),true},{"audio",flag,true}});
    add(1,"event_search","Select an archive page by center, span and lookback. Poll sdrx_events.",{
        {"hz",hz,true},{"span",number(0,2.e10),true},{"hours",integer(0,87600),true}});
    add(1,"mission_plan","Queue an IQ observation starting at UTC ms or now. Decoder defaults to auto. Use none to skip.",{
        {"hz",hz},{"seconds",integer(2,86400)},{"name",string(96),true},{"startMs",ms,true},{"mode",mode,true},
        {"width",width,true},{"decoder",string(32),true},{"audio",flag,true},
        {"kind",choices({"radio","adsb","ais","ax25","beacon","tdoa","vor","rs41"}),true},
        {"targetId",string(96),true},{"targetLat",lat,true},{"targetLon",lon,true},{"altFt",number(-1500,98000),true}});
    add(1,"mission_cancel","Cancel one waiting or active mission by ID.",{{"id",id}});
    add(1,"mission_replay","Load archived IQ by mission ID and zero-based segment (default 0) and start replay.",
        {{"id",id},{"segment",integer(0,99999),true}});
    add(1,"station","Save observer coordinates, downlink, mode and optional local orbital elements.",{
        {"lat",lat},{"lon",lon},{"hz",hz},{"mode",mode},{"tle",string(2048),true}});
    add(1,"predict","Compute satellite windows asynchronously. Omitted values use the saved observer. Poll sdrx_passes.",{
        {"tle",string(2048),true},{"lat",lat,true},{"lon",lon,true},{"hz",hz,true},{"days",integer(1,7),true}});
    add(1,"pass_schedule","Queue a pass using the current sdrx_passes forecastId and index. Optional physical antenna tracking.",{
        {"index",integer(0,500)},{"forecastId",id},{"mode",mode,true},{"decoder",string(32),true},{"audio",flag,true},{"rotor",flag,true}});
    add(1,"doppler","Track the current satellite from saved or supplied elements. Does not move the antenna.",{
        {"enabled",flag},{"tle",string(2048),true},{"lat",lat,true},{"lon",lon,true},{"hz",hz,true}});
    add(1,"show","Open a desktop workspace on the attached receiver.",{
        {"page",choices({"receiver","map","satellites","decoders","propagation","layers","missions"})}});
    add(1,"stop_motion","Stop antenna motion and suspend mission rotator tracking.");
    add(1,"stop_tx","Stop active transmission.");
    add(2,"point","Point the locally connected antenna. Check mechanical limits first.",{{"az",number(0,360)},{"el",number(0,90)}});
    add(2,"bias_tee","Set antenna DC power. Only enable with compatible equipment.",{{"enabled",flag}});
    add(2,"trigger_ptt","Consume one existing, unexpired, locally approved, time-bounded transmission. Cannot arm.");
    return result;
}

QVariantMap McpServer::state() const {
    const auto& c=app_;
    return {{"version",c.version()},{"access",access_},{"source",c.sourceId()},{"running",c.running()},
        {"ready",c.receiveReady()},{"lastIqAgeMs",c.running() ? c.receiverStats().lastBlockAgeMs : -1.},
        {"centerHz",c.centerFrequency()},{"sampleRate",c.sampleRate()},
        {"vfo",c.activeVfo()},{"frequencyHz",c.activeFrequency()},{"mode",c.activeModeName()},
        {"bandwidthHz",c.activeBandwidth()},{"vfos",c.vfos()},{"meter",c.activeMeter()},
        {"scan",c.scanning()},{"recordingIq",c.recordingIq()},{"recordingAudio",c.recordingAudio()},
        {"capture",c.recordingProgress()},{"filePosition",c.playbackPosition()},{"fileDuration",c.playbackDuration()},
        {"missionId",c.geo_->task().value("id")},{"txBusy",c.txBusy_},{"dropped",c.droppedSamples()}};
}

QVariantMap McpServer::execute(const QString& name,const QJsonObject& a) {
    const auto op=name.mid(5);
    auto& c=app_;
    auto& g=*c.geo_;
    auto& monitor=*c.spectrumMonitor_;
    auto& rotor=*c.rotator_;
    const auto key=a["key"].toString(),id=a["id"].toString();
    const auto enabled=a["enabled"].toBool();
    const auto hz=a["hz"].toDouble(c.activeFrequency());
    const auto vfo=a["vfo"].toInt(c.activeVfo()),index=a["index"].toInt();
    const auto value=a["value"].toVariant();
    const auto now=QDateTime::currentMSecsSinceEpoch();
    const bool waiting=g.task().value("state")=="waiting";
    auto frontend=[&]() -> QVariantMap {
        return {{"source",c.sourceId()},{"options",c.frontendOptions()},{"status",c.frontendStatus()}};
    };
    auto scanSettings=[&]() {
        auto options=c.scanOptions();
        options["mode"]=c.scanMode() ? "range" : "bookmarks";
        options["startHz"]=c.scanStartHz();options["endHz"]=c.scanEndHz();options["stepHz"]=c.scanStepHz();
        options["recordOnHit"]=c.scanRecordOnHit();options["holdSeconds"]=c.scanHoldSeconds();
        return options;
    };
    if (op=="state") return state();
    if (op=="devices") {
        QVariantList sources;
        for (const auto& src:kSourceChoices) sources<<QVariantMap{{"id",QString::fromLatin1(src.id.data(),src.id.size())},{"name",src.label}};
        return {{"sources",sources},{"source",c.sourceId()},{"names",c.deviceNames()},{"index",c.deviceIndex()},
            {"busy",c.deviceRefreshBusy()},{"status",c.deviceStatus()},{"rates",c.deviceSampleRates()},
            {"panel",c.devicePanel()},{"gainDb",c.deviceGain()},{"gainMin",c.deviceGainMin()},{"gainMax",c.deviceGainMax()},
            {"gainStep",c.deviceGainStep()},{"gainSupported",c.deviceGainSupported()},{"agc",c.hardwareAgc()},
            {"agcSupported",c.hardwareAgcSupported()},{"ppm",c.devicePpm()},{"ppmSupported",c.devicePpmSupported()},
            {"biasTeeSupported",c.biasTeeSupported()}};
    }
    if (op=="diagnostics") return c.receiverCheck();
    if (op=="frontend") return frontend();
    if (op=="settings") return {{"settings",c.settings()},{"ifOptions",c.ifOptions()}};
    if (op=="band") return {{"hz",hz},{"description",c.describeBand(hz)},{"nearby",c.visibleBandLabels(hz-50000,hz+50000,24)}};
    if (op=="bookmarks") return {{"presets",c.bookmarks()},{"scan",scanSettings()}};
    if (op=="decoders") return {{"available",c.rxModules()},{"active",c.radioChannels()}};
    if (op=="signals") return {{"survey",g.survey()},{"signals",g.discoveries()},{"cfar",monitor.stats()}};
    if (op=="analysis") return {{"result",g.analysis()},{"busy",g.survey()["busy"]},{"status",g.status()}};
    if (op=="probe") {
        auto frame=c.probeFrame();
        if (!a["traces"].toBool()) {
            for (auto it=frame.begin();it!=frame.end();) {
                const auto type=it.value().typeId();
                if (type==QMetaType::QVariantList || type==QMetaType::QByteArray ||
                    it.key()=="heatmap" || it.key()=="scfImage") it=frame.erase(it);
                else ++it;
            }
        }
        return {{"tap",taps.value(int(c.displayTap_))},{"input",c.analysisInput()},{"frame",frame},
                {"hold",c.instrumentHold_},{"integrate",c.integrate_},{"seconds",c.integrationSeconds()}};
    }
    if (op=="ofdm_carrier") {
        const auto carrier=c.ofdmCarrier(a["bin"].toInt());
        return carrier.isEmpty() ? failure("No corresponding OFDM carrier in the current snapshot") : carrier;
    }
    if (op=="scf") return {{"slice",c.scfSlice(index,a["column"].toBool(),a["coherence"].toBool(true))}};
    if (op=="capture_state") return {{"replay",c.replayState()},{"bursts",c.burstCapture()},{"dual",c.dualStatus()},{"bankActive",c.bankActive()},
                                     {"bank",c.bankStatus()},{"snr",c.snrLog()}};
    if (op=="trigger_view") {
        auto result=c.triggerView(a["cursor"].toDouble(2./7),a["zoom"].toInt(1));
        if (!a["traces"].toBool()) result.remove("points");
        return result;
    }
    if (op=="events") return {{"enabled",monitor.enabled()},{"busy",monitor.busy()},{"stats",monitor.stats()},
        {"page",monitor.page()},{"more",monitor.more()},{"active",monitor.activeEvents()},{"history",monitor.history()},{"error",monitor.error()}};
    if (op=="archive") return {{"rows",g.searchReports(a["text"].toString(),a["offset"].toInt())},{"finalizing",g.finalizing()}};
    if (op=="mission_events") {
        if (g.report(id).isEmpty()) return failure("Unknown mission ID");
        return {{"rows",g.missionEvents(id,a["limit"].toInt(50),a["offset"].toInt())}};
    }
    if (op=="missions") return {{"active",g.task()},{"queue",g.queue()},{"reports",g.reports()},{"finalizing",g.finalizing()},
        {"status",g.status()},{"calendar",c.recordingJobs()},{"tracking",c.passTracking()},{"archiveError",g.archiveError()}};
    if (op=="report") {
        auto row=g.report(id);
        if (row.isEmpty()) return failure("Unknown mission ID");
        const int offset=a["offset"].toInt(),limit=a["limit"].toInt(100);
        row["segmentOffset"]=offset;
        for (const auto& prefix:{QString("segment"),QString("audioSegment")}) {
            const auto files=row.value(prefix+"s").toList();
            row[prefix+"Count"]=files.size();
            if (row.contains(prefix+"s")) row[prefix+"s"]=files.mid(offset,limit);
        }
        return row;
    }
    if (op=="telemetry") {
        const auto from=a["fromMs"].toInteger(),to=a["toMs"].toInteger();
        if (to && from>to) return failure("Invalid time interval");
        return {{"rows",g.query(a["text"].toString(),from,to).mid(0,a["limit"].toInt(50))},{"error",g.archiveError()}};
    }
    if (op=="targets") {
        if (id.isEmpty()) return {{"targets",g.snapshot(a["utcMs"].toInteger(now))},{"replay",g.history()}};
        const auto report=g.report(id);
        if (report.isEmpty()) return failure("Unknown mission ID");
        const auto when=a["utcMs"].toInteger(report["finished"].toLongLong());
        return {{"targets",g.missionSnapshot(id,when)},{"replay",true},{"id",id},{"utcMs",when}};
    }
    if (op=="satellites") {
        QVariantList matches;
        const auto filter=a["text"].toString();
        for (const auto& row:g.catalog()) if (row.toMap()["label"].toString().contains(filter,Qt::CaseInsensitive)) matches<<row;
        return {{"station",g.station()},{"total",matches.size()},{"rows",matches.mid(a["offset"].toInt(),50)}};
    }
    if (op=="passes") {
        const auto p=g.prediction();
        const auto passes=p["passes"].toList();
        if (a.contains("index")) return index<passes.size() ? passes[index].toMap() : failure("Unknown pass");
        QVariantList windows;
        for (const auto& item:passes) {
            auto row=item.toMap();row.remove("passPath");windows<<row;
        }
        return {{"busy",g.computing()},{"forecastId",p["forecastId"]},{"passes",windows},{"error",p["error"]}};
    }
    if (op=="sky") {
        const auto target=a["target"].toString();
        if (target=="star" && (!a.contains("raHours") || !a.contains("decDeg"))) return failure("Provide right ascension and declination");
        return radio::skyPosition(target,a["lat"].toDouble(),a["lon"].toDouble(),a["raHours"].toDouble(),
            a["decDeg"].toDouble(),QDateTime::fromMSecsSinceEpoch(a["utcMs"].toInteger(now),QTimeZone::UTC));
    }
    if (op=="footprint") return {{"points",g.coverage(a["lat"].toDouble(),a["lon"].toDouble(),a["altKm"].toDouble())}};
    if (op=="propagation") return g.link(a["lat"].toDouble(),a["lon"].toDouble(),a["targetLat"].toDouble(),
        a["targetLon"].toDouble(),hz,a["txHeight"].toDouble(10),a["rxHeight"].toDouble(10),a["layerKm"].toDouble(300),
        a["criticalMHz"].toDouble(5),a["terrain"].toString());
    if (op=="tdoa") {
        if (!a["commonClock"].toBool()) return failure("All receivers must share a time base");
        QVariantList inputs;
        for (const auto suffix:{QString("A"),QString("B"),QString("C")}) {
            const auto file=localCapture(c.recordingDirectory(),a["file"+suffix].toString());
            if (!file.endsWith(".sigmf-meta",Qt::CaseInsensitive) ||
                QFileInfo(file.chopped(4)+"data").isSymLink()) return failure("Select local SigMF metadata and data pairs");
            inputs<<QVariantMap{{"file",QUrl::fromLocalFile(file)},{"lat",a["lat"+suffix].toDouble()},
                                {"lon",a["lon"+suffix].toDouble()}};
        }
        return c.analyzeTdoa(inputs,true);
    }
    if (op=="pointing") {
        auto look=c.aircraftLook(a["lat"].toDouble(),a["lon"].toDouble(),a["targetLat"].toDouble(),
                                 a["targetLon"].toDouble(),a["altFt"].toDouble());
        return look.isEmpty() ? failure("Undefined pointing") : look;
    }
    if (op=="rotator") return {{"ready",rotor.ready()},{"az",rotor.azimuth()},{"el",rotor.elevation()},{"status",rotor.status()}};
    if (op=="tx_state") return {{"tx",c.txState()},{"modes",c.txModules()}};
    if (op=="recordings") {
        const auto files=QDir(c.recordingDirectory()).entryList({"*.wav","*.sigmf-meta","*.sdriq"},QDir::Files|QDir::NoSymLinks,QDir::Time);
        return {{"files",files.mid(a["offset"].toInt(),100)},{"total",files.size()}};
    }
    auto changed=[&](bool ok) {
        if (!ok) return failure("Receiver rejected the request. Check current state, limits and device support.");
        auto result=state();
        result["accepted"]=true;
        return result;
    };
    auto mission=[&](bool ok) {
        if (!ok) return failure(g.status().isEmpty() ? "Mission request rejected" : g.status());
        return QVariantMap{{"accepted",true},{"status",g.status()},{"survey",g.survey()}};
    };
    auto decoder=a["decoder"].toString("auto");
    if (decoder=="none") decoder.clear();
    if (op=="stop_motion") {g.stopRotor();return changed(true);}
    if (op=="stop_tx") {c.stopTransmitter();return changed(true);}
    if (op=="mission_cancel") return g.cancelMission(id) ? mission(true) : failure("No active or pending mission with that ID");
    if (op=="mission_plan" || op=="pass_schedule" || op=="event_plan") {
        if (a["rotor"].toBool() && (access_<2 || !rotor.ready())) return failure("Requires physical access and a connected rotator");
        auto start=a["startMs"].toInteger();
        if (op=="pass_schedule") {
            start=g.prediction()["passes"].toList().value(index).toMap()["start"].toLongLong();
            if (!g.schedule(index,a["mode"].toString("NFM"),decoder,a["audio"].toBool(),a["rotor"].toBool(),
                            a["forecastId"].toString())) return mission(false);
        } else if (op=="event_plan") {
            const auto target=monitor.observation(a["eventKey"].toString());
            if (target.isEmpty()) return failure("Event no longer visible. Read sdrx_events again.");
            if (!start) start=now;
            if (!g.plan(target,start,a["seconds"].toInt(),a["mode"].toString("RAW"),decoder,
                        a["audio"].toBool(),a["width"].toDouble(target["width"].toDouble()))) return mission(false);
        } else {
            if (!start) start=now;
            QVariantMap target{{"hz",hz},{"kind",a["kind"].toString("radio")},{"id",a["name"].toString(c.formatFrequency(hz))}};
            if (a.contains("targetId")) target["targetId"]=a["targetId"].toString();
            if (a.contains("targetLat")!=a.contains("targetLon") || (a.contains("altFt") && !a.contains("targetLat")))
                return failure("Provide both target coordinates");
            if (a.contains("targetLat")) {
                target["lat"]=a["targetLat"].toDouble();target["lon"]=a["targetLon"].toDouble();
                target["altFt"]=a["altFt"].toDouble();
            }
            if (!g.plan(target,start,a["seconds"].toInt(),a["mode"].toString("NFM"),decoder,
                        a["audio"].toBool(),a["width"].toDouble())) return mission(false);
        }
        for (const auto& item:g.queue()) if (item.toMap()["start"].toLongLong()==start) return item.toMap();
        return mission(true);
    }
    if (op=="mission_replay") return mission(g.replay(id,a["segment"].toInt()));
    if (op=="station") {
        const auto orbit=a["tle"].toString();
        if (!orbit.isEmpty() && geo::elements(orbit.toUtf8()).size()!=1) return failure("Invalid orbital elements");
        g.remember(a["lat"].toDouble(),a["lon"].toDouble(),orbit,hz,a["mode"].toString());
        return g.station();
    }
    if (op=="predict" || op=="orbit" || op=="doppler") {
        if (op=="doppler") {
            if ((g.automated() && (enabled || !waiting)) || c.daily_ || c.txBusy_) return failure("Tracking reserved by another operation");
            if (!enabled) {c.stopPassTracking();return changed(true);}
            if (!c.receiveReady() || c.pass_ || c.recordingIq() || c.recordingAudio()) return failure("Start reception and stop previous tracking or recording first");
        }
        const int days=a["days"].toInt(1);
        const auto saved=g.station();
        const auto tle=a["tle"].toString(saved["tle"].toString());
        if (tle.isEmpty() || a.contains("lat")!=a.contains("lon") || (!saved.contains("lat") && !a.contains("lat")))
            return failure("Supply an orbit and paired station coordinates, or save a station first");
        const auto latitude=a["lat"].toDouble(saved["lat"].toDouble()),longitude=a["lon"].toDouble(saved["lon"].toDouble());
        const auto nominal=a["hz"].toDouble(saved.value("hz",hz).toDouble());
        if (op=="orbit") return radio::satellitePosition(tle,latitude,longitude,nominal,
            QDateTime::fromMSecsSinceEpoch(a["utcMs"].toInteger(now),QTimeZone::UTC),false);
        if (op=="doppler") return changed(c.startPassTracking(tle,latitude,longitude,nominal,-1));
        if (g.computing() || (days!=1 && days!=7)) return failure("Use 1 or 7 days. Wait for any running forecast.");
        const auto forecast=g.predict(tle,latitude,longitude,nominal,days);
        return {{"accepted",!forecast.isEmpty()},{"forecastId",forecast}};
    }
    if (op=="show") {
        if (!listening()) return failure("Use --mcp-connect with a desktop receiver");
        const QStringList pages={"receiver","map","satellites","decoders","propagation","layers","missions"};
        emit viewRequested(int(pages.indexOf(a["page"].toString()))-1);
        return changed(true);
    }
    if (op=="analyze") return mission(g.analyze(hz,a["width"].toDouble(c.activeBandwidth())));
    if (op=="discover") return mission(g.startSurvey(a["minSnr"].toDouble(12),a["seconds"].toInt(15),
        a["cooldown"].toInt(120),a["limit"].toInt(3),a["capture"].toBool()));
    if (op=="stop_discovery") {g.stopSurvey();return mission(true);}
    if (op=="cfar") {
        if (enabled && monitor.enabled() && a.size()>1) return failure("Stop CFAR before changing detector parameters");
        if (enabled && !monitor.enabled()) return changed(c.running() && monitor.start(a["training"].toInt(24),a["guard"].toInt(6),
            a["exponent"].toInt(5),a["minHits"].toInt(3),a["holdMs"].toInt(500)));
        if (!enabled) monitor.stop();
        return changed(true);
    }
    if (op=="event_search") {monitor.search(hz,a["span"].toDouble(),a["hours"].toInt(24));return changed(true);}
    if (op=="event_page") {
        if (monitor.busy() || (a["older"].toBool() ? !monitor.more() : monitor.page()<=1)) return failure("No page available or query still running");
        monitor.navigate(a["older"].toBool());
        return {{"accepted",true}};
    }
    if (op=="probe_select") {
        const auto tap=int(taps.indexOf(a["tap"].toString()));
        if (tap && !c.receiveReady()) return failure("Wait for live IQ before opening a probe");
        if (a.contains("vfo")) {
            if (!c.config_.hasVfo(vfo)) return failure("Missing VFO");
            c.setAnalysisInput(vfo);
        }
        if (a.contains("seconds")) c.setIntegrationSeconds(a["seconds"].toDouble());
        c.selectProbe(tap,a["integrate"].toBool());
        return {{"accepted",true},{"tap",taps.value(int(c.displayTap_))},{"input",c.analysisInput()}};
    }
    if (op=="vsa" || op=="ofdm" || op=="zoom" || op=="hold" || op=="slice") {
        if (!c.receiveReady()) return failure("Wait for live IQ before selecting an instrument");
        if (op=="hold") {
            if (enabled && !c.probeFrame().contains("rate")) return failure("Wait for a complete instrument frame");
            c.holdInstrument(enabled);return changed(c.instrumentHold_==enabled);
        }
        if (op=="slice") {
            if (c.displayTap_!=ProbeTap::ProcessedIf || !c.probeFrame().contains("scopeI"))
                return failure("Select the processed tap and wait for a sample block");
            auto sliced=c.sliceProbe(a["freeze"].toBool(true),a["fsk"].toBool(true),a["level"].toDouble(.5),a["baud"].toDouble());
            sliced["timing"]=c.frozenTiming();
            return sliced;
        }
        if (op=="vsa") {
            const int mode=int(vectors.indexOf(a["mode"].toString("auto")));
            VectorSettings s{VectorMode(mode),a["baud"].toDouble(),a["equalize"].toBool()};
            const int filter=int(filters.indexOf(a["filter"].toString("none")));
            s.filter=ReferenceFilter(filter);s.rolloff=a["rolloff"].toDouble(.35);
            s.trackClock=a["timing"].toBool();s.trackPhase=a["phase"].toBool();
            s.burst=a["burst"].toBool();s.gaussianBt=a["bt"].toDouble(.3);
            if (!s.valid()) return failure("Unsupported combination of clock, filter or modulation settings");
            auto options=a.toVariantMap();options["filter"]=filter;
            c.configureVector(mode,s.baud,s.equalize,options);
            c.selectProbe(int(ProbeTap::Vector),false);
        } else if (op=="ofdm") {
            if (!c.configureOfdm(a["useful"].toInt(),a["divisor"].toInt(),a["lag"].toInt(-1),a.toVariantMap()))
                return failure("Unsupported OFDM or cyclic-spectrum parameters");
            c.selectProbe(int(ProbeTap::Ofdm),false);
        } else {
            const int detector=int(detectors.indexOf(a["detector"].toString("peak")));
            const int measurement=int(measurements.indexOf(a["measurement"].toString("spectrum")));
            const ZoomSettings settings{a["offset"].toDouble(),a["span"].toDouble(),a["rbw"].toDouble(),
                a["vbw"].toDouble(),Detector(detector),ZoomMeasurement(measurement)};
            if (!settings.valid()) return failure("Unsupported zoom span or bandwidth");
            c.configureZoom(settings.offsetHz,settings.spanHz,settings.rbwHz,settings.vbwHz,detector,measurement);
            c.selectProbe(int(ProbeTap::Zoom),false);
        }
        return {{"accepted",true},{"tap",taps.value(int(c.displayTap_))},{"input",c.analysisInput()}};
    }
    if (op=="save_buffer") return changed(c.saveReplay());
    if (op=="save_trigger") {
        const auto path=capturePath(c.recordingDirectory(),"trigger");
        if (!c.exportTrigger(path)) return failure("Wait for a completed trigger and any previous export");
        return {{"accepted",true},{"file",path.fileName()}};
    }
    if (op=="trigger" && !enabled) {c.stopTrigger();return changed(true);}
    if (op=="dual" && !enabled) {c.cancelDual();return c.dualStatus();}
    if (op=="replay_buffer") {c.enableReplay(enabled);return changed(c.replayState()["enabled"].toBool()==enabled);}
    if (op=="snr_log") {
        if (a.contains("interval")) c.setSnrInterval(a["interval"].toDouble());
        if (c.snrLog()["enabled"].toBool()!=enabled && !c.toggleSnrLog()) return failure("Could not update SNR recording");
        return c.snrLog();
    }
    if (op=="record_bank" && !enabled) return changed(c.recordBank(false,0,0,{}));
    if (op=="bursts" && !enabled) return changed(c.armBursts(false,{},0,0));
    // The client that owns a manual recording, scanner or VFO must be able
    // to release it while a scheduled observation is waiting for that slot.
    const bool release=waiting && ((op=="record" && !enabled) || (op=="scan" && !enabled) ||
                                  op=="unmount" || op=="vfo_remove");
    if ((g.automated() && !release) || c.daily_ || c.txBusy_)
        return failure("Receiver reserved by a mission, calendar recording or transmitter");
    if (op=="point") return changed(access_>=2 && rotor.ready() && rotor.point(a["az"].toDouble(),a["el"].toDouble()));
    if (op=="trigger_ptt") return changed(access_>=2 && c.triggerRemotePtt());
    if (op=="record") {
        const bool iq=a["kind"]=="iq";
        if ((iq ? c.recordingIq() : c.recordingAudio())!=enabled) {
            if (iq) c.toggleIqRecording(); else c.toggleAudioRecording();
        }
        return changed((iq ? c.recordingIq() : c.recordingAudio())==enabled);
    }
    if (op=="setting" || op=="if_option") {
        if (op=="if_option") return changed(c.setIfOption(key,value));
        const auto settings=c.settings();
        if (!settings.contains(key) || key=="recording_directory" || key=="audio.plugins_enabled" ||
            key=="source.bias_tee" || key=="decoder.udp_port" || key.startsWith("recording.daily_") ||
            key.startsWith("recording.once_") || key.startsWith("source.raw_") || key.startsWith("secondary."))
            return failure("Setting not exposed. Use a dedicated tool or local interface.");
        if ((c.recordingAudio() || c.recordingIq()) && !key.startsWith("display.") && !key.startsWith("audio."))
            return failure("Recording in progress");
        const auto type=settings[key].metaType().id();
        if ((type==QMetaType::Bool && !a["value"].isBool()) || (type==QMetaType::QString && !a["value"].isString()) ||
            (type!=QMetaType::Bool && type!=QMetaType::QString && !a["value"].isDouble())) return failure("Wrong setting type");
        return changed(c.setSetting(key,value));
    }
    if (op=="bookmark_add") {
        const auto n=c.bookmarks().size();c.addBookmark(a["name"].toString());return changed(c.bookmarks().size()>n);
    }
    if (c.recordingIq() || c.recordingAudio()) return failure("Stop manual recording before reconfiguring the receiver");
    if (op=="record_bank") return changed(c.recordBank(enabled,a["channels"].toInt(4),a["spacingHz"].toDouble(12500),a["mode"].toString("NFM")));
    if (op=="bursts") return changed(c.armBursts(enabled,a["mode"].toString("NFM"),a["marginDb"].toInt(12),a["limit"].toInt(2)));
    if (op=="trigger") {
        if (!a.contains("threshold")) return failure("Provide a threshold to arm the trigger");
        return changed(c.armTrigger(int(triggerTracks.indexOf(a["track"].toString("amplitude"))),
            int(triggerEdges.indexOf(a["edge"].toString("rising"))),a["threshold"].toDouble(),a["widthUs"].toInt(),
            a["holdMs"].toInt(1000),a["single"].toBool(true)));
    }
    if (op=="dual") {
        const auto path=capturePath(c.recordingDirectory(),"dual");
        if (!c.captureDual(path)) return failure("Configure a coherent dual-channel receiver and start RX first");
        return {{"accepted",true},{"file",path.fileName()}};
    }
    if (op=="receive") {
        if (enabled) c.start();else c.stop();
        return changed(c.running()==enabled);
    }
    if (op=="refresh_devices") {
        if (c.running() || c.deviceRefreshBusy()) return failure("Stop RX or wait for discovery to finish");
        c.refreshDevices();return changed(true);
    }
    if (op=="refresh_frontend") {
        if (c.running() || c.sourceIndex()<6 || c.sourceIndex()>9) return failure("Select a stopped AOR or audio IQ source");
        c.refreshFrontend();return frontend();
    }
    if (op=="frontend_option") {
        if (c.running() || c.deviceRefreshBusy()) return failure("Stop RX and wait for device discovery first");
        if (!((frontendText.contains(key) && a["value"].isString()) ||
              (frontendFlags.contains(key) && a["value"].isBool()) ||
              (frontendNumbers.contains(key) && a["value"].isDouble()))) return failure("Wrong input option type");
        if (!c.setFrontendOption(key,value)) return failure("Unsupported input option or value");
        return frontend();
    }
    if (op=="source") {
        const auto source=a["source"].toString();
        const auto* choice=findSourceChoice(source.toStdString());
        if (!choice || c.running() || (source!="demo" && a.contains("demo"))) return failure("Stop RX and select an available source ID");
        if (source=="demo" && a.contains("demo")) c.setDemoIndex(a["demo"].toInt());
        else c.selectSource(int(choice-kSourceChoices));
        return changed(c.sourceId()==source);
    }
    if (op=="device") {
        if (c.running() || c.deviceRefreshBusy() || index>=c.deviceNames().size()) return failure("Invalid device index or busy");
        c.setDeviceIndex(index);return changed(c.deviceIndex()==index);
    }
    if (op=="rtl_tcp") return changed(c.configureRtlTcp(a["host"].toString(),a["port"].toInt(),QString::number(a["rate"].toInt())+" Sa/s",
                                                     a["gainDb"].toDouble(),a["ppm"].toInt(),a["agc"].toBool(true)));
    if (op=="sample_rate") return changed(!c.running() && c.applySampleRate(QString::number(a["rate"].toInt())));
    if (op=="gain") {
        const auto db=a["db"].toDouble();
        if (a.contains("stage")) return changed(c.applyDeviceGainStage(a["stage"].toString(),db));
        if (!c.deviceGainSupported() || c.hardwareAgc() || db<c.deviceGainMin() || db>c.deviceGainMax()) return failure("Gain unavailable, automatic or out of range");
        c.setDeviceGain(db);return changed(std::abs(c.deviceGain()-db)<=std::max(.01,c.deviceGainStep()/2));
    }
    if (op=="ppm") {
        if (!c.devicePpmSupported() && c.sourceIndex()!=3) return failure("PPM correction unavailable");
        const auto ppm=a["ppm"].toDouble();c.setDevicePpm(ppm);return changed(std::abs(c.devicePpm()-ppm)<.01);
    }
    if (op=="agc") {
        if (!c.hardwareAgcSupported()) return failure("Hardware AGC unavailable");
        c.setHardwareAgc(enabled);return changed(c.hardwareAgc()==enabled);
    }
    if (op=="antenna") return changed(c.applyDeviceAntenna(a["name"].toString()));
    if (op=="rf_bandwidth") return changed(c.applyDeviceBandwidth(QString::number(hz,'f',2)));
    if (op=="bias_tee") return changed(access_>=2 && (c.sourceId()=="funcube_plus"
        ? c.setFrontendOption("biasTee",enabled) : c.setSetting("source.bias_tee",enabled)));
    if (op=="hardware_input") {
        if ((key=="channel" || key=="referenceChannel") && (!a["value"].isDouble() || value.toDouble()!=a["value"].toInt(-2))) return failure("Expected channel index");
        if ((key=="tracking_filter" || key=="hdr") && !a["value"].isBool()) return failure("Expected boolean");
        if ((key=="clock" || key=="time" || key=="ppsEpoch") && !a["value"].isString()) return failure("Expected string");
        return changed(c.setHardwareInput(key,value));
    }
    if (op=="buffer") return changed(c.setRxBuffer(a["field"].toString(),a["value"].toInt()));
    if (op=="center") {
        for (const auto& entry:c.vfos()) {
            const auto v=entry.toMap();
            if (!v["present"].toBool() || !v["id"].toInt()) continue;
            const auto [lo,hi]=tuningRange(c.sampleRate(),v["bandwidth"].toDouble(),v["mode"].toString().toStdString());
            const auto offset=v["frequency"].toDouble()-hz;
            if (offset<lo || offset>hi) return failure("A secondary VFO would be outside the new passband");
        }
        c.setCenterFrequency(hz);return changed(std::abs(c.centerFrequency()-hz)<1);
    }
    if (op=="tune") {
        if (c.pass_ || c.scanning_) return failure("Stop scanning and pass tracking before tuning");
        const auto mode=a["mode"].toString(c.activeModeName());
        const auto width=a["width"].toDouble(a.contains("mode") ? c.modeDefaultBandwidth(c.demodModes().indexOf(mode)) : c.activeBandwidth());
        if (width<minimumBandwidth(mode.toStdString(),c.sampleRate()) || width>c.maxBandwidthHz()) return failure("Channel width not supported at current sample rate");
        return changed(c.applyActivePreset(hz,mode.toStdString(),width));
    }
    if (op=="vfo_add") return changed(c.addVfo()>=0);
    if (op=="vfo_select") {
        if (!c.config_.hasVfo(vfo)) return failure("Missing VFO");
        c.setActiveVfo(vfo);return changed(c.activeVfo()==vfo);
    }
    if (op=="vfo_remove") return changed((!c.engine_ || !c.engine_->nativeChannel(vfo)) && c.removeVfo(vfo));
    if (op=="bookmark_recall") {
        if (index>=c.bookmarks().size()) return failure("Unknown preset");
        c.recallBookmark(index);return changed(true);
    }
    if (op=="scan_range") {
        auto field=[&](const char* k){return QString::number(a[k].toDouble(),'f',3)+" Hz";};
        const bool ok=c.configureScanRange(field("startHz"),field("endHz"),field("stepHz"));
        if (ok) c.setScanMode(1);
        return changed(ok);
    }
    if (op=="scan_options") {
        if (c.scanning()) return failure("Stop scanning before changing its options");
        const auto s=scanSettings();
        if (!c.configureScanOptions(a["dwellMs"].toInt(s["dwellMs"].toInt()),a["hangMs"].toInt(s["hangMs"].toInt()),
            a["peakSkip"].toBool(s["peakSkip"].toBool()),a["autoMode"].toBool(s["autoMode"].toBool()),
            a["exclusions"].toString(s["exclusions"].toString()))) return failure("Invalid scan settings");
        if (a.contains("mode")) c.setScanMode(a["mode"]=="range" ? 1 : 0);
        if (a.contains("holdSeconds")) c.setScanHoldSeconds(a["holdSeconds"].toDouble());
        if (a.contains("recordOnHit")) c.setScanRecordOnHit(a["recordOnHit"].toBool());
        return scanSettings();
    }
    if (op=="scan") {c.setScanning(enabled);return changed(c.scanning()==enabled);}
    if (op=="scan_skip") {
        if (!c.scanning()) return failure("Scan is not active");
        c.skipScan();return changed(true);
    }
    if (op=="open_iq") {
        const auto file=localCapture(c.recordingDirectory(),a["name"].toString());
        if (file.isEmpty()) return failure("Select a capture from the local recording directory");
        c.loadWavFile(QUrl::fromLocalFile(file));return changed(c.sourceIndex()==1 && QFileInfo(file)==QFileInfo(c.wavPath()));
    }
    if (op=="seek") {
        const auto seconds=a["seconds"].toDouble();
        if (c.playbackDuration()<=0 || seconds>c.playbackDuration()) return failure("Position outside a recording");
        c.seekPlayback(seconds);return changed(true);
    }
    if (op=="mount") {
        if (a.contains("lat")!=a.contains("lon")) return failure("Provide both reference coordinates");
        QVariantMap options;
        for (const auto field:{"lat","lon","name","declination","service","symbols","tvKhz","integration","sf","bw","cr"})
            if (a.contains(field)) options[field]=a[field].toVariant();
        return changed(c.mountReceiver(decoder,a["newVfo"].toBool(),a["baud"].toDouble(45.45),
                                       a["shift"].toDouble(170),a["reverse"].toBool(),options));
    }
    if (op=="unmount") {
        if (!c.engine_ || !c.engine_->nativeChannel(vfo)) return failure("No decoder on this VFO");
        c.unmountReceiver(vfo);return changed(!c.engine_->nativeChannel(vfo));
    }
    return failure("Unsupported operation");
}
} // namespace sdrx
