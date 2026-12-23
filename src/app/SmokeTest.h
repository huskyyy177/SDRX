#pragma once

#include <QString>

class QQuickWindow;

namespace sdrx {

class AppController;
class ReceiverWindows;
void scheduleReceiverBench(AppController& primary,ReceiverWindows& windows,const QString& directory);

// Explicit diagnostic entry points; neither is called during normal startup.
int runControllerChecks(const QString& outputDirectory);
void scheduleUiSmoke(AppController* controller, QQuickWindow* window,
                     const QString& outputDirectory);

} // namespace sdrx
