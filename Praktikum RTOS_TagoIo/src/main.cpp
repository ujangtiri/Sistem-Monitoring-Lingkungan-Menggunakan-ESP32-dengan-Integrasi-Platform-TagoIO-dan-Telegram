// src/main.cpp
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <DHT.h>
#include <Wire.h>
#include <BH1750.h>
#include <UniversalTelegramBot.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "freertos/semphr.h"

// ---------- USER CONFIG ----------
const char* WIFI_SSID = "BISMILLAH";
const char* WIFI_PASS = "Lancar123";

const char* TELEGRAM_BOT_TOKEN = "8478780799:AAF3Kj_nbsPk9G0-ALENqSef8gr1NEDIuik";
const char* TELEGRAM_CHAT_ID = "1104846284";

const char* TAGO_HTTP_ENDPOINT = "https://api.tago.io/data";
const char* TAGO_DEVICE_TOKEN = "462eedb8-cfba-45fa-baf6-39e59481cd9b";
// ----------------------------------

// Pins
#define DHTPIN 18
#define DHTTYPE DHT11

// Globals
float globalTemp = 0.0;
float globalHum  = 0.0;
float globalLux  = 0.0;

SemaphoreHandle_t xDataMutex;

// Sensors
DHT dht(DHTPIN, DHTTYPE);
BH1750 lightMeter;

// Telegram
WiFiClientSecure telegramClient;
UniversalTelegramBot bot(TELEGRAM_BOT_TOKEN, telegramClient);

// Forward declarations
void taskDHT11(void* pvParameters);
void taskBH1750(void* pvParameters);
void taskTelegram(void* pvParameters);
void taskHTTPPost(void* pvParameters);

void ensureWiFiConnected();
String buildTelegramMessage();
String buildTagoPayloadJson();

// ---------- setup ----------
void setup() {
  Serial.begin(115200);
  delay(800);

  Serial.println("\nESP32 FreeRTOS - DHT11 + BH1750 + Telegram + TagoIO (HTTPS REST)");

  xDataMutex = xSemaphoreCreateMutex();

  dht.begin();
  Wire.begin();

  if (!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE)) {
    Serial.println("BH1750 init failed! Check wiring.");
  }

  WiFi.mode(WIFI_STA);
  ensureWiFiConnected();

  telegramClient.setInsecure();  // biar tidak perlu sertifikat

  // FreeRTOS tasks
  xTaskCreatePinnedToCore(taskDHT11, "TaskDHT11", 4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(taskBH1750, "TaskBH1750", 4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(taskTelegram, "TaskTelegram", 8192, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(taskHTTPPost, "TaskHTTP", 8192, NULL, 2, NULL, 1);
}

void loop() {
  vTaskDelay(portMAX_DELAY);
}

// ---------- WIFI HELPER ----------
void ensureWiFiConnected() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.printf("Connecting to %s\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    vTaskDelay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected. IP: " + WiFi.localIP().toString());
}

// ---------- BUILD TELEGRAM MESSAGE ----------
String buildTelegramMessage() {
  String msg = "Monitoring Ruangan:\n";
  xSemaphoreTake(xDataMutex, portMAX_DELAY);
  msg += "🌡 Suhu: " + String(globalTemp, 1) + " °C\n";
  msg += "💧 Humidity: " + String(globalHum, 0) + " %\n";
  msg += "💡 Cahaya: " + String(globalLux, 0) + " lux\n";
  xSemaphoreGive(xDataMutex);
  return msg;
}

// ---------- BUILD TAGO PAYLOAD ----------
String buildTagoPayloadJson() {
  StaticJsonDocument<256> doc;
  JsonArray arr = doc.to<JsonArray>();

  xSemaphoreTake(xDataMutex, portMAX_DELAY);
  JsonObject t = arr.createNestedObject();
  t["variable"] = "temperature";
  t["value"] = globalTemp;

  JsonObject h = arr.createNestedObject();
  h["variable"] = "humidity";
  h["value"] = globalHum;

  JsonObject l = arr.createNestedObject();
  l["variable"] = "lux";
  l["value"] = globalLux;
  xSemaphoreGive(xDataMutex);

  String out;
  serializeJson(arr, out);
  return out;
}

// ---------- TASK: DHT11 ----------
void taskDHT11(void* pvParameters) {
  for (;;) {
    float t = dht.readTemperature();
    float h = dht.readHumidity();

    if (!isnan(t) && !isnan(h)) {
      xSemaphoreTake(xDataMutex, portMAX_DELAY);
      globalTemp = t;
      globalHum = h;
      xSemaphoreGive(xDataMutex);

      Serial.printf("DHT11 -> T: %.1f C, H: %.1f %%\n", t, h);
    }

    vTaskDelay(2000 / portTICK_PERIOD_MS);
  }
}

// ---------- TASK: BH1750 ----------
void taskBH1750(void* pvParameters) {
  for (;;) {
    float lux = lightMeter.readLightLevel();

    if (lux >= 0) {
      xSemaphoreTake(xDataMutex, portMAX_DELAY);
      globalLux = lux;
      xSemaphoreGive(xDataMutex);

      Serial.printf("BH1750 -> %.0f lux\n", lux);
    }

    vTaskDelay(2000 / portTICK_PERIOD_MS);
  }
}

// ---------- TASK: TELEGRAM ----------
void taskTelegram(void* pvParameters) {
  for (;;) {
    ensureWiFiConnected();
    
    String msg = buildTelegramMessage();
    Serial.println("Sending Telegram message...");

    bool sent = bot.sendMessage(TELEGRAM_CHAT_ID, msg, "");
    if (sent) Serial.println("Telegram sent OK");
    else Serial.println("Telegram FAILED");

    vTaskDelay(60000 / portTICK_PERIOD_MS);
  }
}

// ---------- TASK: SEND DATA TO TAGO VIA HTTPS ----------
void taskHTTPPost(void* pvParameters) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  for (;;) {
    ensureWiFiConnected();

    String jsonPayload = buildTagoPayloadJson();
    Serial.println("Sending to TagoIO: " + jsonPayload);

    http.begin(client, TAGO_HTTP_ENDPOINT);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Device-Token", TAGO_DEVICE_TOKEN);

    int code = http.POST(jsonPayload);

    if (code > 0) {
      Serial.printf("TagoIO HTTP Code: %d\n", code);
      Serial.println(http.getString());
    } else {
      Serial.printf("HTTP Error: %s\n", http.errorToString(code).c_str());
    }

    http.end();
    vTaskDelay(60000 / portTICK_PERIOD_MS);
  }
}
