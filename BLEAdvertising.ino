#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLEAdvertising.h>

// 自定义服务 UUID（可以使用在线工具生成，如 uuidgenerator.net）
#define SERVICE_UUID "0000ffe0-1fb5-459e-8fcc-c5c9c331914b"

void setup() {
  // 初始化串口，方便查看日志
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== ESP32-C3 BLE 广播启动 ===");

  // 1. 初始化 BLE 设备并设置广播名称
  BLEDevice::init("ESP32-C3-BLE");

  // 2. 创建 BLE 服务端
  BLEServer *pServer = BLEDevice::createServer();

  // 3. 创建服务（可选，如果只需要纯广播可以不创建服务，但通常为了被扫描识别会加上）
  BLEService *pService = pServer->createService(SERVICE_UUID);
  pService->start();

  // 4. 获取广播对象并配置广播数据
  BLEAdvertising *pAdvertising = pServer->getAdvertising();
  
  // 将服务 UUID 加入到广播包中，方便手机 App 过滤识别
  pAdvertising->addServiceUUID(SERVICE_UUID);
  
  // 设置广播为可连接模式（如果只做纯信标广播，可以设置为不可连接以省电）
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);  // 设置最小广播间隔
  pAdvertising->setMaxPreferred(0x12);  // 设置最大广播间隔

  // 5. 开始广播
  pAdvertising->start();
  Serial.println("BLE 广播中... 请使用 nRF Connect 等软件扫描");
}

void loop() {
  // 广播在后台运行，主循环可以处理其他逻辑
  delay(2000);
}