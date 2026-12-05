#pragma once

constexpr char WIFI_SSID[] = "WIFI_ADI";
constexpr char WIFI_PASSWORD[] = "WIFI_SIFRESI";
constexpr char WIFI_FALLBACK_SSID[] = "YOUR_SECOND_WIFI";
constexpr char WIFI_FALLBACK_PASSWORD[] = "YOUR_SECOND_WIFI_PASSWORD";


// v2.5 Wi-Fi firmware update (ArduinoOTA); tools/ota_upload.py reads it from here.
constexpr char OTA_PASSWORD[] = "OTA_SIFRESI";

// Optional: fixed IP on the primary network (otherwise DHCP).
// #define WIFI_STATIC_IP IPAddress(192, 168, 1, 50)
// #define WIFI_GATEWAY   IPAddress(192, 168, 1, 1)
// #define WIFI_SUBNET    IPAddress(255, 255, 255, 0)
// #define WIFI_DNS       IPAddress(192, 168, 1, 1)
