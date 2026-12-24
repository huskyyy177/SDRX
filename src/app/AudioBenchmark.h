// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QString>

namespace sdrx {
// Offline native-rate audio measurements. No device, receiver or GUI required.
int runAudioBenchmark(const QString& planFile,const QString& reportFile);
}
