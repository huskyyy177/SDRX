#pragma once
#include <QString>
#include <QVariantList>

namespace sdrx::radio {
// Discover signalled, broadband HbbTV applications in a bounded local transport-stream sample.
QVariantList readBroadcastApps(const QString& path);
}
