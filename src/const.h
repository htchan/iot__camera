#ifndef CONST_H
#define CONST_H

#include <string>
#include <WiFi.h>

std::string uint32ToHex(uint32_t value);

const std::string DEVICE_NAME_VIEW = "Camera";
const std::string DEVICE_NAME = "camera";
const std::string DEVICE_ID = DEVICE_NAME + "-" + uint32ToHex(ESP.getEfuseMac());
const std::string DEVICE_PAYLOAD =
    R"({
    "identifiers":[")" +
    DEVICE_ID + R"("],
    "name":")" +
    DEVICE_NAME_VIEW + R"(",
    "model":"D1 Mini",
    "manufacturer":"Espressif"
})";

const std::string STATE_TOPIC = "/state";
const std::string COMMAND_TOPIC = "/command";
const std::string DISCOVERY_TOPIC = "/config";

#define LOOP_INTERVAL_MS 100

// Static name metadata for the camera image (not dynamic, defined in const)
const std::string CAMERA_IMAGE_NAME = DEVICE_NAME;

// NTP server and refresh interval for the dynamic EXIF datetime metadata
const char *NTP_SERVER = "pool.ntp.org";
const unsigned long NTP_REFRESH_INTERVAL_MS = 24UL * 60UL * 60UL * 1000UL; // 24 hours

// Timezone used to render the EXIF datetime string (applied via TZ before localtime())
const char *EXIF_TIMEZONE = "Asia/Hong_Kong";

#endif