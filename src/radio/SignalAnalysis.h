// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/SignalSurvey.h"
#include <QStringList>
#include <QVariantMap>
#include <optional>

namespace sdrx::radio {
struct Message;
// Snapshot values only. No access to a running receiver or QML from the worker.
struct SignalRequest {
    double hz=0, width=0;
    QString band;
    QStringList available;
    bool trials=true;
    // Only a mission can ask for the checked frame log. Times are tied
    // to the actual contiguous capture, never to the worker's wall clock.
    std::optional<qint64> windowUtcMs={};
    // Keep the overlap for frame trials but rank fresh modulation first.
    std::size_t overlapSamples=0;
};

QVariantMap messageFields(const Message& m);
QVariantMap identifySignal(std::span<const cf32> iq,double rate,double center,const SignalRequest& request);
QVariantMap decodeEvidence(const QString& decoder,std::uint64_t frames,
                           std::optional<std::uint64_t> rejected={},bool failed=false);
// Exposed separately to make ambiguity, rate limits and the trial policy testable.
QVariantList protocolCandidates(const QVariantMap& analysis,const SignalRequest& request,double rate);
QString selectDecoder(const QVariantList& candidates);
} // namespace sdrx::radio
