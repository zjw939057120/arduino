#include "WiFiScan.h"
#include <Arduino.h>
#include <WiFi.h>
#include <string.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "ModbusServer.h"
#include "HttpServer.h"
#include "MQTTSubClient.h"

typedef struct __attribute__((packed)) // 结构体内存紧凑
{
  char cmd[SERIAL_BUFFER_SIZE];
} CommandMessage;

Preferences preferences;
BLEScan* pBLEScan;
static QueueHandle_t commandQueue = NULL;

#define FILTER_PARAM_MAX_LEN 20
int filter_type = 3;// 0: no filter, 1: filter by MAC, 2: filter by name, 3: filter by service UUID
char filter_param[FILTER_PARAM_MAX_LEN] = "0000ffe0";// filter parameter

class MyBLEScanCallback : public BLEAdvertisedDeviceCallbacks {
public:
  void onResult(BLEAdvertisedDevice device) {
    String addr = device.getAddress().toString();
    addr.toUpperCase();
    int rssi = device.getRSSI();

    uint8_t* advData = device.getPayload();
    size_t advLen = device.getPayloadLength();

    String name = device.haveName() ? device.getName() : "";
    String serviceData = device.haveServiceData() ? device.getServiceData(0) : "";
    String serviceUUID = device.haveServiceUUID() ? device.getServiceUUID(0).toString() : "";
    uint8_t addrType = device.getAddressType();

  bool passFilter = true; // 默认通过过滤
  switch (filter_type)
  {
  case 0: // NONE
    break;
  case 1: // MAC
    passFilter = strcmp(filter_param, addr.c_str()) <= 0;
    break;
  case 2: // NAME
    passFilter = strcmp(filter_param, name.c_str()) <= 0;
    break;
  case 3: // UUID
    passFilter = strcmp(filter_param, serviceUUID.c_str()) <= 0;
    break;
  case 4: // RSSI
    passFilter = device.getRSSI() >= atoi(filter_param);
    break;
  default:
    break;
  }
  if (passFilter) {
    char advDataStr[255] = "";
    for (size_t i = 0; i < advLen && i < 255; i++) {
      sprintf(advDataStr + i * 2, "%02X", advData[i]);
    }
    // MySerial.printf("+BLESCAN:\"%s\",%d,%s,%s,%s,%d\r\n", addr.c_str(), rssi, advDataStr, serviceData.c_str(), serviceUUID.c_str(), addrType);
    MySerial.printf("+BLESCAN:\"%s\",%d,%s,%d\r\n", addr.c_str(), rssi, advDataStr, addrType);
    MySerial.flush();
  }
  }
};

class MyBLESensorCallback : public BLEAdvertisedDeviceCallbacks {
public:
  void onResult(BLEAdvertisedDevice device) {
    String addr = device.getAddress().toString();
    addr.toUpperCase();

    uint8_t* advData = device.getPayload();
    size_t advLen = device.getPayloadLength();
    String serviceUUID = device.haveServiceUUID() ? device.getServiceUUID(0).toString() : "";

    bool passFilter = strcmp(filter_param, serviceUUID.c_str()) <= 0;
    // 过滤不匹配的设备
    if (!passFilter)
      return;
      //查找设备
    int index = findBleDevice(addr.c_str());
    if (index == -1)
      return;
    // 温度数据
    bleSensorData[index].temp = ((uint8_t)advData[advLen - 3] << 8) | (uint8_t)advData[advLen - 4];
    // 湿度数据
    bleSensorData[index].hum = ((uint8_t)advData[advLen - 1] << 8) | (uint8_t)advData[advLen - 2];
    // 时间戳
    bleSensorData[index].timestamp = millis();
  }
};

// BLE扫描回调
MyBLEScanCallback bleScanCallback;
// BLE传感器回调
MyBLESensorCallback bleSensorCallback;
int getEcnValue(wifi_auth_mode_t encryptionType) {
  switch (encryptionType) {
    case WIFI_AUTH_OPEN:            return 0;
    case WIFI_AUTH_WEP:             return 1;
    case WIFI_AUTH_WPA_PSK:         return 2;
    case WIFI_AUTH_WPA2_PSK:        return 3;
    case WIFI_AUTH_WPA_WPA2_PSK:    return 4;
    case WIFI_AUTH_WPA2_ENTERPRISE: return 5;
    case WIFI_AUTH_WPA3_PSK:        return 6;
    case WIFI_AUTH_WPA2_WPA3_PSK:   return 7;
    case WIFI_AUTH_WAPI_PSK:        return 8;
    default:                        return 0;
  }
}

void formatMacAddress(uint8_t* mac, char* output) {
  sprintf(output, "%02X:%02X:%02X:%02X:%02X:%02X",
          mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void hexToStr(uint8_t* data, int length, char* output) {
  int index = 0;
  for (int i = 0; i < length; i++) {
    index += sprintf(output + index, "%02X", data[i]);
  }
  output[index] = '\0';
}

bool parseWiFiCommand(char* cmd, char* ssid, char* pwd) {
  char* paramStart = cmd + strlen(AT_CMD_CWJAP);
  char* comma = strchr(paramStart, ',');
  
  if (comma == NULL) {
    return false;
  }
  
  *comma = '\0';
  char* start = paramStart;
  char* end = paramStart + strlen(paramStart);
  
  if (*start == '"') {
    start++;
  }
  if (*(end - 1) == '"') {
    *(end - 1) = '\0';
  }
  
  strncpy(ssid, start, 32);
  ssid[31] = '\0';
  
  char* pwdStart = comma + 1;
  start = pwdStart;
  end = pwdStart + strlen(pwdStart);
  
  if (*start == '"') {
    start++;
  }
  if (*(end - 1) == '"') {
    *(end - 1) = '\0';
  }
  
  strncpy(pwd, start, 64);
  pwd[63] = '\0';

  // 打印解析结果
  Serial.printf("%s:%s,%s\r\n", __func__, ssid, pwd);
  return true;
}

bool parseBLECommand(char* cmd, int* mode, int* duration, int* filter_type, char* filter_param) {
    // 1. 定位参数起始位置 ("AT+BLESCAN=" 长度为 11)
    char* paramStart = cmd + strlen(AT_CMD_BLE_SCAN);
    
    // 2. 解析必选参数 <enable>
    char* comma = strchr(paramStart, ',');
    if (comma == NULL) {
        // 如果没有逗号，说明只有 enable 参数，根据规范需返回 false
        return false; 
    }

    *comma = '\0'; // 截断字符串
    *mode = atoi(paramStart);
    
    // 3. 解析必选参数 <duration>
    char* token = comma + 1;
    comma = strchr(token, ',');
    
    if (comma == NULL) {
        // 只有 duration，没有 filter 参数
        *duration = atoi(token);
        *filter_type = 0; // 默认无过滤
        *filter_param = '\0';
    } else {
        // 存在 filter 参数
        *comma = '\0'; // 截断字符串
        *duration = atoi(token);
        
        // 4. 解析可选参数 <filter_type>
        token = comma + 1;
        comma = strchr(token, ',');
        
        if (comma == NULL) {
            // 只有 filter_type，没有 filter_param (格式不规范，返回 false)
            return false; 
        }
        
        *comma = '\0'; // 截断字符串
        *filter_type = atoi(token);
        
        // 5. 解析可选参数 <filter_param>
        token = comma + 1;
        if (*token == '\0') {
            // filter_param 为空，格式不规范
            return false; 
        }
        
        // 将 filter_param 拷贝到目标缓冲区，防止缓冲区溢出
        strncpy(filter_param, token, FILTER_PARAM_MAX_LEN - 1);
        filter_param[FILTER_PARAM_MAX_LEN - 1] = '\0';
        // 去除首尾双引号
        size_t len = strlen(filter_param);
        if (len >= 2 && filter_param[0] == '"' && filter_param[len - 1] == '"') {
          // 将结束符前移，去掉尾部双引号
          filter_param[len - 1] = '\0';
          // 将指针整体后移一位，去掉首部双引号
          // 注意：如果 filter_param 是动态分配的内存，直接修改指针会导致内存泄漏
          // 如果 filter_param 是固定数组，不能直接修改指针，需要用 memmove
          memmove(filter_param, filter_param + 1, len - 1);
        }
        
    }

    // 6. 参数合法性校验
    // mode 必须为 1 (开始扫描)
    if (*mode != 1) return false;
    
    // duration 必须在 1~60 秒之间 (0 表示持续扫描，视具体需求而定，这里按你的原逻辑保留)
    if (*duration <= 0 || *duration > 60) return false;
    
    // 如果设置了过滤类型，校验其范围 (1-4)
    if (*filter_type != 0 && (*filter_type < 1 || *filter_type > 4)) {
        return false; 
    }

    return true;
}

bool parseUartConfigCommand(char* cmd, int* baud, int* dataBits, int* stopBits, int* parity, int* addr) {
  char* paramStart = cmd + strlen(AT_CMD_UART_DEF);
  char* next = strchr(paramStart, ',');
  if (next == NULL) {
    return false;
  }
  *next = '\0';
  // 解析波特率
  *baud = atoi(paramStart);

  char* token = next + 1;
  next = strchr(token, ',');
  if (next == NULL) {
    return false;
  }
  *next = '\0';
  // 解析数据位
  *dataBits = atoi(token);

  token = next + 1;
  next = strchr(token, ',');
  if (next == NULL) {
    return false;
  }
  *next = '\0';
  // 解析停止位
  *stopBits = atoi(token);

  token = next + 1;
  next = strchr(token, ',');
  if (next == NULL) {
    return false;
  }
  *next = '\0';
  // 解析校验位
  *parity = atoi(token);

  token = next + 1;
  next = strchr(token, ',');
  if (next != NULL) {
    return false;//最后一个参数
  }
  // 解析地址位
  *addr = atoi(token);


  // Validation: ESP32-C3 ranges and requested numeric encoding
  if (*baud < 80 || *baud > 5000000) return false;
  if (*dataBits < 5 || *dataBits > 9) return false; // 5bit,6bit,7bit,8bit,9bit
  if (*stopBits < 1 || *stopBits > 3) return false; // 1=1bit,2=1.5bit,3=2bit
  if (*parity < 0 || *parity > 2) return false; // 0=None,1=Odd,2=Even
  if (*addr < 0 || *addr > 255) return false;
  
  // 打印解析结果
  Serial.printf("%s:%d,%d,%d,%d,%d\r\n", __func__, *baud, *dataBits, *stopBits, *parity, *addr);
  return true;
}

bool parseSensorCommand(char* cmd, SensorData* data) {
  char* paramStart = cmd + strlen(AT_CMD_SENSOR); // skip "AT+SENSOR="

  // 解析 CO2
  char* comma = strchr(paramStart, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->CO2 = atoi(paramStart);

  // 解析 CH2O
  char* token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->CH2O = atoi(token);

  // 解析 TVOC
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->TVOC = atoi(token);
  
  // 解析 PM25
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->PM25 = atoi(token);
  
  // 解析 PM100
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->PM100 = atoi(token);

  // 解析 TEMP
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->TEMP = atoi(token);

  // 解析 RH
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->RH = atoi(token);

  // 解析 PM10
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *comma = '\0';
  data->PM10 = atoi(token);

  // 解析 TYPE
  token = comma + 1;
  data->TYPE = atoi(token);
  
  // 打印解析结果
  // Serial.printf("%s:%d,%d,%d,%d,%d,%d,%d,%d\r\n", __func__, data->CO2, data->CH2O, data->TVOC, data->PM25, data->PM100, data->TEMP, data->RH, data->PM10, data->TYPE);
  return true;
}

bool parseBleListCommand(char* cmd, int* count) {
  char* paramStart = cmd + strlen(AT_CMD_BLE_LST); // skip "AT+BLE_LST="
  
  // Parse first parameter: count
  char* comma = strchr(paramStart, ',');
  if (comma == NULL) {
    return false;
  }
  *comma = '\0';
  *count = atoi(paramStart);
  
  if (*count == 0) {
    return true; // 0 表示清空列表
  }
  else if (*count < 0 || *count > MAX_BLE_ADDRESSES) {
    return false;
  }
  
  // Parse MAC addresses
  char* token = comma + 1;
  int macIdx = 0;
  
  while (macIdx < *count && token != NULL) {
    comma = strchr(token, ',');
    if (comma != NULL) {
      *comma = '\0';
    }

    char* start = token;
    char* end = token + strlen(token);

    if (*start == '"') {
      start++;
    }
    if (end > start && *(end - 1) == '"') {
      *(end - 1) = '\0';
    }

    if (*start == '\0') {
      return false;
    }

    strncpy(bleDevice[macIdx], start, 17);
    bleDevice[macIdx][17] = '\0';
    macIdx++;

    if (comma == NULL) {
      break;
    }
    token = comma + 1;
  }

  if (macIdx != *count) {
    return false;
  }
  
  // 打印解析结果
  Serial.printf("%s:%d,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\r\n", __func__, *count, bleDevice[0], bleDevice[1], bleDevice[2], bleDevice[3], bleDevice[4], bleDevice[5], bleDevice[6], bleDevice[7], bleDevice[8], bleDevice[9]);
  return true;
}

bool parseMQTTCommand(char* cmd, char* ip, int* port, char* clientId, char* username, char* password, char* prefix){
  char* token = cmd + strlen(AT_CMD_MQTT_DEF); // skip "AT+MQTT_DEF="
  // 解析 IP
  char* comma = strchr(token, ',');
  if (comma == NULL) return false;
  // 跳过双引号
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(ip, token, 15);
  ip[15] = '\0';
  // 解析 PORT
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  *port = atoi(token);
  // 解析 CLIENTID
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  // 跳过双引号
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(clientId, token, 149);
  clientId[149] = '\0';
  // 解析 USERNAME
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  // 跳过双引号
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(username, token, 69);
  username[69] = '\0';
  // 解析 PASSWORD
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  // 跳过双引号
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(password, token, 69);
  password[69] = '\0';
  // 解析 PREFIX
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma != NULL) return false;//最后一个参数
  // 跳过双引号
  else if(*token == '"') {
    // 跳过双引号
    token++;
    char* end = token + strlen(token);
    *(end - 1) = '\0';
  }
  strncpy(prefix, token, 31);
  prefix[31] = '\0';

  // 打印解析结果
  Serial.printf("%s:%s,%d,%s,%s,%s,%s\r\n", __func__, ip, *port, clientId, username, password, prefix);
  return true;
}

void saveMQTTConfig(char* ip, int port, char* clientId, char* username, char* password, char* prefix) {
  preferences.begin(NVS_MQTT_NAMESPACE, false);
  if (!preferences.getString("ip", "").equals(ip)) {
    preferences.putString("ip", ip);
  }
  if (preferences.getInt("port", 0) != port) {
    preferences.putInt("port", port);
  }
  if (!preferences.getString("clientId", "").equals(clientId)) {
    preferences.putString("clientId", clientId);
  }
  if (!preferences.getString("username", "").equals(username)) {
    preferences.putString("username", username);
  }
  if (!preferences.getString("password", "").equals(password)) {
    preferences.putString("password", password);
  }
  if (!preferences.getString("prefix", "").equals(prefix)) {
    preferences.putString("prefix", prefix);
  }
  preferences.end();

  // 更新MQTT配置
  strncpy(mqttConfig.ip, ip, 16);
  mqttConfig.ip[15] = '\0';
  mqttConfig.port = port;
  strncpy(mqttConfig.clientId, clientId, 150);
  mqttConfig.clientId[149] = '\0';
  strncpy(mqttConfig.username, username, 70);
  mqttConfig.username[69] = '\0';
  strncpy(mqttConfig.password, password, 70);
  mqttConfig.password[69] = '\0';
  strncpy(mqttConfig.prefix, prefix, 32);
  mqttConfig.prefix[31] = '\0';
}

void saveBleListConfig() {
  preferences.begin(NVS_BLE_NAMESPACE, false);
  if (preferences.getInt("count", 0) != bleCount) {
    preferences.putInt("count", bleCount);
  }
  String tmp = "";
  for (int i = 0; i < bleCount; ++i) {
    char key[16];
    snprintf(key, sizeof(key), "mac_%d", i);
    tmp = preferences.getString(key, "");
    if (!tmp.equals(bleDevice[i])) {
    preferences.putString(key, bleDevice[i]);
    }
  }
  preferences.end();
}

bool loadBleListConfig() {
  preferences.begin(NVS_BLE_NAMESPACE, true);
  bleCount = preferences.getInt("count", 0);
  for (int i = 0; i < bleCount; ++i) {
    char key[16];
    snprintf(key, sizeof(key), "mac_%d", i);
    String value = preferences.getString(key, "");
    if (value.length() > 0) {
      strncpy(bleDevice[i], value.c_str(), 17);
      bleDevice[i][17] = '\0';
    }
  }
  preferences.end();
  return true;
}

void sendBleListReport(int count) {
  MySerial.printf("+BLE_LST:%d", count);
  for (int i = 0; i < count; ++i) {
    if (bleDevice[i][0] != '\0') {
      MySerial.printf(",\"%s\"", bleDevice[i]);
    } else {
      MySerial.print(",\"\"");
    }
  }
  MySerial.println();
  MySerial.flush();
}

void WiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  switch (event) {
  case ARDUINO_EVENT_WIFI_STA_CONNECTED: {
    //禁用自动重连
    WiFi.setAutoReconnect(false);
    MySerial.println(F("WIFI CONNECTED"));
    // 保存系统配置
    saveSysConfig();
  }
  break;
  case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
  {
    MySerial.println(F("WIFI DISCONNECTED"));
    int errorCode = 5;
    switch (info.wifi_sta_disconnected.reason) {
    case WIFI_REASON_NO_AP_FOUND:
      errorCode = 3;
      break;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
      errorCode = 2;
      break;
    case WIFI_REASON_BEACON_TIMEOUT:
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
      errorCode = 1;
      break;
    case WIFI_REASON_CONNECTION_FAIL:
      errorCode = 4;
      break;
    default:
      errorCode = 5;
      break;
    }
    MySerial.printf("+CWJAP:%d\r\n", errorCode);
    MySerial.flush();
  }
  break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      MySerial.println(F("WIFI GOT IP"));
      break;
    default:
      break;
    }

  sendCWStateReport();// 获取当前 Wi-Fi 状态
}

void doSaveUartConfig(int baud, int dataBits, int stopBits, int parity, int addr) {
  // 保存UART配置
  saveUartConfig(baud, dataBits, stopBits, parity, addr);
  // 发送配置报告
  sendUartConfigReport(baud, dataBits, stopBits, parity, addr);
}

void saveUartConfig(int baud, int dataBits, int stopBits, int parity, int addr) {
  preferences.begin(NVS_UART_NAMESPACE, false);
  if (preferences.getInt("baud", 9600) != baud) {
    preferences.putInt("baud", baud);// 保存波特率
  }
  if (preferences.getInt("data_bits", 8) != dataBits) {
    preferences.putInt("data_bits", dataBits);// 保存数据位
  }
  if (preferences.getInt("stop_bits", 1) != stopBits) {
    preferences.putInt("stop_bits", stopBits);// 保存停止位
  }
  if (preferences.getInt("parity", 0) != parity) {
    preferences.putInt("parity", parity);// 保存校验位
  }
  if (preferences.getInt("addr", 1) != addr) {
    preferences.putInt("addr", addr);// 保存地址
  }
  preferences.end();
}

bool loadMQTTConfig(char* ip, int* port, char* clientId, char* username, char* password, char* prefix) {
  preferences.begin(NVS_MQTT_NAMESPACE, true);
  String savedIp = preferences.getString("ip", "");
  int savedPort = preferences.getInt("port", 0);
  String savedClientId = preferences.getString("clientId", "");
  String savedUsername = preferences.getString("username", "");
  String savedPassword = preferences.getString("password", "");
  String savedPrefix = preferences.getString("prefix", "");
  preferences.end();
  if (savedIp.length() == 0 || savedPort == 0 || savedClientId.length() == 0 || savedUsername.length() == 0 || savedPassword.length() == 0 || savedPrefix.length() == 0) {
    return false;
  }
  strncpy(ip, savedIp.c_str(), 16);
  ip[15] = '\0';
  *port = savedPort;
  strncpy(clientId, savedClientId.c_str(), 150);
  clientId[149] = '\0';
  strncpy(username, savedUsername.c_str(), 70);
  username[69] = '\0';
  strncpy(password, savedPassword.c_str(), 70);
  password[69] = '\0';
  strncpy(prefix, savedPrefix.c_str(), 32);
  prefix[31] = '\0';

  // 打印解析结果
  Serial.printf("%s:%s,%d,%s,%s,%s,%s\r\n", __func__, ip, *port, clientId, username, password, prefix);
  return true;
}

void sendMQTTConfigReport(char* ip, int port, char* clientId, char* username, char* password, char* prefix){
  MySerial.printf("+MQTT_DEF:\"%s\",%d,\"%s\",\"%s\",\"%s\",\"%s\"\r\n", ip, port, clientId, username, password, prefix);
  MySerial.flush();
}

bool loadUartConfig(int* baud, int* dataBits, int* stopBits, int* parity, int* addr) {
  preferences.begin(NVS_UART_NAMESPACE, true);
  *baud = preferences.getInt("baud", 9600);// 读取波特率
  *dataBits = preferences.getInt("data_bits", 8);// 读取数据位
  *stopBits = preferences.getInt("stop_bits", 1);// 读取停止位
  *parity = preferences.getInt("parity", 0);// 读取校验位
  *addr = preferences.getInt("addr", 1);// 读取地址
  preferences.end();
  
  // 打印解析结果
  Serial.printf("%s:%d,%d,%d,%d,%d\r\n", __func__, *baud, *dataBits, *stopBits, *parity, *addr);
  return true;
}

void sendUartConfigReport(int baud, int dataBits, int stopBits, int parity, int addr) {
  MySerial.printf("+UART_DEF:%d,%d,%d,%d,%d\r\n", baud, dataBits, stopBits, parity, addr);
  MySerial.flush();
}

void saveSysConfig() {
  preferences.begin(NVS_SYS_NAMESPACE, false);
  String tmp = "";
  tmp = preferences.getString("ssid", "");
  if (!tmp.equals(sysConfig.ssid)) {
    preferences.putString("ssid", sysConfig.ssid);
  }
  tmp = preferences.getString("pwd", "");
  if (!tmp.equals(sysConfig.pwd)) {
    preferences.putString("pwd", sysConfig.pwd);
  }
  preferences.end();
}

bool loadSysConfig() {
  preferences.begin(NVS_SYS_NAMESPACE, true);
  String savedSsid = preferences.getString("ssid", "");
  String savedPwd = preferences.getString("pwd", "");
  preferences.end();
  
  if (savedSsid.length() == 0) {
    return false;
  }
  
  strncpy(sysConfig.ssid, savedSsid.c_str(), 32);
  sysConfig.ssid[31] = '\0';
  strncpy(sysConfig.pwd, savedPwd.c_str(), 64);
  sysConfig.pwd[63] = '\0';
  
  // 打印解析结果
  Serial.printf("%s:%s,%s\r\n", __func__, sysConfig.ssid, sysConfig.pwd);
  return true;
}

bool parseNetConfigCommand(char* cmd, char* local_ip, char* gateway_ip, char* subnet_mask, char* dns_ip){
  char* token = cmd + strlen(AT_CMD_DEVICE_DEF); // skip "AT+DEVICE_DEF="
  // 解析 LOCAL_IP
  char* comma = strchr(token, ',');
  if (comma == NULL) return false;
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(local_ip, token, 15);
  local_ip[15] = '\0';
  // 解析 GATEWAY_IP
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(gateway_ip, token, 15);
  gateway_ip[15] = '\0';
  // 解析 SUBNET_MASK
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma == NULL) return false;
  else if(*token == '"') {
    // 跳过双引号
    token++;
    *(comma - 1) = '\0';
  }else {
    *comma = '\0';
  }
  strncpy(subnet_mask, token, 15);
  subnet_mask[15] = '\0';
  // 解析 DNS_IP
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma != NULL) return false;//最后一个参数
  else if(*token == '"') {
    // 跳过双引号
    token++;
    char* end = token + strlen(token);
    *(end - 1) = '\0';
  }
  strncpy(dns_ip, token, 15);
  dns_ip[15] = '\0';
  
  // 打印解析结果
  Serial.printf("%s:%s,%s,%s,%s\r\n", __func__, local_ip, gateway_ip, subnet_mask, dns_ip);
  return true;
}

void doSaveNetConfig(const char* local_ip, const char* gateway_ip, const char* subnet_mask, const char* dns_ip) {
  saveNetConfig(local_ip, gateway_ip, subnet_mask, dns_ip);
  sendNetConfigReport(local_ip, gateway_ip, subnet_mask, dns_ip);

  WiFi.disconnect();
  // 设置设备信息
  configStation();
  // 连接WiFi
  wifiConnect();
  // 重置WiFi检查次数
  deviceStatus.wifi_check_count = 0;
}

void saveNetConfig(const char* local_ip, const char* gateway_ip, const char* subnet_mask, const char* dns_ip){
  preferences.begin(NVS_NET_NAMESPACE, false);
  if (!preferences.getString("local_ip", "").equals(local_ip))
    netConfig.local_ip, preferences.putString("local_ip", local_ip);
    
  if (!preferences.getString("gateway_ip", "").equals(gateway_ip))
    netConfig.gateway_ip, preferences.putString("gateway_ip", gateway_ip);

  if (!preferences.getString("subnet_mask", "").equals(subnet_mask))
    netConfig.subnet_mask, preferences.putString("subnet_mask", subnet_mask);

  if (!preferences.getString("dns_ip", "").equals(dns_ip))
    netConfig.dns_ip, preferences.putString("dns_ip", dns_ip);
  preferences.end();

  strcpy(netConfig.local_ip, local_ip);
  strcpy(netConfig.gateway_ip, gateway_ip);
  strcpy(netConfig.subnet_mask, subnet_mask);
  strcpy(netConfig.dns_ip, dns_ip);
}

void sendNetConfigReport(const char* local_ip, const char* gateway_ip, const char* subnet_mask, const char* dns_ip){
  MySerial.printf("+DEVICE_DEF:\"%s\",\"%s\",\"%s\",\"%s\"\r\n", local_ip, gateway_ip, subnet_mask, dns_ip);
  MySerial.flush();
}

void loadNetConfig() {
  // 加载网络配置
  preferences.begin(NVS_NET_NAMESPACE, true);
  // 加载设备IP地址
  strncpy(netConfig.local_ip, preferences.getString("local_ip", "").c_str(), 16);
  netConfig.local_ip[15] = '\0';
  // 加载网关IP地址
  strncpy(netConfig.gateway_ip, preferences.getString("gateway_ip", "").c_str(), 16);
  netConfig.gateway_ip[15] = '\0';
  // 加载子网掩码
  strncpy(netConfig.subnet_mask, preferences.getString("subnet_mask", "").c_str(), 16);
  netConfig.subnet_mask[15] = '\0';
  // 加载DNS服务器IP地址
  strncpy(netConfig.dns_ip, preferences.getString("dns_ip", "").c_str(), 16);
  netConfig.dns_ip[15] = '\0';
  preferences.end();
  
  // 打印解析结果
  Serial.printf("%s:%s,%s,%s,%s\r\n", __func__, netConfig.local_ip, netConfig.gateway_ip, netConfig.subnet_mask, netConfig.dns_ip);

  // 加载AP配置
  // 获取设备名称
  getHostname(netConfig.ap_ssid);
  // 设置默认密码
  strcpy(netConfig.ap_pwd, "88888888");
  // 获取设备地址
  getMacAddress(netConfig.mac);
}


void configStation(){
  // 设置设备名称
  WiFi.hostname(netConfig.ap_ssid);
  // 配置静态IP地址
  if (strcmp(netConfig.local_ip, "") != 0 && strcmp(netConfig.gateway_ip, "") != 0 && strcmp(netConfig.subnet_mask, "") != 0 && strcmp(netConfig.dns_ip, "") != 0) {
    WiFi.config(IPAddress(netConfig.local_ip), IPAddress(netConfig.gateway_ip), IPAddress(netConfig.subnet_mask), IPAddress(netConfig.dns_ip));
  }
}

void wifiConnect() {
  // 如果WiFi已禁用，直接断开连接
  if (sysConfig.ssid[0] == '\0') {
    WiFi.disconnect();
    return;
  }
  // 连接WiFi
  WiFi.begin(sysConfig.ssid, strcmp(sysConfig.pwd, "") == 0 ? NULL : sysConfig.pwd);
}

void restore() {
  preferences.begin(NVS_SYS_NAMESPACE, false);
  preferences.clear();
  preferences.end();
  preferences.begin(NVS_NET_NAMESPACE, false);
  preferences.clear();
  preferences.end();
  preferences.begin(NVS_UART_NAMESPACE, false);
  preferences.clear();
  preferences.end();
  preferences.begin(NVS_BLE_NAMESPACE, false);
  preferences.clear();
  preferences.end();
  // 重启ESP32
  delay(1000);
  ESP.restart();
}

void sendCWJAPReport() {
  MySerial.printf("+CWJAP:\"%s\",\"%s\"\r\n", sysConfig.ssid, sysConfig.pwd);
  MySerial.flush();
}

void SendScanWiFiReport() {
  deviceStatus.wifi_scaning = true;
  int n = WiFi.scanNetworks();
  if (n == 0) {
    MySerial.println("OK");
  } else {
    uint8_t sum = 0;
    for (int i = 0; i < n; ++i) {
      // 过滤非ASCII字符
      if (containsNonASCII(WiFi.SSID(i).c_str())) {
        continue;
      }
      if (sum > 20) {
        // 最多扫描20个网络
        return;
      }
      
      char macStr[18];
      formatMacAddress(WiFi.BSSID(i), macStr);
      int ecn = getEcnValue(WiFi.encryptionType(i));
      MySerial.printf("+CWLAP:(%d,\"%s\",%d,\"%s\",%d,0,0,\"\",\"\",\"\",0)\r\n",
                    ecn,
                    WiFi.SSID(i).c_str(),
                    WiFi.RSSI(i),
                    macStr,
                    WiFi.channel(i));
      MySerial.flush();
      sum++;
    }
    MySerial.println("OK");
  }
  WiFi.scanDelete();
  deviceStatus.wifi_scaning = false;
}

void ScanWiFiHandler(char* content, int size) {
  deviceStatus.wifi_scaning = true;
  
  // 使用单字符键名：e=ecn, s=ssid, r=rssi, m=mac, c=ch
  int offset = snprintf(content, size, "{\"code\":0,\"msg\":\"OK\",\"data\":[");
  
  int n = WiFi.scanNetworks();
  uint8_t sum = 0;
  
  if (n > 0) {
    for (int i = 0; i < n; ++i) {
      // 过滤非ASCII字符
      if (containsNonASCII(WiFi.SSID(i).c_str())) {
        continue;
      }
      // 最多扫描12个网络
      if (sum >= 12) {
        break; 
      }
      
      char macStr[18];
      formatMacAddress(WiFi.BSSID(i), macStr);
      int ecn = getEcnValue(WiFi.encryptionType(i));
      
      // 如果不是第一个元素，先追加逗号
      if (sum > 0) {
        offset += snprintf(content + offset, size - offset, ",");
      }
      
      // 拼接单个网络对象的 JSON（使用单字符键名）
      offset += snprintf(content + offset, size - offset, 
                         "{\"e\":%d,\"s\":\"%s\",\"r\":%d,\"m\":\"%s\",\"c\":%d}", 
                         ecn, 
                         WiFi.SSID(i).c_str(), 
                         WiFi.RSSI(i), 
                         macStr, 
                         WiFi.channel(i));
      
      sum++;
    }
  }
  
  // 闭合 data 数组和 JSON 对象
  snprintf(content + offset, size - offset, "]}");
  
  WiFi.scanDelete();
  deviceStatus.wifi_scaning = false;
}

void DoBLEScan(int duration) {
  deviceStatus.ble_scaning = true;
  pBLEScan->stop();
  delay(10);
  // 设置扫描回调函数
  pBLEScan->setAdvertisedDeviceCallbacks(&bleScanCallback);
  pBLEScan->start(duration, false);

  // 等待扫描完成
  MySerial.println("+BLESCANDONE");
  deviceStatus.ble_scaning = false;
}

void disableWiFi() {
  // 禁用WiFi连接
  sysConfig.ssid[0] = '\0';
  sysConfig.pwd[0] = '\0';
  // 保存系统配置
  saveSysConfig();
  // 断开WiFi连接
  WiFi.disconnect();
  MySerial.println(F("OK"));
}

void DoWiFiConnect(const char* ssid, const char* pwd) {
  if (strlen(ssid) == 0) {
    MySerial.println("ERROR");
    return;
  }

  strncpy(sysConfig.ssid, ssid, sizeof(sysConfig.ssid) - 1);
  sysConfig.ssid[sizeof(sysConfig.ssid) - 1] = '\0';
  strncpy(sysConfig.pwd, pwd, sizeof(sysConfig.pwd) - 1);
  sysConfig.pwd[sizeof(sysConfig.pwd) - 1] = '\0';

  // 设置设备信息
  configStation();
  // 连接WiFi
  wifiConnect();
  // 重置WiFi检查次数
  deviceStatus.wifi_check_count = 0;
  MySerial.println("OK");

  Serial.print("connect ssid: ");
  Serial.print(sysConfig.ssid);
  Serial.print(" pwd: ");
  Serial.println(sysConfig.pwd);
}


bool parseVersionCommand(char* cmd) {
  char* token = cmd + strlen(AT_CMD_VERSION); // skip "AT+VERSION="
  // 解析 type
  char* comma = strchr(token, ',');
  if (comma == NULL) return false;
  uint8_t type = atoi(token);
  // 解析 version
  token = comma + 1;
  comma = strchr(token, ',');
  if (comma != NULL) return false;//最后一个参数
  switch (type) {
    case 0:
      sysConfig.screen_version = atoi(token);
      break;
    case 1:
      sysConfig.system_version = atoi(token);
      break;
    case 2:
      sysConfig.network_version = atoi(token);
      break;
    default:
      return false;
      break;
  }
  
  // 打印解析结果
  Serial.printf("%s:%d,%d,%d\r\n", __func__, sysConfig.screen_version, sysConfig.system_version, sysConfig.network_version);
  
  return true;
}

void sendVersionReport() {
  MySerial.printf("+VERSION:%d,%d,%d\r\n", sysConfig.screen_version, sysConfig.system_version, sysConfig.network_version);
  MySerial.flush();
}

void processCommand(char* cmd) {
  // 打印命令
  // Serial.println(cmd);

  if (strcmp(cmd, AT_CMD_AT) == 0) {
    //测试
    MySerial.println(F("OK"));
  } else if (strcmp(cmd, AT_CMD_RESTART) == 0) {
    MySerial.println(F("OK"));
    // 重启ESP32
    delay(1000);
    ESP.restart();
  } else if (strcmp(cmd, AT_CMD_CWLWAP) == 0) {
    // 获取WiFi列表
    SendScanWiFiReport();
  } else if (strcmp(cmd, AT_CMD_CWQAP) == 0) {
    // 断开与AP的连接
    disableWiFi();
  } else if (strncmp(cmd, AT_CMD_CWJAP, strlen(AT_CMD_CWJAP)) == 0) {
    //连接WiFi
    char ssid[33];
    char pwd[65];
    
    if (parseWiFiCommand(cmd, ssid, pwd)) {
      DoWiFiConnect(ssid, pwd);
    } else {
      // 连接WiFi错误
      MySerial.println(F("ERROR"));
    }
  } else if (strcmp(cmd, AT_CMD_CWJAP_GET) == 0) {
    // 获取连接WiFi信息
    sendCWJAPReport();
  } else if (strncmp(cmd, AT_CMD_BLE_SCAN, strlen(AT_CMD_BLE_SCAN)) == 0) {
    //扫描BLE
    int mode = 0;
    int duration = 0;
    
    if (parseBLECommand(cmd, &mode, &duration,&filter_type,filter_param)) {
      DoBLEScan(duration);
    } else {
      // BLE扫描错误
      MySerial.println(F("ERROR"));
    }
  } else if (strncmp(cmd, AT_CMD_BLE_LST, strlen(AT_CMD_BLE_LST)) == 0) {
    //保存BLE列表
    int count = 0;
    if (parseBleListCommand(cmd, &count)) {
      bleCount = count;
      saveBleListConfig();
      sendBleListReport(count);
    } else {
      // BLE列表错误
      MySerial.println(F("ERROR"));
    }
  } else if (strcmp(cmd, AT_CMD_BLE_LST_GET) == 0) {
    // 获取BLE列表
    sendBleListReport(bleCount);
  } else if (strncmp(cmd, AT_CMD_UART_DEF, strlen(AT_CMD_UART_DEF)) == 0) {
    //设置串口参数
    int baud = 0;
    int dataBits = 0;
    int stopBits = 0;
    int parity = 0;
    int addr = 0;

    if (parseUartConfigCommand(cmd, &baud, &dataBits, &stopBits, &parity, &addr)) {
      saveUartConfig(baud, dataBits, stopBits, parity, addr);
      uartConfig.baud = baud;
      uartConfig.dataBits = dataBits;
      uartConfig.stopBits = stopBits;
      uartConfig.parity = parity;
      uartConfig.addr = addr;
      sendUartConfigReport(uartConfig.baud, uartConfig.dataBits, uartConfig.stopBits, uartConfig.parity, uartConfig.addr);
    } else {
      // 串口配置错误
      MySerial.println(F("ERROR"));
    }
  } else if (strcmp(cmd, AT_CMD_UART_DEF_GET) == 0) {
    // 获取串口参数
    sendUartConfigReport(uartConfig.baud, uartConfig.dataBits, uartConfig.stopBits, uartConfig.parity, uartConfig.addr);
  } else if (strcmp(cmd, AT_CMD_CWSTATE_GET) == 0) {
    // 获取WiFi状态
    sendCWStateReport();
  } else if (strncmp(cmd, AT_CMD_SENSOR, strlen(AT_CMD_SENSOR)) == 0) {
    // 传感器数据
    parseSensorCommand(cmd, &sensorData);
  } else if (strncmp(cmd, AT_CMD_MQTT_DEF, strlen(AT_CMD_MQTT_DEF)) == 0) {
    // MQTT服务配置
    char ip[16];
    int port = 0;
    char clientId[150];
    char username[70];
    char password[70];
    char prefix[32];
    if (parseMQTTCommand(cmd, ip, &port, clientId, username, password, prefix)) {
      saveMQTTConfig(ip, port, clientId, username, password, prefix);
      sendMQTTConfigReport(ip, port, clientId, username, password, prefix);
      // 重新连接MQTT服务器
      MQTTSubClientDisconnect();
    } else {
      // MQTT配置错误
      MySerial.println(F("ERROR"));
    }
  } else if (strcmp(cmd, AT_CMD_MQTT_DEF_GET) == 0) {
    // 获取MQTT参数
    sendMQTTConfigReport(mqttConfig.ip, mqttConfig.port, mqttConfig.clientId, mqttConfig.username, mqttConfig.password, mqttConfig.prefix);
  } else if (strncmp(cmd, AT_CMD_DEVICE_DEF, strlen(AT_CMD_DEVICE_DEF)) == 0) {
    // 网络配置
    char local_ip[16];
    char gateway_ip[16];
    char subnet_mask[16];
    char dns_ip[16];
    if (parseNetConfigCommand(cmd, local_ip, gateway_ip, subnet_mask, dns_ip)) {
      doSaveNetConfig(local_ip, gateway_ip, subnet_mask, dns_ip);
    } else {
      // 网络配置错误
      MySerial.println(F("ERROR"));
    }

   } else if (strcmp(cmd, AT_CMD_DEVICE_DEF_GET) == 0) {
    // 获取设备参数
    sendNetConfigReport(netConfig.local_ip, netConfig.gateway_ip, netConfig.subnet_mask, netConfig.dns_ip);
  } else if (strncmp(cmd, AT_CMD_VERSION, strlen(AT_CMD_VERSION)) == 0) {
    // 设置版本
    if (parseVersionCommand(cmd)) {
      sendVersionReport();
    } else {
      // 版本配置错误
      MySerial.println(F("ERROR"));
    }
   } else if (strcmp(cmd, AT_CMD_VERSION_GET) == 0) {
    // 获取版本
    sendVersionReport();
   } else {
    // 无效指令
    Serial.print(F("ERROR:"));
    Serial.println(cmd);
    return;
  }
}

// DebugSerial任务函数，用于处理串口输入并将命令发送到队列
void DebugSerialTask(void* pvParameters) {
  char localBuffer[SERIAL_BUFFER_SIZE];
  int localIndex = 0;
  CommandMessage msg;

  while (true) {
    while (Serial.available() > 0) {
      char c = Serial.read();

      if (c == '\r') {
        continue;
      }

      if (c == '\n') {
        if (localIndex > 0) {
          localBuffer[localIndex] = '\0';
          strncpy(msg.cmd, localBuffer, SERIAL_BUFFER_SIZE);
          if (commandQueue != NULL) {
            if (xQueueSend(commandQueue, &msg, 0) != pdTRUE) {
              Serial.println("ERROR: queue full");
            }
          }
          localIndex = 0;
        }
      } else {
        if (localIndex < SERIAL_BUFFER_SIZE - 1) {
          localBuffer[localIndex++] = c;
        } else {
          localIndex = 0;
        }
      }
    }

    delay(10);
  }
}

// MySerial任务函数，用于处理MySerial输入并将命令发送到队列
void MySerialTask(void* pvParameters) {
  char localBuffer[SERIAL_BUFFER_SIZE];
  int localIndex = 0;
  CommandMessage msg;

  while (true) {
    while (MySerial.available() > 0) {
      char c = MySerial.read();

      if (c == '\r') {
        continue;
      }

      if (c == '\n') {
        if (localIndex > 0) {
          localBuffer[localIndex] = '\0';
          strncpy(msg.cmd, localBuffer, SERIAL_BUFFER_SIZE);
          if (commandQueue != NULL) {
            if (xQueueSend(commandQueue, &msg, 0) != pdTRUE) {
              Serial.println("ERROR: queue full");
            }
          }
          localIndex = 0;
        }
      } else {
        if (localIndex < SERIAL_BUFFER_SIZE - 1) {
          localBuffer[localIndex++] = c;
        } else {
          localIndex = 0;
        }
      }
    }

    delay(10);
  }
}

// BLE传感器任务函数，用于处理传感器数据
void BLESensorTask(void* pvParameters) {
  while (true) {
    delay(5000);// 每5秒处理一次传感器数据
    // 如果正在扫描BLE设备，则跳过本次循环
    if (deviceStatus.ble_scaning) {
      continue;
    }
    // 如果有配置BLE传感器，则开始扫描
    else if (bleCount > 0) {
      pBLEScan->setAdvertisedDeviceCallbacks(&bleSensorCallback);
      pBLEScan->start(5, false); // 开始扫描5秒
    }
    sendBleSensorReport();
  }
}

// Modbus TCP任务函数，用于处理Modbus TCP连接
void ModbusServerTask(void *pvParameters) {
  ModbusServerStart();
  while (true) {
    ModbusServerHandler();
  }
}

// HTTP任务函数，用于处理HTTP连接
void HttpServerTask(void *pvParameters) {
  HttpServerStart();
  while (true) {
    HttpServerHandler();
  }
}

// MQTT任务函数，用于处理MQTT连接
void MQTTSubClientTask(void *pvParameters) {
  MQTTSubClientStart();
  while (true) {
    MQTTSubClientHandler();
  }
}

// 命令任务函数，用于从队列中接收命令并处理
void CommandTask(void* pvParameters) {
  CommandMessage msg;
  while (true) {
    if (xQueueReceive(commandQueue, &msg, portMAX_DELAY) == pdTRUE) {
      processCommand(msg.cmd);
    }
  }
}

// 网络任务函数，用于处理网络状态检查
void NetworkTask(void* pvParameters) {
  // 上报WiFi状态
  sendCWStateReport();
  while (true) {
    // 未连接WiFi，每10秒检查一次网络状态
    delay(10000);
    if(WiFi.status() != WL_CONNECTED) {
      if(deviceStatus.wifi_scaning) {
        continue;
      } else if(deviceStatus.wifi_check_count >= 4) {
        // 连接失败超过4次，认为连接失败
        continue;
      }
      // 设置设备信息
      configStation();
      // 连接WiFi
      wifiConnect();
      deviceStatus.wifi_check_count++;
    }
  }
}

// 其他任务函数，用于处理其他任务，如关闭AP模式
void MiscTask(void* pvParameters) {
#if WIFI_AP_ENABLE == 1
  delay(10 * 60 * 1000); // 10分钟后关闭AP模式
  // 切换到STA模式
  WiFi.mode(WIFI_STA);
  // 设置设备信息
  configStation();
  // 连接WiFi
  wifiConnect();
  // 重置WiFi检查次数
  deviceStatus.wifi_check_count = 0;
  // 删除HTTP任务
  vTaskDelete(taskHandles.httpServerTaskHandle);
  taskHandles.httpServerTaskHandle = NULL;
#endif

  while (true) {
    delay(10 * 60 * 1000);// 连接失败后每10分钟检查一次网络状态
    // 重置WiFi检查次数
    deviceStatus.wifi_check_count = 0;
  }
}

// 获取符合 ESP-AT 协议规范的 Wi-Fi 状态码 (0-4)
uint8_t getATCWState() {
    wl_status_t status = WiFi.status();
    
    // 1. 处理“已连接”状态（需要进一步判断 IP）
    if (status == WL_CONNECTED) {
        // 直接获取底层 IP 的原始 32 位数值，避免 String 内存开销
        uint32_t ipRaw = WiFi.localIP(); 
        
        // 如果 IP 不为 0，说明已获取到 IPv4 地址 -> 状态 2
        if (ipRaw != 0) {
            return CW_STATE_CONNECTED_WITH_IP; 
        }
        // IP 为 0，说明已连接上 AP 但尚未获取 IP -> 状态 1
        return CW_STATE_CONNECTED; 
    }
    
    // 2. 处理“未初始化/空闲”状态 -> 状态 0
    if (status == WL_IDLE_STATUS) {
        return CW_STATE_IDLE; 
    }
    
    // 3. 处理“正在连接”状态 -> 状态 3
    // 底层枚举中没有 WL_CONNECTING，WL_SCAN_COMPLETED 代表扫描完成准备连接
    if (status == WL_SCAN_COMPLETED) {
        return CW_STATE_SCAN_COMPLETED; 
    }
    
    // 4. 处理“断开/失败”状态 -> 状态 4
    // 根据底层枚举，精确匹配所有断开或失败的情况
    if (status == WL_DISCONNECTED || 
        status == WL_CONNECTION_LOST || 
        status == WL_CONNECT_FAILED || 
        status == WL_NO_SSID_AVAIL) {
        return CW_STATE_DISCONNECTED; 
    }
    
    // 兜底：对于其他未知状态（如 WL_NO_SHIELD, WL_STOPPED），默认归类为断开状态
    return CW_STATE_DISCONNECTED; 
}

void sendCWStateReport() {
  // wifi状态
  uint8_t cwState = getATCWState();
  MySerial.printf("+CWSTATE:%d,\"%s\",%d,\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"\r\n",
                  cwState,
                  WiFi.SSID().c_str(),
                  WiFi.RSSI(),
                  WiFi.localIP().toString().c_str(),
                  WiFi.gatewayIP().toString().c_str(),
                  WiFi.subnetMask().toString().c_str(),
                  netConfig.mac,
                  WiFi.dnsIP().toString().c_str()
                );
  MySerial.flush();
}

int findBleDevice(const char* addr) {
  for (int i = 0; i < bleCount; ++i) {
    if (bleDevice[i][0] != '\0' && strcmp(bleDevice[i], addr) == 0) {
      return i;// 找到匹配的设备，返回索引
    }
  }
  return -1; // 未找到匹配的设备，返回-1
}

int sendBleSensorReport() {
  uint64_t timestamp = millis();
  MySerial.flush();

  for (int i = 0; i < MAX_BLE_ADDRESSES; i++) {
    // 未选择的设备默认值为0
    if(i >= bleCount && bleSensorData[i].hum != 0) {
      bleSensorData[i].temp = 0;
      bleSensorData[i].hum = 0;
    }else if(timestamp - bleSensorData[i].timestamp >= 60000 && bleSensorData[i].hum != 0) {
      //60秒内未扫描到设备，认为设备掉线
      bleSensorData[i].temp = 0;
      bleSensorData[i].hum = 0;
    }
  }

  // 更新WiFi状态
  sensorData.wifi_status = getATCWState();
  // 更新WiFi信号强度
  sensorData.wifi_rssi = abs(WiFi.RSSI());
  // 发送BLE传感器数据
  MySerial.printf("+BLE_SENSOR:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n", bleCount, bleSensorData[0].temp, bleSensorData[0].hum, bleSensorData[1].temp, bleSensorData[1].hum, bleSensorData[2].temp, bleSensorData[2].hum, bleSensorData[3].temp, bleSensorData[3].hum, bleSensorData[4].temp, bleSensorData[4].hum, bleSensorData[5].temp, bleSensorData[5].hum, bleSensorData[6].temp, bleSensorData[6].hum, bleSensorData[7].temp, bleSensorData[7].hum, bleSensorData[8].temp, bleSensorData[8].hum, bleSensorData[9].temp, bleSensorData[9].hum, sensorData.wifi_status, sensorData.wifi_rssi);
  MySerial.flush();
  return bleCount;
}

bool containsNonASCII(const char* ssid) {
  if (ssid == NULL) {
    return false;
  }
  for (int i = 0; ssid[i] != '\0'; i++) {
    if (ssid[i] < 0x20 || ssid[i] > 0x7E) {
      return true;
    }
  }
  return false;
}
void getMacAddress(char *macStr) {
  uint64_t chipId = ESP.getEfuseMac();
  // 将 64位整数按字节拆分，并强制按照网络标准的大端序（从高位到低位）格式化输出
  sprintf(macStr, "%02X:%02X:%02X:%02X:%02X:%02X",
           (uint8_t)(chipId), // 最低位字节对应 MAC 地址的第一个字节
           (uint8_t)(chipId >> 8),
           (uint8_t)(chipId >> 16),
           (uint8_t)(chipId >> 24),
           (uint8_t)(chipId >> 32),
           (uint8_t)(chipId >> 40)); // 最高位字节对应 MAC 地址的最后一个字节
}
void getHostname(char *hostnameStr) {
  uint64_t chipId = ESP.getEfuseMac();
  // 将 64位整数按字节拆分，并强制按照网络标准的大端序（从高位到低位）格式化输出
  sprintf(hostnameStr, "%02X%02X%02X%02X%02X%02X",
           (uint8_t)(chipId), // 最低位字节对应 MAC 地址的第一个字节
           (uint8_t)(chipId >> 8),
           (uint8_t)(chipId >> 16),
           (uint8_t)(chipId >> 24),
           (uint8_t)(chipId >> 32),
           (uint8_t)(chipId >> 40)); // 最高位字节对应 MAC 地址的最后一个字节
}
void setupEntry() {
  // 初始化串口
  Serial.begin(115200U);
  #if IS_DEBUG_ENV
  // 调试串口
  MySerial.begin(115200U);
  #else
  // 串口1
  MySerial.begin(115200U, SERIAL_8N1, 6, 7); // RX, TX
  #endif


  Serial.print("Core Version: "); 
  Serial.println(ESP_ARDUINO_VERSION_STR);// 打印 Arduino Core 版本
  Serial.print("IDF Version: ");
  Serial.println(esp_get_idf_version());// 打印 ESP-IDF 版本
  Serial.print("Chip ID: ");
  Serial.println(ESP.getEfuseMac());
  Serial.print("Chip Model: ");
  Serial.println(ESP.getChipModel());
  Serial.print("Build date: ");
  Serial.println(__DATE__);
  Serial.print("Build time: ");
  Serial.println(__TIME__);

  MySerial.println("ready");

  // 加载网络配置
  loadNetConfig();
  // 加载系统配置
  loadSysConfig();
  // 加载UART配置
  int baud = 0;
  int dataBits = 0;
  int stopBits = 0;
  int parity = 0;
  int addr = 0;
  if (loadUartConfig(&baud, &dataBits, &stopBits, &parity, &addr)) {
    uartConfig.baud = baud;
    uartConfig.dataBits = dataBits;
    uartConfig.stopBits = stopBits;
    uartConfig.parity = parity;
    uartConfig.addr = addr;
    sendUartConfigReport(uartConfig.baud, uartConfig.dataBits, uartConfig.stopBits, uartConfig.parity, uartConfig.addr);
  }
  // 加载BLE列表配置
  if (loadBleListConfig()) {
    sendBleListReport(bleCount);
  }

  // 初始化WiFi 设备
  WiFi.disconnect();
  WiFi.setSleep(false);
  // 设置WiFi模式为STA
  WiFi.mode(WIFI_STA);
  // 禁用自动重连
  WiFi.setAutoReconnect(false);
  WiFi.onEvent(WiFiEvent);
  // 设置设备信息
  configStation();
  // 连接WiFi
  wifiConnect();
  // 重置WiFi检查次数
  deviceStatus.wifi_check_count = 0;

#if WIFI_AP_ENABLE == 1
  // 创建AP模式
  WiFi.AP.create(netConfig.ap_ssid, netConfig.ap_pwd);
  // 启动AP模式
  WiFi.AP.begin();
#endif

  // 初始化BLE设备
  BLEDevice::init(netConfig.ap_ssid);
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(&bleScanCallback);
  pBLEScan->setActiveScan(true);
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(99);
  
  // 创建命令队列
  commandQueue = xQueueCreate(COMMAND_QUEUE_SIZE, sizeof(CommandMessage));
  if (commandQueue == NULL) {
    Serial.println("ERROR: queue create failed");
  } else {
    // 创建任务
    // 调试串口任务
    xTaskCreate(DebugSerialTask, "DebugSerial", 4096, NULL, 1, &taskHandles.debugSerialTaskHandle);
    // 串口任务
    xTaskCreate(MySerialTask, "MySerial", 4096, NULL, 1, &taskHandles.mySerialTaskHandle);
    // BLE任务
    xTaskCreate(BLESensorTask, "BLESensor", 4096, NULL, 1, &taskHandles.bleTaskHandle);
    // Modbus任务
    // xTaskCreate(ModbusServerTask, "ModbusServer", 4096, NULL, 1, &taskHandles.modbusTaskHandle);
    // HTTP任务
    // xTaskCreate(HttpServerTask, "HttpServer", 8192, NULL, 1, &taskHandles.httpServerTaskHandle);
    // MQTT任务
    if(loadMQTTConfig(mqttConfig.ip, &mqttConfig.port, mqttConfig.clientId, mqttConfig.username, mqttConfig.password, mqttConfig.prefix)) {
      xTaskCreate(MQTTSubClientTask, "MQTTSubClient", 8192, NULL, 1, &taskHandles.mqttTaskHandle);
    }
    // 命令任务
    xTaskCreate(CommandTask, "Command", 4096, NULL, 1, &taskHandles.commandTaskHandle);
    // 网络任务
    xTaskCreate(NetworkTask, "Network", 2048, NULL, 1, &taskHandles.networkTaskHandle);
    // 其他任务
    xTaskCreate(MiscTask, "Misc", 2048, NULL, 1, &taskHandles.miscTaskHandle);
  }
}

void loopEntry() {
  taskYIELD();
}
