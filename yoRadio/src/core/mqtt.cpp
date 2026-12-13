#include "options.h"
#ifdef MQTT_ROOT_TOPIC

#include "config.h"
#include "mqtt.h"
#include "WiFi.h"
#include "player.h"
#include "commandhandler.h"
#include <stdio.h>

AsyncMqttClient mqttClient;
TimerHandle_t mqttReconnectTimer;
char topic[100], status[BUFLEN*2];
static size_t mqttRxNext = 0, mqttRxTotal = 0;

void connectToMqtt() {
  mqttClient.connect();
}

void mqttInit() {
  mqttReconnectTimer = xTimerCreate("mqttTimer", pdMS_TO_TICKS(2000), pdFALSE, (void*)0, reinterpret_cast<TimerCallbackFunction_t>(connectToMqtt));
  mqttClient.onConnect(onMqttConnect);
  mqttClient.onDisconnect(onMqttDisconnect);
  mqttClient.onMessage(onMqttMessage);
  if(strlen(MQTT_USER)>0) mqttClient.setCredentials(MQTT_USER, MQTT_PASS);
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  connectToMqtt();
}

void zeroBuffer(){ memset(topic, 0, sizeof(topic)); memset(status, 0, sizeof(status)); }

static bool setTopic(const char *suffix) {
  int len = snprintf(topic, sizeof(topic), "%s%s", MQTT_ROOT_TOPIC, suffix);
  return len >= 0 && static_cast<size_t>(len) < sizeof(topic);
}

void onMqttConnect(bool sessionPresent) {
  zeroBuffer();
  if (!setTopic("command")) return;
  mqttClient.subscribe(topic, 2);
  mqttPublishStatus();
  mqttPublishVolume();
  mqttPublishPlaylist();
}

void mqttPublishStatus() {
  if(mqttClient.connected()){
    zeroBuffer();
    if (!setTopic("status")) return;
    char name[BUFLEN/2];
    char title[BUFLEN/2];
    config.escapeQuotes(config.station.name, name, sizeof(name)-10);
    config.escapeQuotes(config.station.title, title, sizeof(title)-10);
    int len = snprintf(status, sizeof(status), "{\"status\": %d, \"station\": %d, \"name\": \"%s\", \"title\": \"%s\", \"on\": %d}",
                       player.status()==PLAYING?1:0, config.lastStation(), name, title, config.store.dspon);
    if (len < 0 || static_cast<size_t>(len) >= sizeof(status)) return;
    mqttClient.publish(topic, 0, true, status);
  }
}

void mqttPublishPlaylist() {
  if(mqttClient.connected()){
    zeroBuffer();
    if (!setTopic("playlist")) return;
    int len = snprintf(status, sizeof(status), "http://%s%s", config.ipToStr(WiFi.localIP()), PLAYLIST_PATH);
    if (len < 0 || static_cast<size_t>(len) >= sizeof(status)) return;
    mqttClient.publish(topic, 0, true, status);
  }
}

void mqttPublishVolume(){
  if(mqttClient.connected()){
    zeroBuffer();
    if (!setTopic("volume")) return;
    char vol[5];
    snprintf(vol, sizeof(vol), "%u", static_cast<unsigned>(config.store.volume));
    mqttClient.publish(topic, 0, true, vol);
  }
}

void onMqttDisconnect(AsyncMqttClientDisconnectReason reason) {
  if (WiFi.isConnected()) {
    xTimerStart(mqttReconnectTimer, 0);
  }
}

void onMqttMessage(char* topic, char* payload, AsyncMqttClientMessageProperties properties, size_t len, size_t index, size_t total) {
  if (!payload || !total || total >= sizeof(player.burl) || index > total || len > total - index) {
    mqttRxNext = mqttRxTotal = 0;
    return;
  }
  if (index == 0) {
    mqttRxNext = 0;
    mqttRxTotal = total;
  }
  if (total != mqttRxTotal || index != mqttRxNext) {
    mqttRxNext = mqttRxTotal = 0;
    return;
  }
  memcpy(player.burl + index, payload, len);
  mqttRxNext += len;
  if (mqttRxNext < mqttRxTotal) return;
  if (mqttRxNext != mqttRxTotal) {
    mqttRxNext = mqttRxTotal = 0;
    return;
  }

  size_t messageLength = mqttRxTotal;
  mqttRxNext = mqttRxTotal = 0;
  player.burl[messageLength] = '\0';
  if (messageLength < 20) {
    if(cmd.exec(player.burl, "")) return;
    if (strcmp(player.burl, "turnoff") == 0) {
      uint8_t sst = config.store.smartstart;
      config.setDspOn(0);
      player.sendCommand({PR_STOP, 0});
      delay(100);
      config.saveValue(&config.store.smartstart, sst);
      return;
    }
    if (strcmp(player.burl, "turnon") == 0) {
      config.setDspOn(1);
      if (config.store.smartstart == 1) player.sendCommand({PR_PLAY, config.lastStation()});
      return;
    }
    int volume;
    if (sscanf(player.burl, "vol %d", &volume) == 1) {
      if (volume < 0) volume = 0;
      if (volume > 254) volume = 254;
      player.setVol(volume);
      return;
    }
    int sb;
    if (sscanf(player.burl, "play %d", &sb) == 1) {
      if (sb < 1) sb = 1;
      uint16_t cs = config.playlistLength();
      if (sb >= cs) sb = cs;
      player.sendCommand({PR_PLAY, (uint16_t)sb});
      return;
    }
    return;
  }
  player.sendCommand({PR_BURL, 0});
}

#endif // #ifdef MQTT_ROOT_TOPIC
