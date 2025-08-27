//#include <ESP8266WiFi.h>  // Для ESP8266
#include <WiFi.h>      // Для ESP32
#include <ESP32Servo.h>        // Библиотека для сервопривода

const char* ssid = "Redmi 7A";
const char* password = "qazwsxedc123";
IPAddress local_IP(192, 168, 1, 100);  // Желаемый IP сервера
IPAddress gateway(192, 168, 1, 1);      // IP роутера
IPAddress subnet(255, 255, 255, 0);
WiFiServer server(80);  // Сервер на порту 80
Servo myServo;          // Создаем объект сервопривода
int servoPin = A0;      // Пин, к которому подключен сервопривод (GPIO4 на ESP8266)

void setup() {
  Serial.begin(115200);
  delay(10);

  // Подключаем сервопривод
  myServo.attach(servoPin);
  myServo.write(0);  // Начальное положение (0 градусов)
  if (!WiFi.config(local_IP, gateway, subnet)) {
    Serial.println("Не удалось настроить статический IP!");
  }

  // Подключаемся к Wi-Fi
  Serial.println();
  Serial.print("Подключение к ");
  Serial.println(ssid);

  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("");
  Serial.println("WiFi подключен");
  Serial.println("IP адрес: ");
  Serial.println(WiFi.localIP());

  server.begin();  // Запускаем сервер
}

void loop() {
  WiFiClient client = server.available();  // Проверяем подключение клиента

  if (client) {
    Serial.println("Новый клиент подключен");
    while (client.connected()) {
      if (client.available()) {
        String data = client.readStringUntil('\n');  // Читаем данные до '\n'
        data.trim();  // Удаляем лишние пробелы и символы

        Serial.print("Полученные данные: ");
        Serial.println(data);

        // Управляем сервоприводом
        if (data == "1") {
          myServo.write(90);  // Поворачиваем на 90°
          Serial.println("Сервопривод: 90°");
        } else if (data == "0") {
          myServo.write(0);   // Возвращаем в 0°
          Serial.println("Сервопривод: 0°");
        }
      }
    }
    client.stop();  // Закрываем соединение
    Serial.println("Клиент отключен");
  }
}