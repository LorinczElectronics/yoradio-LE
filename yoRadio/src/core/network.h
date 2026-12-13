#ifndef network_h
#define network_h
#include <WiFi.h>
#include <atomic>

enum n_Status_e { CONNECTED, SOFT_AP, FAILED, SDREADY, RECONNECTING };

class MyNetwork {
  public:
    volatile n_Status_e status;
    struct tm timeinfo;
    bool lostPlaying = false, beginReconnect = false;
    std::atomic<bool> searchTaskRunning{false};
    std::atomic<bool> searchTaskNeeded{false};
    uint32_t searchTaskRetryMs = 0;
  public:
    MyNetwork() {};
    void begin();
    void setWifiParams();
    bool wifiBegin(bool silent=false);
    void service();
  private:
    void raiseSoftAP();
    static void WiFiLostConnection(WiFiEvent_t event, WiFiEventInfo_t info);
    static void WiFiReconnected(WiFiEvent_t event, WiFiEventInfo_t info);
};

extern MyNetwork network;

extern __attribute__((weak)) void network_on_connect();

#endif
