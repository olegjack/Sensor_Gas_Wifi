#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <time.h>


// ========== КОНФИГУРАЦИЯ ========== //
const char* defaultConfig = R"({
  "config": {
    "wifi": {
      "ssid": "Redmi 7A",
      "password": "qazwsxedc123",
      "hostname": "gas-sensor-01"
    },
    "sensor": {
      "pin": 0,
      "type": "MQ-2",
      "calibration": {
        "min": 0,
        "max": 4095,
        "thresholds": {
          "warning": 1600,
          "danger": 1800
        }
      },
      "update_interval": 1000
    },
    "server": {
      "websocket_port": 81,
      "http_port": 80
    }
  }
})";

// ========== ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ ========== //
WebSocketsServer webSocket(81);
WebServer server(80);
DynamicJsonDocument configDoc(2048);
unsigned long lastUpdateTime = 0;
String deviceId = "gas-sensor-" + String(ESP.getEfuseMac(), HEX);


// ========== ОБЪЯВЛЕНИЕ ВСПОМОГАТЕЛЬНЫХ ФУНКЦИЙ ========== //
void sendJsonToClient(uint8_t num, DynamicJsonDocument& doc);
void sendError(uint8_t num, const String& message, const String& requestId = "");
void sendSuccessResponse(uint8_t num, const String& message, const String& requestId = "");

// ========== ОСНОВНЫЕ ФУНКЦИИ ========== //
void setup() {
  Serial.begin(115200);
  
  // Инициализация конфигурации
  if (deserializeJson(configDoc, defaultConfig) != DeserializationError::Ok) {
    Serial.println("Ошибка загрузки конфигурации по умолчанию");
    while(1) delay(100);
  }
  
  // Подключение к WiFi
  connectToWiFi();
  
  // Инициализация серверов
  initServers();
  
  // Инициализация времени
  configTime(0, 0, "pool.ntp.org");
  
  Serial.println("Система мониторинга газа запущена");
}

void loop() {
  
  webSocket.loop();
  server.handleClient();
  
  // Отправка данных по интервалу
  if (millis() - lastUpdateTime >= configDoc["config"]["sensor"]["update_interval"]) {
    lastUpdateTime = millis();
    sendSensorData();
  }
}

// ========== WiFi ФУНКЦИИ ========== //
void connectToWiFi() {
  const char* ssid = configDoc["config"]["wifi"]["ssid"];
  const char* password = configDoc["config"]["wifi"]["password"];
  const char* hostname = configDoc["config"]["wifi"]["hostname"];
  
  WiFi.begin(ssid, password);
  WiFi.setHostname(hostname);
  Serial.print("Подключение к WiFi ");
  Serial.println(WiFi.localIP());
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\nНе удалось подключиться к WiFi");
    ESP.restart();
  }
  
  Serial.println("\nWiFi подключен");
  Serial.print("IP адрес: ");
  Serial.println(WiFi.localIP());
}

// ========== СЕРВЕРНЫЕ ФУНКЦИИ ========== //
void initServers() {
  // WebSocket сервер
  webSocket.begin();
  webSocket.onEvent(webSocketEvent);
  
  // HTTP сервер
  server.on("/", HTTP_GET, handleRoot);
  server.on("/config", HTTP_GET, handleGetConfig);
  server.on("/config", HTTP_POST, handlePostConfig);
  server.on("/data", HTTP_GET, handleGetData);
  server.on("/calibrate", HTTP_POST, handleCalibrate);
  server.on("/reboot", HTTP_POST, handleReboot);
  server.begin();
}

void webSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch(type) {
    case WStype_DISCONNECTED:
      Serial.printf("[%u] Клиент отключен\n", num);
      break;
    case WStype_CONNECTED:
      {
        IPAddress ip = webSocket.remoteIP(num);
        Serial.printf("[%u] Новое подключение из %d.%d.%d.%d\n", num, ip[0], ip[1], ip[2], ip[3]);
        sendInitialData(num);
      }
      break;

      
    case WStype_TEXT:
      handleWebSocketMessage(num, (char*)payload);
      break;
    default:
      break;
  }
}

// ========== ОБРАБОТКА СООБЩЕНИЙ ========== //
void handleWebSocketMessage(uint8_t num, char* payload) {
  DynamicJsonDocument doc(512);
  DeserializationError error = deserializeJson(doc, payload);
  
  if (error) {
    Serial.print("Ошибка парсинга JSON: ");
    Serial.println(error.c_str());
    sendError(num, "Invalid JSON format");
    return;
  }
  
  if (!doc.containsKey("command")) {
    sendError(num, "Missing command field");
    return;
  }
  
  String command = doc["command"].as<String>();
  String requestId = doc.containsKey("request_id") ? doc["request_id"].as<String>() : "";
  
  if (command == "get_config") {
    sendConfig(num, requestId);
  } 
  else if (command == "set_config") {
    if (!doc.containsKey("parameters")) {
      sendError(num, "Missing parameters", requestId);
      return;
    }
    updateConfig(doc["parameters"]);
    sendConfig(num, requestId);
  }
  else if (command == "calibrate") {
    handleCalibrationCommand(num, doc, requestId);
  }
  else if (command == "reboot") {
    sendSuccessResponse(num, "Device will reboot now", requestId);
    delay(500);
    ESP.restart();
  }
  else {
    sendError(num, "Unknown command: " + command, requestId);
  }
}

// ========== ОТПРАВКА ДАННЫХ ========== //
void sendInitialData(uint8_t num) {
  DynamicJsonDocument doc(512);
  doc["type"] = "init";
  doc["device_id"] = deviceId;
  doc["firmware_version"] = "1.0.0";
  doc["ip_address"] = WiFi.localIP().toString();
  
  sendJsonToClient(num, doc);
}

void sendSensorData() {
  int sensorValue = analogRead(configDoc["config"]["sensor"]["pin"]);
  int gasLevel = map(sensorValue, 
                   configDoc["config"]["sensor"]["calibration"]["min"], 
                   configDoc["config"]["sensor"]["calibration"]["max"], 
                   0, 100);
  String status = getGasStatus(sensorValue);
  
  DynamicJsonDocument doc(512);
  doc["type"] = "sensor_data";
  doc["device_id"] = deviceId;
  doc["timestamp"] = getCurrentTime();
  doc["gas_level"] = gasLevel;
  doc["raw_value"] = sensorValue;
  doc["status"] = status;
  doc["is_danger"] = (status == "danger");
  doc["wifi_strength"] = WiFi.RSSI();
  doc["free_memory"] = ESP.getFreeHeap();
  doc["uptime"] = millis() / 1000;
  
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
  
  Serial.println("Данные отправлены: " + output);
}

String getCurrentTime() {
  struct tm timeinfo;
  if(!getLocalTime(&timeinfo)){
    return "00:00:00";
  }
  
  char timeString[20];
  strftime(timeString, sizeof(timeString), "%Y-%m-%dT%H:%M:%SZ", &timeinfo);
  return String(timeString);
}

String getGasStatus(int rawValue) {
  WiFiClient client;
  const char* host = "192.168.248.191";
   
  if (client.connect(host, 80)) {
    if (rawValue > configDoc["config"]["sensor"]["calibration"]["thresholds"]["danger"]) {
      client.println("1"); // Добавляем автоматический перевод строки
      Serial.println("Опасность! Отправлено: 1");
    } else {
      client.println("0");
      Serial.println("Норма! Отправлено: 0");
    }
    client.stop();
  } else {
    Serial.println("Ошибка подключения к серверу");
  }
  if (rawValue > configDoc["config"]["sensor"]["calibration"]["thresholds"]["danger"]) {
     
   // client.println("1");
    //Serial.println("Отправлено: 1");

    return "danger";
  } else if (rawValue > configDoc["config"]["sensor"]["calibration"]["thresholds"]["warning"]) {
    return "warning";
  }
  //client.println("0");
    //Serial.println("Отправлено: 0");
  return "normal";
}

// ========== HTTP ОБРАБОТЧИКИ ========== //
void handleRoot() {
  server.send(200, "text/plain", "Gas Monitoring System. Use /data for sensor data.");
}

void handleGetData() {
  DynamicJsonDocument doc = createDataJson();
  String jsonResponse;
  serializeJson(doc, jsonResponse);
  server.send(200, "application/json", jsonResponse);
}

void handleGetConfig() {
  String jsonResponse;
  serializeJson(configDoc, jsonResponse);
  server.send(200, "application/json", jsonResponse);
}

void handlePostConfig() {
  if (!server.hasArg("plain")) {
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"No data\"}");
    return;
  }
  
  String body = server.arg("plain");
  DynamicJsonDocument newConfig(2048);
  DeserializationError error = deserializeJson(newConfig, body);
  
  if (error) {
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid JSON\"}");
    return;
  }
  
  if (newConfig.containsKey("config")) {
    JsonObject newConfigObj = newConfig["config"];
    if (newConfigObj.containsKey("wifi")) mergeConfigSection(configDoc["config"]["wifi"], newConfigObj["wifi"]);
    if (newConfigObj.containsKey("sensor")) mergeConfigSection(configDoc["config"]["sensor"], newConfigObj["sensor"]);
    if (newConfigObj.containsKey("server")) mergeConfigSection(configDoc["config"]["server"], newConfigObj["server"]);
    
    server.send(200, "application/json", "{\"status\":\"success\"}");
  } else {
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid config format\"}");
  }
}

void handleCalibrate() {
  if (!server.hasArg("plain")) {
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"No data\"}");
    return;
  }
  
  String body = server.arg("plain");
  DynamicJsonDocument calDoc(512);
  DeserializationError error = deserializeJson(calDoc, body);
  
  if (error) {
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid JSON\"}");
    return;
  }
  
  if (calDoc.containsKey("min")) {
    configDoc["config"]["sensor"]["calibration"]["min"] = calDoc["min"];
  }
  if (calDoc.containsKey("max")) {
    configDoc["config"]["sensor"]["calibration"]["max"] = calDoc["max"];
  }
  if (calDoc.containsKey("thresholds")) {
    JsonObject thresholds = calDoc["thresholds"];
    if (thresholds.containsKey("warning")) {
      configDoc["config"]["sensor"]["calibration"]["thresholds"]["warning"] = thresholds["warning"];
    }
    if (thresholds.containsKey("danger")) {
      configDoc["config"]["sensor"]["calibration"]["thresholds"]["danger"] = thresholds["danger"];
    }
  }
  
  DynamicJsonDocument response(256);
  response["status"] = "success";
  response["message"] = "Calibration updated";
  response["new_values"] = configDoc["config"]["sensor"]["calibration"];
  
  String jsonResponse;
  serializeJson(response, jsonResponse);
  server.send(200, "application/json", jsonResponse);
}

void handleReboot() {
  server.send(200, "application/json", "{\"status\":\"success\",\"message\":\"Device rebooting\"}");
  delay(500);
  ESP.restart();
}

// ========== ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ ========== //
DynamicJsonDocument createDataJson() {
  int sensorValue = analogRead(configDoc["config"]["sensor"]["pin"]);
  int gasLevel = map(sensorValue, 
                   configDoc["config"]["sensor"]["calibration"]["min"], 
                   configDoc["config"]["sensor"]["calibration"]["max"], 
                   0, 100);
  
  DynamicJsonDocument doc(512);
  doc["device_id"] = deviceId;
  doc["timestamp"] = getCurrentTime();
  doc["gas_level"] = gasLevel;
  doc["raw_value"] = sensorValue;
  doc["status"] = getGasStatus(sensorValue);
  doc["is_danger"] = (doc["status"] == "danger");
  doc["wifi_strength"] = WiFi.RSSI();
  doc["free_memory"] = ESP.getFreeHeap();
  doc["uptime"] = millis() / 1000;
  
  return doc;
}

void sendJsonToClient(uint8_t num, DynamicJsonDocument& doc) {
  String output;
  serializeJson(doc, output);
  webSocket.sendTXT(num, output);
}

void sendConfig(uint8_t num, const String& requestId) {
  DynamicJsonDocument doc(2048);
  doc["type"] = "config";
  if (requestId != "") {
    doc["request_id"] = requestId;
  }
  doc["config"] = configDoc["config"];
  
  sendJsonToClient(num, doc);
}

void sendError(uint8_t num, const String& message, const String& requestId) {
  DynamicJsonDocument doc(256);
  doc["type"] = "response";
  doc["status"] = "error";
  doc["message"] = message;
  if (requestId != "") {
    doc["request_id"] = requestId;
  }
  sendJsonToClient(num, doc);
}

void sendSuccessResponse(uint8_t num, const String& message, const String& requestId) {
  DynamicJsonDocument doc(256);
  doc["type"] = "response";
  doc["status"] = "success";
  doc["message"] = message;
  if (requestId != "") {
    doc["request_id"] = requestId;
  }
  sendJsonToClient(num, doc);
}

void updateConfig(JsonVariant params) {
  if (params.containsKey("update_interval")) {
    configDoc["config"]["sensor"]["update_interval"] = params["update_interval"];
  }
  
  if (params.containsKey("calibration")) {
    JsonObject calib = params["calibration"];
    if (calib.containsKey("min")) configDoc["config"]["sensor"]["calibration"]["min"] = calib["min"];
    if (calib.containsKey("max")) configDoc["config"]["sensor"]["calibration"]["max"] = calib["max"];
    if (calib.containsKey("thresholds")) {
      JsonObject thresholds = calib["thresholds"];
      if (thresholds.containsKey("warning")) {
        configDoc["config"]["sensor"]["calibration"]["thresholds"]["warning"] = thresholds["warning"];
      }
      if (thresholds.containsKey("danger")) {
        configDoc["config"]["sensor"]["calibration"]["thresholds"]["danger"] = thresholds["danger"];
      }
    }
  }
}

void handleCalibrationCommand(uint8_t num, DynamicJsonDocument& doc, const String& requestId) {
  if (!doc.containsKey("steps")) {
    sendError(num, "Missing calibration steps", requestId);
    return;
  }
  
  // Здесь должна быть реализация калибровки
  DynamicJsonDocument response(512);
  response["type"] = "calibration_result";
  response["status"] = "success";
  response["message"] = "Calibration started";
  if (requestId != "") {
    response["request_id"] = requestId;
  }
  
  sendJsonToClient(num, response);
}

void mergeConfigSection(JsonVariant dst, JsonVariant src) {
  for (JsonPair kv : src.as<JsonObject>()) {
    dst[kv.key()] = kv.value();
  }
}