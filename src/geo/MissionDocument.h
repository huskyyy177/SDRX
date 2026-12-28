// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QVariantMap>

namespace sdrx::geo {
// Stand-alone, printable UTF-8. All operator and over-the-air text is escaped.
QByteArray missionDocument(const QVariantMap& job,bool english);
}
