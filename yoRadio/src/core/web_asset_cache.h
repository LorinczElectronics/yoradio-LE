#ifndef LE_WEB_ASSET_CACHE_H
#define LE_WEB_ASSET_CACHE_H
class AsyncWebServer;
namespace WebAssetCache {
void begin(AsyncWebServer& server);
bool refresh(const char* filename);
unsigned count();
}
#endif
