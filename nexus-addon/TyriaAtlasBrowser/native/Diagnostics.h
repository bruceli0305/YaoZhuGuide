#pragma once

#include "../NexusApi.h"

namespace yaozhu {

void LogDiagnostic(NexusLogLevel level, const char* format, ...);
void DrainDiagnostics(NexusLogFn log);

}
