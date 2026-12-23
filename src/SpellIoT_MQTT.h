#ifndef SPELLIOT_MQTT_H
#define SPELLIOT_MQTT_H

#ifdef SPELLIOT_MQTT

#if defined(UIPETHERNET_H) || defined(_ETHERNET_H_) || defined(ETHERNET_H) || defined(SPELLIOT_ETHERNET) || defined(_ETHERNETENC_H_) || defined(ethernet_h_) || defined(ETHERNETENC_H)
#define SPELLIOT_HAS_ETHERNET 1
#include <ESP_SSLClient.h>
#include <Dns.h>
#endif

#if defined(ESP8266)
#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>
#include <Schedule.h>
#include <Ticker.h>
#include <WiFiClientSecure.h>
#elif defined(ESP32)
#include <WiFi.h>
#include <WiFiClientSecure.h>
#endif

#include <PubSubClient.h>
#include <functional>
#include <map>

typedef std::function<void(String)> PinCallback;

class Spell_IoT; // Forward declaration
inline Spell_IoT *instancePtr = nullptr;

#if defined(ESP32)
inline TaskHandle_t autoRunTaskHandle = NULL;
inline SemaphoreHandle_t mqttMutex = NULL;
#elif defined(ESP8266)
inline Ticker autoRunTimer;
#endif

class Spell_IoT {
private:
#if defined(SPELLIOT_HAS_ETHERNET)
  EthernetClient ethClient;
  ESP_SSLClient sslClient;
#endif

#if defined(ESP32) || defined(ESP8266)
  WiFiClientSecure espClient;
#endif

  PubSubClient *mqttClient;
  String ssid;
  String password;
  String deviceToken;
  bool isEthernet = false;
  bool wifiConnectedAnnounced = false;

  enum SpellNetType { NET_TYPE_NONE, NET_TYPE_ETH, NET_TYPE_WIFI };
  SpellNetType activeNet = NET_TYPE_NONE;

  unsigned long lastUplinkTime;
  unsigned long lastWifiTry;
  unsigned long lastMqttTry;

  String mqtt_server = "mqtt.spelliot.com";
  const int mqtt_port = 8883;
  const char *mqtt_username = "device";

  String uplinkTopic;
  String downlinkTopic;
  String mqttClientId;

  std::map<String, PinCallback> callbacks;

  bool isEthReady() {
#if defined(SPELLIOT_HAS_ETHERNET)
    return (Ethernet.linkStatus() == LinkON && Ethernet.localIP() != IPAddress(0, 0, 0, 0));
#else
    return false;
#endif
  }

  bool isWifiReady() {
#if defined(ESP32) || defined(ESP8266)
    return (WiFi.status() == WL_CONNECTED);
#else
    return false;
#endif
  }

  SpellNetType getAvailableNetwork() {
    if (isEthReady()) {
      return NET_TYPE_ETH;
    }
    if (isWifiReady()) {
      return NET_TYPE_WIFI;
    }
    return NET_TYPE_NONE;
  }

  void applyActiveClient() {
    if (activeNet == NET_TYPE_ETH) {
#if defined(SPELLIOT_HAS_ETHERNET)
      sslClient.setClient(&ethClient);
      sslClient.setInsecure();
      mqttClient->setClient(sslClient);
      isEthernet = true;
      Serial.println("[Spell_IoT] Active Transport: ETHERNET");
#endif
    } else if (activeNet == NET_TYPE_WIFI) {
#if defined(ESP32) || defined(ESP8266)
      espClient.setInsecure();
#if defined(ESP8266)
      espClient.setBufferSizes(2048, 512);
#endif
      mqttClient->setClient(espClient);
      isEthernet = false;
      Serial.println("[Spell_IoT] Active Transport: WIFI");
#endif
    }
  }

  void connectWiFiNonBlocking() {
#if defined(ESP32) || defined(ESP8266)
    if (WiFi.status() != WL_CONNECTED) {
      wifiConnectedAnnounced = false;
      if (millis() - lastWifiTry > 15000 || lastWifiTry == 0) {
        if (lastWifiTry != 0) {
          Serial.println("[WiFi] Reconnecting to WiFi...");
          WiFi.reconnect();
        } else {
          WiFi.mode(WIFI_STA);
          WiFi.begin(ssid.c_str(), password.c_str());
        }
        lastWifiTry = millis();
      }
    } else {
      if (!wifiConnectedAnnounced) {
        Serial.println("[WiFi] Connected!");
        Serial.print("[WiFi] IP address: ");
        Serial.println(WiFi.localIP());
        wifiConnectedAnnounced = true;
      }
    }
#endif
  }

  void reconnectMQTTNonBlocking() {
    SpellNetType currentAvailable = getAvailableNetwork();
    if (currentAvailable == NET_TYPE_NONE) {
      return;
    }

    if (currentAvailable != activeNet) {
      activeNet = currentAvailable;
#if defined(ESP32)
      if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
      if (mqttClient->connected()) {
        mqttClient->disconnect();
      }
      applyActiveClient();
#if defined(ESP32)
      if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
    }

    if (!mqttClient->connected()) {
      if (millis() - lastMqttTry > 5000 || lastMqttTry == 0) {
        lastMqttTry = millis();

        Serial.print("Attempting MQTT connection with ClientID: ");
        Serial.println(mqttClientId);
        Serial.print("Using Transport: ");
        Serial.println(activeNet == NET_TYPE_ETH ? "ETHERNET" : "WIFI");

        // 1. DNS Resolution check (Diagnostic)
        Serial.print("[Step 1] Checking DNS for ");
        Serial.print(mqtt_server);
        Serial.print(" ... ");
        IPAddress serverIP;
        bool dnsOk = false;

        if (activeNet == NET_TYPE_ETH) {
#if defined(SPELLIOT_HAS_ETHERNET)
          DNSClient dns;
          dns.begin(Ethernet.dnsServerIP());
          dnsOk = (dns.getHostByName(mqtt_server.c_str(), serverIP) == 1);
#endif
        } else {
#if defined(ESP32) || defined(ESP8266)
          dnsOk = WiFi.hostByName(mqtt_server.c_str(), serverIP);
#endif
        }

        if (dnsOk) {
          Serial.print("SUCCESS! IP: ");
          Serial.println(serverIP);
        } else {
          Serial.println("WARNING! DNS lookup failed, attempting connection anyway...");
        }

        // Always set hostname to ensure TLS SNI (Server Name Indication) works properly
        mqttClient->setServer(mqtt_server.c_str(), mqtt_port);

        // 2. Connect to MQTT Broker directly
        Serial.print("[Step 2] Connecting to MQTT Broker ... ");
#if defined(ESP32)
        if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
        bool connected = mqttClient->connect(mqttClientId.c_str(), mqtt_username,
                                             deviceToken.c_str());
        if (connected) {
          Serial.println("CONNECTED!");

          if (mqttClient->subscribe(downlinkTopic.c_str())) {
            Serial.print("Subscribed to: ");
            Serial.println(downlinkTopic);
          } else {
            Serial.println("MQTT subscription failed");
          }
        } else {
          Serial.print("FAILED! rc=");
          Serial.println(mqttClient->state());
        }
#if defined(ESP32)
        if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
      }
    }
  }

  // Static callback function that PubSubClient can call
  static void mqttCallbackFunc(char *topic, byte *payload,
                               unsigned int length) {
    if (instancePtr != nullptr) {
      instancePtr->handleMqttMessage(topic, payload, length);
    }
  }

  // Internal handler for MQTT messages
  void handleMqttMessage(char *topic, byte *payload, unsigned int length) {
    String receivedData;
    for (unsigned int i = 0; i < length; i++) {
      receivedData += (char)payload[i];
    }
    receivedData.trim();

    // Expected format: V2=1
    int separatorPosition = receivedData.indexOf('=');
    if (separatorPosition != -1) {
      String virtualPin = receivedData.substring(0, separatorPosition);
      String value = receivedData.substring(separatorPosition + 1);
      virtualPin.trim();
      value.trim();

      // Execute callback if registered
      if (callbacks.count(virtualPin)) {
        callbacks[virtualPin](value);
      }
    }
  }

public:
  Spell_IoT() {
    activeNet = NET_TYPE_NONE;
#if defined(SPELLIOT_HAS_ETHERNET)
    sslClient.setClient(&ethClient);
    sslClient.setInsecure();
    mqttClient = new PubSubClient(sslClient);
    isEthernet = true;
#elif defined(ESP32) || defined(ESP8266)
    espClient.setInsecure();
#if defined(ESP8266)
    espClient.setBufferSizes(2048, 512);
#endif
    mqttClient = new PubSubClient(espClient);
    isEthernet = false;
#else
    mqttClient = new PubSubClient();
#endif
    mqttClient->setBufferSize(512);
    lastUplinkTime = 0;
    lastWifiTry = 0;
    lastMqttTry = 0;
  }

  // Internal common initialization
  void initSpell(String _token, String _client_id, String _mqtt_host) {
    instancePtr = this;
    this->deviceToken = _token;
    this->mqtt_server = _mqtt_host;

#if defined(ESP32)
    if (mqttMutex == NULL) {
      mqttMutex = xSemaphoreCreateRecursiveMutex();
    }
#endif

    if (_client_id.length() > 0) {
      this->mqttClientId = _client_id;
    } else {
      // Unique per-device ClientID to prevent broker kicking duplicate clients
#if defined(ESP32)
      uint64_t chipId = ESP.getEfuseMac();
      this->mqttClientId = "SKR" + String((uint32_t)(chipId >> 32), HEX) + String((uint32_t)chipId, HEX);
#elif defined(ESP8266)
      this->mqttClientId = "SKR" + String(ESP.getChipId(), HEX) + String(random(1000, 9999));
#else
      const char chars[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
      const size_t charCount = sizeof(chars) - 1;
      String randomStr = "";
      int len = random(6, 9);
      for (int i = 0; i < len; i++) {
        randomStr += chars[random(0, charCount)];
      }
      this->mqttClientId = "SKR" + randomStr;
#endif
      this->mqttClientId.toUpperCase();
    }

    uplinkTopic = "device/" + deviceToken + "/uplink";
    downlinkTopic = "device/" + deviceToken + "/downlink";

#if defined(ESP32)
    // Keep WiFi radio fully awake so downlink messages are received instantly
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
#elif defined(ESP8266)
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    WiFi.setAutoReconnect(true);
#endif

    mqttClient->setBufferSize(512);
    mqttClient->setKeepAlive(30);
    mqttClient->setSocketTimeout(10);
    mqttClient->setServer(mqtt_server.c_str(), mqtt_port);
    mqttClient->setCallback(mqttCallbackFunc);

    // Start the background task (Non-blocking)
#if defined(ESP32)
    if (autoRunTaskHandle == NULL) {
      BaseType_t res = xTaskCreatePinnedToCore(
          [](void *parameter) {
            while (true) {
              if (instancePtr != nullptr) {
                instancePtr->autoRun();
              }
              vTaskDelay(pdMS_TO_TICKS(10));
            }
          },
          "AutoRunTask", 16384, NULL, 1, &autoRunTaskHandle, 1);
      // WiFiManager uses more RAM, if 16KB is not available, run on 10KB
      if (res != pdPASS) {
        xTaskCreatePinnedToCore(
            [](void *parameter) {
              while (true) {
                if (instancePtr != nullptr) {
                  instancePtr->autoRun();
                }
                vTaskDelay(pdMS_TO_TICKS(10));
              }
            },
            "AutoRunTask", 10240, NULL, 1, &autoRunTaskHandle, 1);
      }
    }
#elif defined(ESP8266)
    static bool timerAttached = false;
    if (!timerAttached) {
      autoRunTimer.attach_ms(20, []() {
        schedule_function([]() {
          if (instancePtr != nullptr) {
            instancePtr->autoRun();
          }
        });
      });
      timerAttached = true;
    }
#endif
  }

  // 1. Token-only begin (1 or 2 arguments: token and optional client_id)
  // Used for Ethernet mode, or when WiFi is already connected manually
  void begin(String _token, String _client_id = "") {
    initSpell(_token, _client_id, "mqtt.spelliot.com");
    activeNet = getAvailableNetwork();
    if (activeNet != NET_TYPE_NONE) {
      applyActiveClient();
    }
    // Wait up to 10 seconds for MQTT to connect
    unsigned long startMqttWait = millis();
    while (!mqttClient->connected() && (millis() - startMqttWait < 10000)) {
      delay(100);
    }
  }

  // 2. Begin with WiFi Credentials (3, 4, or 5 arguments)
  void begin(String _ssid, String _password, String _token,
             String _client_id = "", String _mqtt_host = "mqtt.spelliot.com") {
    this->ssid = _ssid;
    this->password = _password;

#if defined(ESP32) || defined(ESP8266)
    // If Ethernet is not available and SSID is provided, connect WiFi
    if (!isEthReady() && this->ssid.length() > 0) {
      Serial.println();
      Serial.print("Connecting to WiFi: ");
      Serial.println(this->ssid);
      WiFi.mode(WIFI_STA);
      WiFi.begin(this->ssid.c_str(), this->password.c_str());

      unsigned long startAttemptTime = millis();
      // Wait up to 20 seconds for WiFi connection
      while (WiFi.status() != WL_CONNECTED && (millis() - startAttemptTime < 20000)) {
        delay(500);
        Serial.print(".");
      }
      Serial.println();

      if (WiFi.status() == WL_CONNECTED) {
        wifiConnectedAnnounced = true;
        lastWifiTry = millis();
        Serial.println("WiFi Connected Successfully!");
        Serial.print("IP Address: ");
        Serial.println(WiFi.localIP());
      } else {
        Serial.println("WiFi Connection Failed or Timed Out! Will retry in background...");
      }
    }
#endif

    initSpell(_token, _client_id, _mqtt_host);
    activeNet = getAvailableNetwork();
    if (activeNet != NET_TYPE_NONE) {
      applyActiveClient();
    }

    // Wait up to 10 seconds for MQTT to connect
    unsigned long startMqttWait = millis();
    while (!mqttClient->connected() && (millis() - startMqttWait < 10000)) {
      delay(100);
    }
  }

  void autoRun() {
    // If WiFi credentials were provided and Ethernet is NOT active, try connecting WiFi
    if (ssid.length() > 0 && !isEthReady()) {
      connectWiFiNonBlocking();
    }

    SpellNetType currentAvailable = getAvailableNetwork();

    if (currentAvailable != activeNet) {
      activeNet = currentAvailable;
#if defined(ESP32)
      if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
      if (mqttClient->connected()) {
        mqttClient->disconnect();
      }
      if (activeNet != NET_TYPE_NONE) {
        applyActiveClient();
      }
#if defined(ESP32)
      if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
    }

    if (activeNet != NET_TYPE_NONE) {
      if (!mqttClient->connected()) {
        reconnectMQTTNonBlocking();
      } else {
#if defined(ESP32)
        if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
        mqttClient->loop();

        // Every 10 seconds, publish uplink status
        unsigned long currentMillis = millis();
        if (currentMillis - lastUplinkTime >= 10000) {
          lastUplinkTime = currentMillis;
          String payload = "status=online";
          if (mqttClient->publish(uplinkTopic.c_str(), payload.c_str())) {
            Serial.println("Uplink Sent -> status=online");
          }
        }
#if defined(ESP32)
        if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
      }
    }
    yield();
  }

  // Dummy function for backward compatibility
  void loop() {
    // Background task handles the logic
  }

  // Register a callback for a virtual pin
  void registerPin(String pin, PinCallback cb) {
#if defined(ESP32)
    if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
    callbacks[pin] = cb;
#if defined(ESP32)
    if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
  }

  // Write a string value to a virtual pin
  bool write(String virtualPin, String value) {
#if defined(ESP32)
    if (mqttMutex != NULL) xSemaphoreTakeRecursive(mqttMutex, portMAX_DELAY);
#endif
    if (!mqttClient || !mqttClient->connected()) {
      Serial.println("Write Failed: MQTT not connected");
#if defined(ESP32)
      if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
      return false;
    }
    String payload = virtualPin + "=" + value;
    bool success = mqttClient->publish(uplinkTopic.c_str(), payload.c_str());
    if (success) {
      Serial.println("Uplink Sent -> " + payload);
    } else {
      Serial.println("Uplink Failed -> " + payload);
    }
#if defined(ESP32)
    if (mqttMutex != NULL) xSemaphoreGiveRecursive(mqttMutex);
#endif
    return success;
  }

  // Write any type to a virtual pin
  template <typename T> bool write(String pin, T value) {
    return write(pin, String(value));
  }
};

inline Spell_IoT Spell_iot;

#endif // SPELLIOT_MQTT

#endif // SPELLIOT_MQTT_H
