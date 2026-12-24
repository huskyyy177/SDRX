// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QString>

namespace sdrx {
// Explicit, receive-only hardware benchmark. Never loads the user's profile.
int runReceiverBenchmark(const QString& planFile,const QString& reportFile);
}
