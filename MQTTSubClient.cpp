#include "MQTTSubClient.h"
#include "WiFiScan.h"
#include "Device.h"
#include <WiFi.h>
#include "src/Adafruit_MQTT.h"
#include "src/Adafruit_MQTT_Client.h"

// MQTT configuration
MQTTConfig mqttConfig;
// MQTT topic
static char topic[64];

/************************* Adafruit.io Setup *********************************/

#define AIO_SERVER      "127.0.0.1"
#define AIO_SERVERPORT  1883                   // use 8883 for SSL
#define AIO_USERNAME    "user"
#define AIO_KEY         "pass"

/************ Global State (you don't need to change this!) ******************/

// Create an ESP8266 WiFiClient class to connect to the MQTT server.
WiFiClient client;
// or... use WiFiClientSecure for SSL
//WiFiClientSecure client;

// Setup the MQTT client class by passing in the WiFi client and MQTT server and login details.
Adafruit_MQTT_Client mqtt(&client, AIO_SERVER, AIO_SERVERPORT, AIO_USERNAME, AIO_KEY);

/****************************** Feeds ***************************************/

// Setup a feed called 'photocell' for publishing.
// Notice MQTT paths for AIO follow the form: <username>/feeds/<feedname>
Adafruit_MQTT_Publish photocell = Adafruit_MQTT_Publish(&mqtt, AIO_USERNAME "/feeds/photocell");

/*************************** Sketch Code ************************************/

// Bug workaround for Arduino 1.6.6, it seems to need a function declaration
// for some reason (only affects ESP8266, likely an arduino-builder bug).
void MQTT_connect();

void MQTTSubClientStart() {
  Serial.println(F("Adafruit MQTT"));

  Serial.println(F("Connecting to WiFi..."));
  while (WiFi.status() != WL_CONNECTED) {
    delay(5000);
    Serial.print(".");
  }
  Serial.println();

  // 配置MQTT客户端
  MQTTSubClientConfig();
}

uint32_t x=0;

void MQTTSubClientHandler() {
  // Ensure the connection to the MQTT server is alive (this will make the first
  // connection and automatically reconnect when disconnected).  See the MQTT_connect
  // function definition further below.
  MQTT_connect();

  // Now we can publish stuff!
    char payload_buffer[256];
    sprintf(payload_buffer, "[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]",
            sensorData.CO2, sensorData.CH2O, sensorData.TVOC, sensorData.PM25, sensorData.PM100, sensorData.TEMP, sensorData.RH, sensorData.PM10, sensorData.TYPE,
            bleSensorData[0].temp, bleSensorData[0].hum, bleSensorData[1].temp, bleSensorData[1].hum, bleSensorData[2].temp, bleSensorData[2].hum, bleSensorData[3].temp, bleSensorData[3].hum, bleSensorData[4].temp, bleSensorData[4].hum,
            bleSensorData[5].temp, bleSensorData[5].hum, bleSensorData[6].temp, bleSensorData[6].hum, bleSensorData[7].temp, bleSensorData[7].hum, bleSensorData[8].temp, bleSensorData[8].hum, bleSensorData[9].temp, bleSensorData[9].hum);
   bool ret =  photocell.publish(payload_buffer);
   
   if(!ret) {
    Serial.println(F("Failed"));
   }

  // ping the server to keep the mqtt connection alive
  // NOT required if you are publishing once every KEEPALIVE seconds
  /*
  if(! mqtt.ping()) {
    mqtt.disconnect();
  }
  */
 
 // 等待5秒
 delay(5000); 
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
       mqtt.disconnect();
       delay(5000);  // wait 5 seconds
  }
  Serial.println(F("MQTT Connected!"));
}

void MQTTSubClientReConnect() {
  MQTTSubClientConfig();
  mqtt.disconnect();
}

void MQTTSubClientConfig() {
  // 设置服务器地址
  mqtt.setServer(mqttConfig.ip);
  // 设置端口
  mqtt.setPort(mqttConfig.port);
  // 设置客户端ID
  mqtt.setCid(mqttConfig.clientId);
  // 设置用户名
  mqtt.setUser(mqttConfig.username);
  // 设置密码
  mqtt.setPass(mqttConfig.password);
  // 设置主题
  snprintf(topic, sizeof(topic), "%s/%s/events/report", mqttConfig.prefix, netConfig.ap_ssid);
  photocell.setTopic(topic);

  Serial.printf("MQTT Config: %s,%d,%s,%s,%s\n", mqttConfig.ip, mqttConfig.port,mqttConfig.clientId, mqttConfig.username, mqttConfig.password);
  mqtt.disconnect();
}