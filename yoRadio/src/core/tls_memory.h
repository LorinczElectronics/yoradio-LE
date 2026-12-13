#pragma once
#include <Arduino.h>

namespace TlsMemory {
// Install once, during setup before networking/plugins can start TLS.
void begin();
String report();
}
