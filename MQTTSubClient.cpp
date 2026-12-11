#include "MQTTSubClient.h"
#include "WiFiScan.h"
#include "Device.h"

WiFiClient net;
MQTTClient mqttClient;
// 上次传感器发布时间
unsigned long lastSensorMillis = 0;
// 上次设备发布时间
unsigned long lastDevicePublishMillis = 0;
// MQTT配置
MQTTConfig mqttConfig;
// MQTT消息缓冲区
char payload_buffer[255];

// MQTT主题名称
static char mqttConfig_topic[64];

void MQTTSubClientConnect() {
  Serial.printf("mqtt connecting with %s,%d,%s,%s\r\n",mqttConfig.ip, mqttConfig.port, mqttConfig.username, mqttConfig.password);
  while (WiFi.status() != WL_CONNECTED || !mqttClient.connect(mqttConfig.clientId, mqttConfig.username, mqttConfig.password)) {
    Serial.print(F("."));
    delay(10000);// 等待10秒，确保MQTT连接稳定
  }

  Serial.println(F("mqtt connected"));

  // 订阅主题
  mqttClient.subscribe(mqttConfig_topic);
}

void messageReceived(String &topic, String &payload) {
  // 打印收到的消息
  // Serial.println("topic: " + topic + ",payload: " + payload);

  // Note: Do not use the client in the callback to publish, subscribe or
  // unsubscribe as it may cause deadlocks when other things arrive while
  // sending and receiving acknowledgments. Instead, change a global variable,
  // or push to a queue and handle it in the loop after calling `client.loop()`.
}

void MQTTSubClientStart() {
  // 构建MQTT主题名称 hlink/v1/devices/(网关设备ld)/events/report
  sprintf(mqttConfig_topic, "%s/%s/events/report", mqttConfig.prefix, netConfig.ap_ssid);

  delay(5000);// 等待5秒，确保WiFi连接稳定
  // Note: Local domain names (e.g. "Computer.local" on OSX) are not supported
  // by Arduino. You need to set the IP address directly.
  mqttClient.begin(mqttConfig.ip, mqttConfig.port, net);
  mqttClient.onMessage(messageReceived);
  MQTTSubClientConnect();
}

void MQTTSubClientHandler() {
  mqttClient.loop();

  if (!mqttClient.connected()) {
    MQTTSubClientConnect();
  }

  auto now = millis();
  if (now - lastSensorMillis > 10000) {
    // 每10秒发布一次传感器数据
    lastSensorMillis = now;
    sprintf(payload_buffer, "[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]",
            sensorData.CO2, sensorData.CH2O, sensorData.TVOC, sensorData.PM25, sensorData.PM100, sensorData.TEMP, sensorData.RH, sensorData.PM10, sensorData.TYPE,
            bleSensorData[0].temp, bleSensorData[0].hum, bleSensorData[1].temp, bleSensorData[1].hum, bleSensorData[2].temp, bleSensorData[2].hum, bleSensorData[3].temp, bleSensorData[3].hum, bleSensorData[4].temp, bleSensorData[4].hum,
            bleSensorData[5].temp, bleSensorData[5].hum, bleSensorData[6].temp, bleSensorData[6].hum, bleSensorData[7].temp, bleSensorData[7].hum, bleSensorData[8].temp, bleSensorData[8].hum, bleSensorData[9].temp, bleSensorData[9].hum);
    mqttClient.publish(mqttConfig_topic, payload_buffer, strlen(payload_buffer));
  }

}

void MQTTSubClientReConnect() {
  // 构建MQTT主题名称 hlink/v1/devices/(网关设备ld)/events/report
  sprintf(mqttConfig_topic, "%s/%s/events/report", mqttConfig.prefix, netConfig.ap_ssid);
  mqttClient.begin(mqttConfig.ip, mqttConfig.port, net);
  mqttClient.disconnect();
}