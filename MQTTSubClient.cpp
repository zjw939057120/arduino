#include "Device.h"
#include "MQTTSubClient.h"

MQTTConfig mqttConfig;
char mqtt_topic[64] = "topic";

#include <WiFi.h>
#include "WiFiClientSecure.h"
#include "src/Adafruit_MQTT.h"
#include "src/Adafruit_MQTT_Client.h"

/************ Global State (you don't need to change this!) ******************/

// WiFiFlientSecure for SSL/TLS support
WiFiClientSecure client_secure;
// WiFiClient for non-SSL/TLS support
WiFiClient client;

// Setup the MQTT client class by passing in the WiFi client and MQTT server and login details.
Adafruit_MQTT_Client mqtt(&client_secure, mqttConfig.ip, mqttConfig.port, mqttConfig.clientId, mqttConfig.username, mqttConfig.password);

/****************************** Feeds ***************************************/

// Setup a feed called 'publish' for publishing.
// Notice MQTT paths for AIO follow the form: <username>/feeds/<feedname>
Adafruit_MQTT_Publish publish = Adafruit_MQTT_Publish(&mqtt, mqtt_topic);

/*************************** Sketch Code ************************************/

void MQTTSubClientStart() {
  delay(20000);

  Serial.println(F("MQTTS (SSL/TLS) Server"));
  Serial.println(F("Connecting to WiFi..."));
  delay(5000);

  while (WiFi.status() != WL_CONNECTED) {
    delay(5000);
    Serial.print(".");
  }
  Serial.println();

  Serial.println(F("WiFi connected"));
  Serial.print(F("IP address: "));
  Serial.println(WiFi.localIP());

  // 设置 MQTT 客户端为不验证服务器证书
  client_secure.setInsecure();
  // 配置 MQTT 客户端连接参数
  MQTTSubClientConfig();
}

// Function to connect and reconnect as necessary to the MQTT server.
// Should be called in the loop function and it will take care if connecting.
void MQTT_connect() {
  int8_t ret;

  // Stop if already connected.
  if (mqtt.connected()) {
    return;
  }

  Serial.print(F("Connecting to MQTT... "));

  while ((ret = mqtt.connect()) != 0) { // connect will return 0 for connected
       Serial.println(mqtt.connectErrorString(ret));
       Serial.println(F("Retrying MQTT connection in 5 seconds..."));
       mqtt.disconnect();
       delay(5000);  // wait 5 seconds
  }

  Serial.println(F("MQTT Connected!"));
}

uint32_t x=0;

void MQTTSubClientHandler() {
  // Ensure the connection to the MQTT server is alive (this will make the first
  // connection and automatically reconnect when disconnected).  See the MQTT_connect
  // function definition further below.
  MQTT_connect();

  // Now we can publish stuff!
  // Serial.print(F("\nSending val "));
  // Serial.print(x);
  // Serial.print(F(" to publish feed..."));
  // if (! publish.publish(x++)) {
  //   Serial.println(F("Failed"));
  // } else {
  //   Serial.println(F("OK!"));
  // }
  publishPayload();

  // wait a couple seconds to avoid rate limit
  delay(5000);

}

void publishPayload() {
  if (mqtt.connected()) {
    // 构造 JSON payload
    char payload[MAXBUFFERSIZE] = {0};
    snprintf(payload, sizeof(payload), 
    "{\"deviceId\":\"%s\",\"properties\":{\"co2\":%d,\"ch2o\":%d,\"tvoc\":%d,\"pm25\":%d,\"pm100\":%d,\"temp\":%d,\"rh\":%d,\"pm10\":%d,\"type\":%d,\"temp0\":%d,\"hum0\":%d,\"temp1\":%d,\"hum1\":%d,\"temp2\":%d,\"hum2\":%d,\"temp3\":%d,\"hum3\":%d,\"temp4\":%d,\"hum4\":%d,\"temp5\":%d,\"hum5\":%d,\"temp6\":%d,\"hum6\":%d,\"temp7\":%d,\"hum7\":%d,\"temp8\":%d,\"hum8\":%d,\"temp9\":%d,\"hum9\":%d}}", 
    netConfig.ap_ssid, sensorData.CO2, sensorData.CH2O, sensorData.TVOC, sensorData.PM25, sensorData.PM100, sensorData.TEMP, sensorData.RH, sensorData.PM10, sensorData.TYPE,
    bleSensorData[0].temp, bleSensorData[0].hum, bleSensorData[1].temp, bleSensorData[1].hum, bleSensorData[2].temp, bleSensorData[2].hum, bleSensorData[3].temp, bleSensorData[3].hum, bleSensorData[4].temp, bleSensorData[4].hum, bleSensorData[5].temp, bleSensorData[5].hum, bleSensorData[6].temp, bleSensorData[6].hum, bleSensorData[7].temp, bleSensorData[7].hum, bleSensorData[8].temp, bleSensorData[8].hum, bleSensorData[9].temp, bleSensorData[9].hum);

    // 发布消息
    publish.publish(payload);
    // Serial.println(payload);
  }
}

void MQTTSubClientDisconnect() {
  // 断开 MQTT 连接
  mqtt.disconnect();
  // 配置 MQTT 客户端连接参数
  MQTTSubClientConfig();
}

void MQTTSubClientConfig() {
  //判断是否为 SSL/TLS 连接
  const char *prefix = "hlink/v1/devices/";
  size_t prefix_len = strlen(prefix);
  if (strncmp(mqttConfig.prefix, prefix, prefix_len) == 0) {
    mqtt.setClient(&client_secure);
    Serial.println("SSL/TLS MQTT Config");
  }
  else {
    mqtt.setClient(&client);
  }
  // 设置 MQTT 客户端连接参数
  mqtt.setServer(mqttConfig.ip);
  mqtt.setPort(mqttConfig.port);
  mqtt.setClientId(mqttConfig.clientId);
  mqtt.setUsername(mqttConfig.username);
  mqtt.setPassword(mqttConfig.password);

  // 属性上报 hlink/v1/devices/{网关设备id}/properties/report
  // 构造发布主题
  snprintf(mqtt_topic, sizeof(mqtt_topic), "%s%s/properties/report", mqttConfig.prefix, netConfig.ap_ssid);
  // 设置发布主题
  publish.setTopic(mqtt_topic);
  Serial.printf("MQTT Config: %s,%d,%s,%s,%s,%s\n", mqttConfig.ip, mqttConfig.port,mqttConfig.clientId, mqttConfig.username, mqttConfig.password, mqtt_topic);
}
