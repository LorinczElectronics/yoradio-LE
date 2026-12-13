#include "options.h"
#include "web_asset_cache.h"
#include "../AsyncWebServer/ESPAsyncWebServer.h"
#include "../AsyncWebServer/WebResponseImpl.h"
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <new>
#include <memory>
namespace WebAssetCache {
namespace {
struct AssetData {
  unsigned refs=1;
  size_t size=0;
  uint32_t fingerprint=0;
  uint8_t* bytes() { return reinterpret_cast<uint8_t*>(this+1); }
};
struct Asset {
  const char* file;
  const char* type;
  AssetData* data=nullptr;
};
portMUX_TYPE cacheMux=portMUX_INITIALIZER_UNLOCKED;

void release(AssetData* data) {
  if (!data) return;
  portENTER_CRITICAL(&cacheMux);
  const bool last=--data->refs==0;
  portEXIT_CRITICAL(&cacheMux);
  if (last) {
    data->~AssetData();
    heap_caps_free(data);
  }
}
using AssetRef=std::unique_ptr<AssetData, decltype(&release)>;

AssetRef current(const Asset& asset) {
  portENTER_CRITICAL(&cacheMux);
  auto* data=asset.data;
  if (data) ++data->refs;
  portEXIT_CRITICAL(&cacheMux);
  return AssetRef(data,release);
}

class CachedResponse final : public AsyncProgmemResponse {
public:
  CachedResponse(const char* type, AssetRef&& source)
    : AsyncProgmemResponse(200,type,source->bytes(),source->size), data(std::move(source)) {}
private:
  AssetRef data;
};

bool load(Asset& asset) {
  File file=SPIFFS.open(String("/www/")+asset.file,"r");
  if (!file) return false;
  const size_t size=file.size();
  if (!size || size>SIZE_MAX-sizeof(AssetData)) return false;
  void* memory=heap_caps_malloc(sizeof(AssetData)+size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if (!memory) return false;
  AssetRef data(new(memory) AssetData,release);
  data->size=size;
  if (file.read(data->bytes(),size)!=size) return false;
  file.close();
  uint32_t hash=2166136261u;
  for (size_t i=0;i<size;++i) hash=(hash^data->bytes()[i])*16777619u;
  data->fingerprint=hash;

  // Active HTTP responses hold their own reference to the old bytes.
  portENTER_CRITICAL(&cacheMux);
  auto* previous=asset.data;
  asset.data=data.release();
  portEXIT_CRITICAL(&cacheMux);
  release(previous);
  return true;
}

Asset assets[]={
 {"dragpl.js.gz","application/javascript"}, {"ir.css.gz","text/css"},
 {"ir.js.gz","application/javascript"}, {"irrecord.html.gz","text/html"},
 {"logo.svg.gz","image/svg+xml"}, {"options.html.gz","text/html"},
 {"player.html.gz","text/html"}, {"script.js.gz","application/javascript"},
 {"style.css.gz","text/css"}, {"theme.css","text/css"},
 {"updform.html.gz","text/html"}, {"le-roman.woff","font/woff"}
};
bool matches(const String& url,const char* file) {
  if (!url.startsWith("/")) return false;
  const size_t nameLength=strlen(file), urlLength=url.length()-1;
  if (urlLength==nameLength) return strcmp(url.c_str()+1,file)==0;
  return nameLength>=3 && urlLength==nameLength-3 &&
         strcmp(file+urlLength,".gz")==0 && strncmp(url.c_str()+1,file,urlLength)==0;
}
bool etagMatches(const String& value,const char* etag) {
  // GET uses weak comparison; accept a validator list as well as a single tag.
  int start=0;
  while (start<int(value.length())) {
    int end=value.indexOf(',',start);
    if (end<0) end=value.length();
    String tag=value.substring(start,end); tag.trim();
    if (tag.startsWith("W/")) tag=tag.substring(2);
    if (tag=="*" || tag==etag) return true;
    start=end+1;
  }
  return false;
}
class CachedHandler:public AsyncWebHandler {
public:
  bool canHandle(AsyncWebServerRequest* request) override {
    if (request->method()!=HTTP_GET) return false;
    for (auto& asset:assets)
      if (matches(request->url(),asset.file) && current(asset)) {
        request->addInterestingHeader("If-None-Match");
        return true;
      }
    return false;
  }
  void handleRequest(AsyncWebServerRequest* request) override {
#if defined(HTTP_USER) && defined(HTTP_PASS)
    if (!request->authenticate(HTTP_USER,HTTP_PASS)) return request->requestAuthentication();
#endif
    for (auto& asset:assets) {
      if (!matches(request->url(),asset.file)) continue;
      auto data=current(asset);
      if (!data) continue;
      // Cached responses need no fopen/newlib FILE locks. Retain a smaller
      // reserve for TCP/HTTP bookkeeping while streaming uses internal RAM.
      const uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
      if (heap_caps_get_free_size(caps)<4096 || heap_caps_get_largest_free_block(caps)<1024) {
        auto* busy=request->beginResponse(503,"text/plain","Radio busy; retry shortly.");
        if (!busy) { request->send(503); return; }
        busy->addHeader("Retry-After","1"); busy->addHeader("Cache-Control","no-store");
        request->send(busy); return;
      }
      char etag[32];
      snprintf(etag,sizeof(etag),"\"%08lx-%lx\"",(unsigned long)data->fingerprint,(unsigned long)data->size);
      const bool unchanged=request->hasHeader("If-None-Match") && etagMatches(request->header("If-None-Match"),etag);
      AsyncWebServerResponse* response=unchanged ? request->beginResponse(304) :
          new(std::nothrow) CachedResponse(asset.type,std::move(data));
      if (!response) { request->send(503); return; }
      if (!unchanged && String(asset.file).endsWith(".gz")) response->addHeader("Content-Encoding","gzip");
      response->addHeader("ETag",etag);
      response->addHeader("Cache-Control","no-cache");
      request->send(response); return;
    }
    request->send(503,"text/plain","Web file changed; reload after upload.");
  }
};
}
void begin(AsyncWebServer& server) {
  static bool attempted=false;
  if (attempted) return;
  attempted=true;
  if (!psramFound()) return;
  auto* handler=new(std::nothrow) CachedHandler;
  if (!handler) return;
  for (auto& asset:assets) load(asset);
  server.addHandler(handler);
}
bool refresh(const char* filename) {
  if (!psramFound()) return true;
  for (auto& asset:assets)
    if (!strcmp(filename,asset.file)) return load(asset);
  return true;
}
unsigned count() {
  unsigned result=0;
  for (auto& asset:assets) if (current(asset)) ++result;
  return result;
}
}
