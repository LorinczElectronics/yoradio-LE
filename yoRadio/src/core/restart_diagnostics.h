#ifndef LE_RESTART_DIAGNOSTICS_H
#define LE_RESTART_DIAGNOSTICS_H
#include <stddef.h>
class AsyncWebServer;
namespace RestartDiagnostics {
void begin();
void recordUiEvent(const char* event);
void performanceSnapshot(char* output, size_t capacity);
void registerRoutes(AsyncWebServer& server);
}
#endif
