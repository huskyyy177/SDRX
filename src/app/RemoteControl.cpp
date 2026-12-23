#include <grpcpp/grpcpp.h>
#include <google/protobuf/util/json_util.h>
#include "receiver.grpc.pb.h"
#include <ixwebsocket/IXWebSocketServer.h>
#include <ixwebsocket/IXNetSystem.h>
#include "app/RemoteControl.h"
#include "ui/SpectrumItem.h"
#include "app/RtlMirror.h"
#include "app/AppController.h"
#include "app/RigControl.h"
#include "dsp/Simd.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <atomic>
#include <chrono>
#include <future>
#include <cmath>
#include <mutex>
#include <shared_mutex>

namespace sdrx {
using namespace std::chrono_literals;
namespace {
using v1::Command;
using v1::State;
struct Result { grpc::Status status; State state; };
void latency(v1::Latency* out,const LatencyStats& stats) {
    out->set_total(stats.total);out->set_samples(stats.samples);out->set_span_ms(stats.spanMs);
    out->set_p50_ms(stats.p50Ms);out->set_p95_ms(stats.p95Ms);
    out->set_p99_ms(stats.p99Ms);out->set_max_ms(stats.maxMs);
}
void monitorState(v1::Monitor* out,const MonitorStats& m) {
    out->set_running(m.running);out->set_queued_ms(m.bufferMs);out->set_headroom_ms(m.headroomMs);
    out->set_correction_ppm(m.correctionPpm);out->set_refills(m.refills);
    if (m.callback.samples) latency(out->mutable_callback(),m.callback);
}
void performance(State& state,const AppController& app,const EngineStats& stats) {
    state.set_receiver_id(stats.receiverId);state.set_elapsed_seconds(stats.elapsedSeconds);
    state.set_samples_read(stats.samplesRead);state.set_dsp_load_percent(stats.dspLoadPercent);
    state.set_dsp_headroom_ms(stats.dspHeadroomMs);state.set_spectrum_headroom_ms(stats.spectrumHeadroomMs);
    if (stats.fftPublication.samples) latency(state.mutable_fft_publication(),stats.fftPublication);
    if (stats.presentation.samples) latency(state.mutable_presentation(),stats.presentation);
    monitorState(state.mutable_monitor(),stats.monitor);
    for (unsigned i=0;i<stats.vfoMonitors.size();++i) {
        const auto& m=stats.vfoMonitors[i];
        if (m.running || m.callback.total || m.refills) monitorState(&(*state.mutable_vfo_monitors())[i],m);
    }
    state.set_audio_dropped_frames(stats.audioDropped);
    state.set_last_loss_reason(stats.lastLossReason);
    if (stats.lastLossSeconds>=0) state.set_last_loss_seconds(stats.lastLossSeconds);
    state.set_control_wait_peak_ms(stats.sourceControlPeakMs);state.set_read_wait_peak_ms(stats.sourceReadWaitPeakMs);
    state.set_iq_queue_bytes(stats.iqProgress.queueBytes);state.set_iq_peak_queue_bytes(stats.iqProgress.peakQueueBytes);
    state.set_iq_catchup_ms(stats.iqProgress.catchupMs);
    state.set_iq_writer_dropped_frames(stats.iqProgress.droppedFrames);
    state.set_audio_writer_dropped_frames(stats.audioProgress.droppedFrames);
    const auto& t=stats.tuning;
    state.set_tune_state(t.state());
    if (t.roundTripMs>=0) state.set_tune_round_trip_ms(t.roundTripMs);
    if (t.settleMs>=0) state.set_tune_settle_ms(t.settleMs);
    state.set_tune_discarded_samples(t.discarded);state.set_unknown_length_packets(t.unknownPackets);
    state.set_endpoint_restarts(t.restarts);
    state.set_fft_workers(stats.fftWorkers);state.set_process_fft_budget(stats.fftResources.budget);
    state.set_process_fft_active(stats.fftResources.active);state.set_process_fft_peak(stats.fftResources.peak);
    state.set_process_idle_spectrum_bytes(stats.idleSpectrumBytes);
    state.set_process_review_bytes(SpectrumItem::reviewStorageBytes());
    if (stats.lastBlockUtcMs) {
        state.set_last_block_utc_ms(stats.lastBlockUtcMs);
        state.set_last_block_age_ms(stats.lastBlockAgeMs);
    }
    state.set_device_check_json(QJsonDocument(QJsonObject::fromVariantMap(app.receiverCheck())).toJson(QJsonDocument::Compact).toStdString());
    for (const auto& worker:app.workerStats()) {
        auto* out=state.add_plugins();
        out->set_name(worker.name);out->set_alive(worker.alive);out->set_calls(worker.calls);
        out->set_timeouts(worker.timeouts);out->set_bypasses(worker.bypassed);out->set_dropped_blocks(worker.dropped);
        out->set_faults(worker.faults);out->set_last_ms(worker.lastMs);out->set_peak_ms(worker.peakMs);
    }
}
struct Pending { std::atomic_bool claimed{false}; std::promise<Result> result; };
std::string jsonError(const std::string& id, const std::string& error) {
    return QJsonDocument(QJsonObject{{"id", QString::fromStdString(id)}, {"error", QString::fromStdString(error)}})
        .toJson(QJsonDocument::Compact).toStdString();
}
}
struct RemoteControl::Impl final : v1::Receiver::Service {
    explicit Impl(AppController& receiver) : app(receiver), rig(receiver.rigReceiver()) {}
    AppController& app;
    RigReceiver rig;
    QObject dispatch;
    std::unique_ptr<RtlMirror> mirror;
    std::atomic_bool closing{false};
    std::shared_mutex wsReplies;
    bool networkStarted = false;
    std::unique_ptr<ix::WebSocketServer> ws;
    std::unique_ptr<grpc::Server> rpc;

    Result apply(const Command& cmd) {
        using grpc::StatusCode;
        Result r;
        const auto invalid = [](const char* text) -> Result { return {{StatusCode::INVALID_ARGUMENT,text},{}}; };
        bool accepted = true;
        switch (cmd.operation_case()) {
        case Command::kGetState: break;
        case Command::kSetReceiving:
            if (cmd.set_receiving().enabled()) app.start(); else app.stop();
            accepted=app.running()==cmd.set_receiving().enabled(); break;
        case Command::kAddVfo: accepted=app.addVfo()>=0; break;
        case Command::kRemoveVfo: accepted=cmd.remove_vfo().index()<kMaxVfos && app.removeVfo(int(cmd.remove_vfo().index())); break;
        case Command::kStartTx: accepted = app.triggerRemotePtt(); break;
        case Command::kStopTx: app.stopTransmitter(); break;
        case Command::kSetRecording: {
            const auto& op=cmd.set_recording();
            if (!v1::Recording_Kind_IsValid(op.kind())) return invalid("unknown recording kind");
            const bool iq=op.kind()==v1::Recording::IQ;
            const auto active=[&]{return iq ? app.recordingIq() : app.recordingAudio();};
            if (active()!=op.enabled()) { if (iq) app.toggleIqRecording(); else app.toggleAudioRecording(); }
            accepted=active()==op.enabled(); break;
        }
        case Command::kSetScanning: app.setScanning(cmd.set_scanning().enabled()); accepted=app.scanning()==cmd.set_scanning().enabled(); break;
        case Command::kSetGain: {
            const auto& gain=cmd.set_gain();
            if (!std::isfinite(gain.db())) return invalid("finite gain required");
            if (!gain.stage().empty()) accepted=app.applyDeviceGainStage(QString::fromStdString(gain.stage()),gain.db());
            else if (!app.deviceGainSupported() || app.hardwareAgc() || gain.db()<app.deviceGainMin() || gain.db()>app.deviceGainMax()) accepted=false;
            else { app.setDeviceGain(gain.db()); accepted=std::abs(app.deviceGain()-gain.db()) <= std::max(.01,app.deviceGainStep()/2); }
            break;
        }
        case Command::kBookmark: {
            const auto& b=cmd.bookmark();
            if (b.action()==v1::BookmarkAction::ADD_CURRENT) {
                if (b.name().empty() || b.name().size()>128 || app.bookmarks().size()>=4096) return invalid("invalid bookmark name or limit");
                app.addBookmark(QString::fromStdString(b.name()));
            } else {
                if (b.index()>=app.bookmarks().size()) return invalid("invalid bookmark index");
                if (b.action()==v1::BookmarkAction::RECALL) app.recallBookmark(int(b.index()));
                else if (b.action()==v1::BookmarkAction::REMOVE) app.removeBookmark(int(b.index()));
                else return invalid("unknown bookmark action");
            }
            break;
        }
        case Command::kSetIfOption: case Command::kSetOption: {
            const bool atIf=cmd.has_set_if_option();
            const auto& opt=atIf ? cmd.set_if_option() : cmd.set_option();
            const auto key=QString::fromStdString(opt.key()); QVariant value;
            if (opt.has_flag()) value=opt.flag();
            else if (opt.has_number() && std::isfinite(opt.number())) value=opt.number();
            else if (opt.has_text() && opt.text().size()<=128) value=QString::fromStdString(opt.text());
            else return invalid("missing or invalid option value");
            if (!atIf && !(key.startsWith("display.") || key.startsWith("audio.") || key.startsWith("demod.") || key.startsWith("recording.")))
                return invalid("unknown receiver option namespace");
            accepted=atIf ? app.setIfOption(key,value) : app.setSetting(key,value); break;
        }
        case Command::kTune: {
            const auto hz = cmd.tune().frequency_hz();
            if (hz < 1 || hz > 9999999999LL) return invalid("frequencyHz outside receiver range");
            accepted = rig.tune(hz);
            break;
        }
        case Command::kSetMode: {
            const auto name = QString::fromStdString(cmd.set_mode().name()).toUpper();
            const auto width = cmd.set_mode().bandwidth_hz();
            if (!app.demodModes().contains(name) || (width && (width < minimumBandwidth(name.toStdString(),app.sampleRate()) || width > app.maxBandwidthHz())))
                return invalid("unknown mode or unsupported bandwidthHz");
            accepted = rig.setMode(name.toLatin1(), static_cast<int>(width));
            break;
        }
        case Command::kMeasurePowerReference: {
            const auto& ref = cmd.measure_power_reference();
            if (!ref.has_dbm() || !std::isfinite(ref.dbm()) || ref.dbm() < -160 || ref.dbm() > 20)
                return invalid("known input level required in dBm (-160 to +20)");
            accepted = app.measurePowerReference(ref.dbm());
            break;
        }
        case Command::kSelectVfo:
            if (cmd.select_vfo().index() >= kMaxVfos) return invalid("VFO index outside receiver range");
            accepted = rig.select(static_cast<int>(cmd.select_vfo().index()));
            break;
        default: return invalid("specify one receiver operation");
        }
        if (!accepted) return {{StatusCode::FAILED_PRECONDITION,"receiver rejected operation in current configuration"},{}};
        r.state.set_recording_iq(app.recordingIq()); r.state.set_recording_audio(app.recordingAudio());
        r.state.set_scanning(app.scanning()); r.state.set_bookmark_count(static_cast<unsigned>(app.bookmarks().size()));
        r.state.set_id(cmd.id());
        r.state.set_vfo(app.activeVfo());
        r.state.set_frequency_hz(rig.frequency());
        r.state.set_mode(app.activeModeName().toStdString());
        r.state.set_bandwidth_hz(rig.width());
        r.state.set_running(app.running());
        r.state.set_sample_rate(app.sampleRate());
        r.state.set_dsp_backend(detail::firKernels().avx2 ? "avx2" : "scalar");
        r.state.set_source(app.sourceId().toStdString());
        r.state.set_dropped_samples(static_cast<std::uint64_t>(app.droppedSamples()));
        r.state.set_source_overflows(app.sourceOverflows());
        const auto& stats=app.receiverStats();
        performance(r.state,app,stats);
        r.state.set_rf_revision(stats.rfRevision);
        r.state.set_iq_boundaries(stats.iqGapCount);
        r.state.set_dsp_resets(stats.dspResets);
        r.state.set_stale_iq_samples(stats.staleIq);
        r.state.set_repaired_shards(stats.inputLoss.repairedShards);
        r.state.set_lost_remote_frames(stats.inputLoss.lostFrames);
        r.state.set_lost_remote_samples(stats.inputLoss.lostFrameSamples);
        r.state.set_unknown_remote_frames(stats.inputLoss.unknownFrames);
        r.state.set_sender_restarts(stats.inputLoss.restarts);
        r.state.set_source_queue_dropped(stats.inputLoss.queueDropped);
        r.state.set_spectrum_frames(app.spectrumFrames());
        r.state.set_skipped_fft_windows(app.skippedFftWindows());
        r.state.set_spectrum_queue_dropped_samples(app.spectrumQueueDropped());
        r.state.set_mix_dropped_frames(app.mixDroppedFrames());
        r.state.set_fft_size(app.fftSize());
        r.state.set_gpu_fft(app.gpuFftActive());
        r.state.set_fft_fps(app.fftFps());
        r.state.set_fft_load_percent(app.fftLoad());
        r.state.set_channelized_vfos(app.bankChannels());
        r.state.set_primary_stereo_locked(app.stereoLocked());
        const auto panel = app.devicePanel();
        if (panel.value("isOpen").toBool()) {
            r.state.set_device_gain_db(app.deviceGain());
            for (const auto& entry : panel.value("gainStages").toList()) {
                const auto stage = entry.toMap();
                (*r.state.mutable_gain_stages_db())[stage.value("name").toString().toStdString()] = stage.value("value").toDouble();
            }
        }
        const auto curve=app.powerCalibration();
        r.state.set_calibration_available(curve.value("available").toBool());
        r.state.set_calibration_measuring(curve.value("measuring").toBool());
        r.state.set_calibration_points(curve.value("points").toUInt());
        if (curve.value("matched").toBool()) r.state.set_curve_offset_db(curve.value("offset").toDouble());
        const auto meter = app.activeMeter();
        r.state.set_receiving(app.receiveReady() && meter.value("receiving").toBool());
        if (r.state.receiving()) {
            r.state.set_channel_dbfs(meter.value("power").toDouble());
            r.state.set_reference_dbfs(meter.value("referenceDb").toDouble());
        }
        return r;
    }
    Result execute(const Command& cmd, grpc::ServerContext* context = nullptr) {
        auto pending = std::make_shared<Pending>();
        auto future = pending->result.get_future();
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        if (!closing.load()) QMetaObject::invokeMethod(&dispatch, [this, pending, cmd, deadline] {
            if (pending->claimed.exchange(true)) return;
            if (closing.load() || std::chrono::steady_clock::now() >= deadline)
                pending->result.set_value({{grpc::StatusCode::UNAVAILABLE,"receiver unavailable"},{}});
            else pending->result.set_value(apply(cmd));
        }, Qt::QueuedConnection);
        while (future.wait_for(10ms) != std::future_status::ready) {
            if (closing.load() || (context && context->IsCancelled()) || std::chrono::steady_clock::now() >= deadline) {
                pending->claimed.store(true);
                const auto code = closing.load() ? grpc::StatusCode::UNAVAILABLE :
                    context && context->IsCancelled() ? grpc::StatusCode::CANCELLED : grpc::StatusCode::DEADLINE_EXCEEDED;
                return {{code, "receiver request interrupted"},{}};
            }
        }
        return future.get();
    }
    grpc::Status Execute(grpc::ServerContext* ctx, const Command* cmd, State* out) override {
        auto result = execute(*cmd,ctx);
        *out = std::move(result.state);
        return result.status;
    }
    grpc::Status stream(SampleBroadcast& feed, grpc::ServerContext* ctx, grpc::ServerWriter<v1::SampleBlock>* writer) {
        auto reader=feed.subscribe();
        if (!reader) return {grpc::StatusCode::RESOURCE_EXHAUSTED,"too many stream readers"};
        while (!closing.load() && !ctx->IsCancelled()) {
            std::uint64_t lost=0;
            auto block=reader->read(100ms,lost);
            if (!block) continue;
            v1::SampleBlock response;
            response.set_sequence(block->sequence); response.set_session(block->session);
            response.set_sample_rate(block->rate); response.set_center_hz(block->center);
            response.set_skipped_blocks(lost); response.set_pairs(block->pairs.data(),block->pairs.size()*sizeof(float));
            auto& origin=*response.mutable_origin();
            const auto& rf=block->rf;
            origin.set_source_sequence(rf.sequence);
            if (rf.sourceIndex) origin.set_source_index(*rf.sourceIndex);
            origin.set_index_exact(rf.indexExact);
            origin.set_input_count(block->inputCount);
            origin.set_input_rate(block->inputRate);
            origin.set_center_hz(rf.centerHz);
            origin.set_rf_revision(rf.revision);
            origin.set_ppm(rf.ppm);
            if (rf.deviceTimeNs) origin.set_device_time_ns(*rf.deviceTimeNs);
            if (rf.gainDb) origin.set_gain_db(*rf.gainDb);
            origin.set_automatic_gain(rf.automaticGain);
            origin.set_iq_correction(rf.processing.correction);
            origin.set_invert_spectrum(rf.processing.invertSpectrum);
            origin.set_remove_dc(rf.processing.removeDc);
            if (rf.gap) {
                origin.set_gap_reason(rf.gap.names());
                origin.set_known_lost_samples(rf.gap.samples);
                origin.set_unknown_length(rf.gap.unknown);
                origin.set_lost_frames(rf.gap.frames);
            }
            if (!writer->Write(response)) break;
        }
        return grpc::Status::OK;
    }
    grpc::Status StreamIQ(grpc::ServerContext* ctx,const v1::Empty*,grpc::ServerWriter<v1::SampleBlock>* writer) override {
        return stream(app.broadcast()->iq,ctx,writer);
    }
    grpc::Status StreamAudio(grpc::ServerContext* ctx,const v1::Empty*,grpc::ServerWriter<v1::SampleBlock>* writer) override {
        return stream(app.broadcast()->audio,ctx,writer);
    }
    void websocket(ix::WebSocket& client, const ix::WebSocketMessagePtr& message, int port) {
        if (message->type == ix::WebSocketMessageType::Open) {
            const auto& h = message->openInfo.headers;
            const auto origin = h.find("Origin");
            if (origin != h.end()) {
                const QUrl value(QString::fromStdString(origin->second));
                if (value.scheme() != "http" || (value.host() != "127.0.0.1" && value.host() != "localhost") || value.port(80) != port)
                    client.close(1008,"origin rejected");
            }
            return;
        }
        if (message->type != ix::WebSocketMessageType::Message) return;
        std::shared_lock reply(wsReplies);
        if (closing.load()) return;
        if (message->binary || message->str.size() > 16384) { client.close(message->binary ? 1003 : 1009,"expected short text command"); return; }
        Command cmd;
        if (!google::protobuf::util::JsonStringToMessage(message->str, &cmd).ok()) {
            client.sendText(jsonError({},"invalid receiver command JSON")); return;
        }
        const auto result = execute(cmd);
        if (!result.status.ok()) { client.sendText(jsonError(cmd.id(),result.status.error_message())); return; }
        google::protobuf::util::JsonPrintOptions options;
        options.always_print_fields_with_no_presence = true;
        std::string json;
        if (!google::protobuf::util::MessageToJsonString(result.state,&json,options).ok()) json = jsonError(cmd.id(),"serialization failed");
        client.sendText(json);
    }
    ~Impl() override {
        closing.store(true);
        if (ws) {
            // Headless stop exits the Qt event loop inside apply(). Let the
            // requesting thread send its reply before IX closes the socket.
            // Release the barrier before stop() joins the callback threads.
            { std::unique_lock drain(wsReplies); }
            ws->stop();
        }
        if (rpc) { rpc->Shutdown(std::chrono::system_clock::now()+500ms); rpc->Wait(); }
        if (networkStarted) ix::uninitNetSystem();
    }
};
RemoteControl::RemoteControl(AppController& receiver) : impl_(std::make_unique<Impl>(receiver)) {}
RemoteControl::~RemoteControl() = default;
bool RemoteControl::start(int websocketPort, int grpcPort, QString& error, int rtlPort,const QString& rtlBind) {
    if (websocketPort < 0 || websocketPort > 65535 || grpcPort < 0 || grpcPort > 65535 || (grpcPort && grpcPort == websocketPort)) {
        error = "Invalid or conflicting receiver API ports"; return false;
    }
    if (rtlPort) {
        impl_->mirror=std::make_unique<RtlMirror>(impl_->app.broadcast()->iq);
        if (!impl_->mirror->start(rtlBind,rtlPort,error)) return false;
    }
    if (websocketPort) {
        impl_->networkStarted = ix::initNetSystem();
        if (!impl_->networkStarted) { error = "WebSocket network initialization failed"; return false; }
        impl_->ws = std::make_unique<ix::WebSocketServer>(websocketPort, "127.0.0.1");
        impl_->ws->disablePerMessageDeflate();
        impl_->ws->setOnClientMessageCallback([server=impl_.get(),websocketPort](std::shared_ptr<ix::ConnectionState>, ix::WebSocket& client, const ix::WebSocketMessagePtr& msg) {
            server->websocket(client,msg,websocketPort);
        });
        auto result = impl_->ws->listen();
        if (!result.first) { error = QString::fromStdString(result.second); return false; }
        impl_->ws->start();
    }
    if (grpcPort) {
        grpc::ServerBuilder builder;
        builder.SetMaxReceiveMessageSize(16384);
        int selected = 0;
        builder.AddChannelArgument(GRPC_ARG_ALLOW_REUSEPORT, 0);
        builder.AddListeningPort("127.0.0.1:"+std::to_string(grpcPort), grpc::InsecureServerCredentials(), &selected);
        builder.RegisterService(impl_.get());
        impl_->rpc = builder.BuildAndStart();
        if (!impl_->rpc || selected != grpcPort) { error = "Could not bind gRPC receiver port"; return false; }
    }
    return true;
}
} // namespace sdrx
