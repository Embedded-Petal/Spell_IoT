#ifndef IOTCLOUD_HPP
#define IOTCLOUD_HPP

// #include "WiFiType.h"
#include "iotCloud.h"

#if defined(SPELL_IOT_BOARD_ESP32)
// FreeRTOS task is used instead of esp_timer
#elif defined(SPELL_IOT_BOARD_ESP8266)
#include <Schedule.h>
#include <Ticker.h>

#endif

#ifdef UPDATE_SKYLINK
#if defined(SPELL_IOT_BOARD_ESP32)
#include <Preferences.h>
#include <Update.h>

#elif defined(SPELL_IOT_BOARD_ESP8266)
#include <Updater.h>
#endif
#endif

inline String WS_HOST = "api.spelliot.com";
inline uint16_t WS_PORT = 443;
inline String WS_PATH = "/ws-mobile";
inline int status_connected = 0;

inline Spell_IoT Spell_iot;
#if defined(SPELL_IOT_BOARD_ESP32)
inline TaskHandle_t autoRunTaskHandle;
inline SemaphoreHandle_t wsMutex = NULL;
#elif defined(SPELL_IOT_BOARD_ESP8266)
inline Ticker autoRunTimer;
#endif

#ifdef UPDATE_SKYLINK
#if defined(SPELL_IOT_BOARD_ESP32)
inline Preferences preferences;
#endif
#endif

// static Spell_IoT *instancePtr;
inline Spell_IoT *instancePtr = nullptr;

inline volatile unsigned long lastStatusSend = 0;
inline volatile int getIntDocker;
inline String airValues = "";
inline bool _started = false;

#if defined(UPDATE_SKYLINK) && defined(SPELL_IOT_BOARD_ESP32)
inline void updateTask(void *pvParameters) {
  String *urlPtr = (String *)pvParameters;
  String url = *urlPtr;
  delete urlPtr;

  if (instancePtr != nullptr) {
    instancePtr->updates(url);
  }
  vTaskDelete(NULL);
}
#endif

#if defined(SPELL_IOT_BOARD_ESP32)
inline void autoRunTask(void *parameter) {
  while (true) {
    if (instancePtr != nullptr) {
      instancePtr->autoRun();
    }
    vTaskDelay(pdMS_TO_TICKS(10)); // 10ms interval for responsive WS/ping handling
  }
}
#elif defined(SPELL_IOT_BOARD_ESP8266)
inline void autoRunCallback() {
  schedule_function([]() {
    if (instancePtr != nullptr) {
      instancePtr->autoRun();
    }
  });
}
#endif

inline void Spell_IoT::begin(String token) {
  begin("", "", token);
}

inline void Spell_IoT::begin(String ssid, String password, String token) {
#ifdef UPDATE_SKYLINK
  ws.dockerBegin("cloud");
  getIntDocker = ws.dockerReadInt("update", 0);
  ws.dockerEnd();
#endif

  instancePtr = this;

  this->ssid = ssid;
  this->password = password;
  this->deviceToken = token;

  for (int i = 0; i < 500; i++) {
    _lastRGB[i] = {0, 0, 0};
  }

#if defined(SPELL_IOT_BOARD_ESP32)
  // Disable WiFi modem sleep so WebSocket packets & heartbeats are not delayed/dropped
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
#elif defined(SPELL_IOT_BOARD_ESP8266)
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setAutoReconnect(true);
#endif

  if (this->ssid.length() > 0 && !isEthReady()) {
    connectWiFi();
  } else if (isNetworkReady()) {
    connectWS();
  }

#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex == NULL) {
    wsMutex = xSemaphoreCreateRecursiveMutex();
  }
  if (autoRunTaskHandle == NULL) {
    xTaskCreatePinnedToCore(autoRunTask, "AutoRunTask", 8192, NULL, 1,
                            &autoRunTaskHandle,
                            1 // Run on core 1
    );
  }
#elif defined(SPELL_IOT_BOARD_ESP8266)
  static bool timerAttached = false;
  if (!timerAttached) {
    autoRunTimer.attach_ms(20, autoRunCallback);
    timerAttached = true;
  }
#endif
  _started = true;
}

inline bool Spell_IoT::isEthReady() {
#if defined(ETH_H) || defined(_ETH_H_)
  if (ETH.linkUp() && ETH.localIP() != IPAddress(0, 0, 0, 0)) {
    return true;
  }
#endif
#if defined(UIPETHERNET_H) || defined(_ETHERNET_H_) || defined(ETHERNET_H) || defined(SPELLIOT_ETHERNET) || defined(_ETHERNETENC_H_) || defined(ethernet_h_) || defined(ETHERNETENC_H)
  if (Ethernet.linkStatus() == LinkON && Ethernet.localIP() != IPAddress(0, 0, 0, 0)) {
    return true;
  }
#endif
  return false;
}

inline bool Spell_IoT::isWifiReady() {
  return (WiFi.status() == WL_CONNECTED);
}

inline bool Spell_IoT::isNetworkReady() {
  return isEthReady() || isWifiReady();
}

inline void Spell_IoT::connectWiFi() {
  static unsigned long lastWifiTry = 0;
  static bool wasConnected = false;

  if (!isNetworkReady()) {
    if (wasConnected) {
      Serial.println("Network Disconnected!");
      wasConnected = false;
      status_connected = 0;
#if defined(SPELL_IOT_BOARD_ESP32)
      if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
      ws.disconnect();
#if defined(SPELL_IOT_BOARD_ESP32)
      if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
    }
    if (ssid.length() == 0) {
      return;
    }
    if (millis() - lastWifiTry > 15000 ||
        lastWifiTry == 0) { // Try to connect every 15 seconds without blocking
      Serial.println("Connecting to WiFi...");
      if (lastWifiTry == 0) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid.c_str(), password.c_str());
      } else {
        WiFi.reconnect();
      }
      lastWifiTry = millis();
    }
  } else {
    if (!wasConnected) {
      if (isEthReady()) {
        Serial.println("Ethernet Connected..");
      } else {
        Serial.println("WiFi Connected..");
      }
      wasConnected = true;
    }
    connectWS();
  }
}

inline void Spell_IoT::connectWS() {
  static bool wsInitialized = false;
  if (wsInitialized)
    return;
  wsInitialized = true;

  Serial.println("WS BEGIN...");
  ws.beginSSL(WS_HOST.c_str(), WS_PORT, WS_PATH.c_str());
  ws.setReconnectInterval(5000);
  // Heartbeat (important for cloud): ping every 15s, 10s pong timeout, 3 retries
  ws.enableHeartbeat(15000, 10000, 3);
  // STOMP event handler
  ws.onEvent(Spell_IoT::wsEvent);
  Serial.println("Call WS Event");
}

inline void Spell_IoT::registerPin(String pin, PinCallback cb) {
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  callbacks[pin] = cb;
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
}

inline void Spell_IoT::autoRun() {
  connectWiFi(); // Always call this so it can print 'WiFi Connected..' once
                 // connected
  // ws.loop(); // Commented out to prevent blocking when WiFi is disconnected

  if (ws.isConnected() && isNetworkReady()) {
    if (millis() - lastStatusSend >= 10000) { // 10 seconds
      writeAck("status", "Online");
#ifdef UPDATE_SKYLINK
      if (getIntDocker == 1) {
        ws.dockerBegin("cloud");
        String getStringDocker = ws.dockerReadString("airStatus", "");
        for (int i = 0; i < 2; i++) {
          writeAck("airStatus", getStringDocker);
          delay(500);
        }
        ws.dockerSaveInt("update", 0);
        ws.dockerEnd();
        getIntDocker = 0;
      }
#endif
      lastStatusSend = millis();
    }
  }

  if (isNetworkReady()) {
#if defined(SPELL_IOT_BOARD_ESP32)
    if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
    ws.loop();
#if defined(SPELL_IOT_BOARD_ESP32)
    if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
  }
  yield(); // or delay(0)
}

inline void Spell_IoT::loop() {
  // if (WiFi.status() != WL_CONNECTED)
  //   connectWiFi();
}
/**************** DISPATCH ****************/

inline void Spell_IoT::dispatchPin(String pin, String value) {
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  lastValues[pin] = value;

  if (isHexColor(value)) {
    int idx = pinIndex(pin);
    if (idx >= 0 && idx < 500) {
      String val = value;
      if (val.startsWith("#"))
        val.remove(0, 1);

      _lastRGB[idx].r = hexByte(val.substring(0, 2));
      _lastRGB[idx].g = hexByte(val.substring(2, 4));
      _lastRGB[idx].b = hexByte(val.substring(4, 6));
    }
  }

  PinCallback cb = nullptr;
  if (callbacks.count(pin))
    cb = callbacks[pin];
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif

  if (cb)
    cb(value);
}

/**************** READ ****************/

inline String Spell_IoT::read(String pin) {
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  String val = lastValues[pin];
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
  return val;
}

inline int Spell_IoT::readInt(String pin) { return read(pin).toInt(); }

inline bool Spell_IoT::readBool(String pin) { return read(pin) == "1"; }

inline Spell_IoT::RGB Spell_IoT::readRGB(String pin) {
  int idx = pinIndex(pin);
  if (idx < 0 || idx >= 500)
    return {0, 0, 0};
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  RGB rgb = _lastRGB[idx];
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
  return rgb;
}

#ifdef UPDATE_SKYLINK
inline void Spell_IoT::storeMemoryString(String keyss, String values) {
  ws.dockerBegin("cloud");
  ws.dockerSaveString(keyss.c_str(), values.c_str());
  ws.dockerEnd();
}
inline void Spell_IoT::storeMemoryInt(String keyss, int values) {
  ws.dockerBegin("cloud");
  ws.dockerSaveInt(keyss.c_str(), values);
  ws.dockerEnd();
}
#endif
/**************** WRITE (Unified) *************/

inline String Spell_IoT::urlEncode(const String &value) {
  String encoded = "";
  unsigned char c;
  char bufHex[4];
  for (unsigned int i = 0; i < value.length(); i++) {
    c = (unsigned char)value.charAt(i);
    if (isalnum(c)) {
      encoded += (char)c;
    } else if (c == ' ') {
      encoded += "%20";
    } else {
      sprintf(bufHex, "%%%02X", c);
      encoded += bufHex;
    }
  }
  return encoded;
}

inline bool Spell_IoT::writeAck(String pin, String value) {
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  if (!ws.isConnected()) {
#if defined(SPELL_IOT_BOARD_ESP32)
    if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
    return false;
  }
  String fm = SKYLINK_FIRMWARE_VERSION;
  String encodedValue = urlEncode(value);
  String msg = "SEND\n"
               "destination:/app/device/" +
               this->deviceToken + "\n\n" + pin + "=" + encodedValue +
               "&version=" + fm + '\0';

  // Serial.println("Data Sent -> Pin: " + pin + " | Value: " + value);
  ws.sendTXT(msg);
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
  return true;
}

inline bool Spell_IoT::writeInternal(String pin, String value) {
  return writeAck(pin, value);
}

inline bool Spell_IoT::Status() { return (status_connected == 1) && ws.isConnected(); }
/**************** HELPERS ****************/

inline int Spell_IoT::pinIndex(String pin) {
  pin.replace("V", "");
  return pin.toInt();
}

inline bool Spell_IoT::isHexColor(String v) {
  if (v.startsWith("#"))
    v = v.substring(1);
  if (v.length() != 6)
    return false;
  for (int i = 0; i < 6; i++)
    if (!isxdigit(v[i]))
      return false;
  return true;
}

inline uint8_t Spell_IoT::hexByte(String h) {
  return strtol(h.c_str(), NULL, 16);
}

/*********Check For Updates********** */
#ifdef UPDATE_SKYLINK
inline void Spell_IoT::updates(String url) {
  HTTPClient http;
  http.begin(url);           // Specify the URL
  int httpCode = http.GET(); // Make the request

  if (httpCode == HTTP_CODE_OK) { // Check for the returning code
    int contentLength = http.getSize();
    bool canBegin = (contentLength > 0) && Update.begin(contentLength);
    if (canBegin) {
      Serial.println("Begin SpellIoT Air update...");

      WiFiClient *client = http.getStreamPtr();
      size_t written = Update.writeStream(*client);

      if (written == (size_t)contentLength) {
        Serial.println("Written : " + String(written) + " successfully");
      } else {
        Serial.println("Written only : " + String(written) + "/" +
                       String(contentLength));
      }

      if (Update.end()) {
        Serial.println("SpellIoT Air Update done!");
        if (Update.isFinished()) {
          Serial.println("Update successfully completed. Rebooting.");
          airValues = "Success";
          storeMemoryString("airStatus", airValues);
          storeMemoryInt("update", 1);
          delay(1000);
          ESP.restart();
        } else {
          airValues = "Update not finished? Something went wrong!";
          writeAck("airStatus", airValues);

          Serial.println("Update not finished? Something went wrong!");
          delay(1000);
        }
      } else {
        airValues = "Error Occurred. Error #: " + String(Update.getError());
        writeAck("airStatus", airValues);
        Serial.println("Error Occurred. Error #: " + String(Update.getError()));
        delay(1000);
      }
    } else {
      airValues = "Not enough space to begin SpellIoT Air Update";
      writeAck("airStatus", airValues);
      Serial.println("Not enough space to begin SpellIoT Air Update");
      delay(1000);
    }
  } else {
    airValues = "Firmware not found on server, Error: " + String(httpCode);
    writeAck("airStatus", airValues);
    Serial.println("Firmware not found on server, Error: " + String(httpCode));
    delay(1000);
  }

  http.end(); // Close connection
}
#endif
/**************** STOMP WS ****************/

inline void Spell_IoT::sendSTOMP(String f) {
  f += "\n\n";
  f += '\0';
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreTakeRecursive(wsMutex, portMAX_DELAY);
#endif
  ws.sendTXT(f);
#if defined(SPELL_IOT_BOARD_ESP32)
  if (wsMutex != NULL) xSemaphoreGiveRecursive(wsMutex);
#endif
}

inline void Spell_IoT::wsEvent(WStype_t type, uint8_t *payload, size_t length) {
  String msg = "";
  if (payload != nullptr && length > 0) {
    msg.reserve(length);
    for (size_t i = 0; i < length; i++) {
      msg += (char)payload[i];
    }
  }
  switch (type) {
  case WStype_DISCONNECTED:
    Serial.println("WS Disconnected!");
    status_connected = 0;
    break;
  case WStype_ERROR:
    if (msg.length() > 0) {
      Serial.printf("WS Error: %s\n", msg.c_str());
    } else {
      Serial.println("WS Error!");
    }
    status_connected = 0;
    break;
  case WStype_CONNECTED: {
    Serial.println("Spell-IoT Cloud CONNECTED");
    if (instancePtr != nullptr) {
      instancePtr->sendSTOMP("CONNECT\n"
                             "accept-version:1.2\n"
                             "host:api.spelliot.com\n"
                             "heart-beat:0,0"); // Disable STOMP heartbeats to
                                                // prevent inactivity drops
    }
    status_connected = 1;
    break;
  }

  case WStype_TEXT: {
    if (instancePtr == nullptr) {
      break;
    }
    // CONNECTED frame
    if (msg.startsWith("CONNECTED")) {
      instancePtr->sendSTOMP("SUBSCRIBE\n"
                             "id:sub-0\n"
                             "ack:auto\n"
                             "destination:/topic/device/" +
                             instancePtr->deviceToken);
      break;
    }

    // MESSAGE frame
    if (msg.startsWith("MESSAGE")) {
      int idx = msg.indexOf("\n\n");
      if (idx > 0) {
        String body = msg.substring(idx + 2);
        size_t capacity = body.length() * 1.2 + 256;
#if ARDUINOJSON_VERSION_MAJOR >= 7
        JsonDocument doc;
#else
        DynamicJsonDocument doc(capacity);
#endif
        if (deserializeJson(doc, body) == DeserializationError::Ok) {
          String pin = doc["pin"].as<String>();
          String val = doc["value"].as<String>();
          val.trim();
          pin.trim();
          pin.toUpperCase();

          // Serial.println("Data Received <- Pin: " + pin + " | Value: " + val);

          if (pin == "AIR") {
#ifdef UPDATE_SKYLINK
            Serial.println("SpellIoT Air Update!");
#if defined(SPELL_IOT_BOARD_ESP32)
            String *urlPtr = new String(val);
            xTaskCreate(updateTask, "ota_task", 8192, (void *)urlPtr, 1, NULL);
#elif defined(SPELL_IOT_BOARD_ESP8266)
            String url = val;
            schedule_function([url]() {
              if (instancePtr != nullptr) {
                instancePtr->updates(url);
              }
            });
#endif
#else
            Serial.println("SpellIoT Air Update Disabled");
#endif
          } else {
            instancePtr->dispatchPin(pin, val);
          }
        }
      }
    }
    break;
  }
  }
}

#endif