#include "task.h"
#include <time.h>
#include <stdlib.h>
#include <string.h>

CameraTask::CameraTask(PubSubClient *cli) : Task(
                                                cli,
                                                {{CAMERA_ENABLED_ENTITY + COMMAND_TOPIC, [this](std::string msg)
                                                  { handleEnableCommand(msg); }},
                                                 {CAMERA_H_FLIP_ENTITY + COMMAND_TOPIC, [this](std::string msg)
                                                  { handleHFlipCommand(msg); }},
                                                 {CAMERA_V_FLIP_ENTITY + COMMAND_TOPIC, [this](std::string msg)
                                                  { handleVFlipCommand(msg); }},
                                                 {CAMERA_FPS_ENTITY + STATE_TOPIC, [this](std::string msg)
                                                  { handleFpsCommand(msg); }}}) {};

void CameraTask::setup()
{
    // setup camera config
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_JPEG;
    config.frame_size = FRAMESIZE_VGA;
    config.jpeg_quality = 10;
    config.fb_count = 1;

    // optionally power down the sensor if PWDN is defined in your config
    if (config.pin_pwdn >= 0)
    {
        pinMode(config.pin_pwdn, OUTPUT);
        digitalWrite(config.pin_pwdn, HIGH); // HIGH usually = power down
    }

    // setup ntp time source for dynamic exif datetime metadata
    configTime(0, 0, NTP_SERVER);
    // configure the timezone for localtime() so the EXIF datetime string is rendered in EXIF_TIMEZONE
    setenv("TZ", EXIF_TIMEZONE, 1);
    tzset();
}

void CameraTask::loop(unsigned long *ms)
{
    // periodically refresh the NTP time source so the EXIF datetime stays in sync
    if (millis() - lastNtpRefreshAt >= NTP_REFRESH_INTERVAL_MS)
    {
        configTime(0, 0, NTP_SERVER);
        lastNtpRefreshAt = millis();
    }
    if (isSameInterval(*ms, lastImagePublishAt, periodMs) || !enabled)
    {
        return;
    }
    publishImage();
    lastImagePublishAt = *ms;
}

void CameraTask::cleanup()
{
    stopCamera();
}

void CameraTask::publishDiscovery()
{
    Task::publish((CAMERA_ENABLED_ENTITY + DISCOVERY_TOPIC), CAMERA_ENABLED_DISCOVERY_PAYLOAD);
    Task::publish((CAMERA_H_FLIP_ENTITY + DISCOVERY_TOPIC), CAMERA_H_FLIP_DISCOVERY_PAYLOAD);
    Task::publish((CAMERA_V_FLIP_ENTITY + DISCOVERY_TOPIC), CAMERA_V_FLIP_DISCOVERY_PAYLOAD);
    Task::publish((CAMERA_IMAGE_ENTITY + DISCOVERY_TOPIC), CAMERA_IMAGE_DISCOVERY_PAYLOAD);
    Task::publish((CAMERA_FPS_ENTITY + DISCOVERY_TOPIC), CAMERA_FPS_DISCOVERY_PAYLOAD);
}

void CameraTask::stopCamera()
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb)
    {
        esp_camera_fb_return(fb);
        fb = NULL;
    }

    esp_camera_deinit();

    // optionally power down the sensor if PWDN is defined in your config
    if (config.pin_pwdn >= 0)
    {
        digitalWrite(config.pin_pwdn, HIGH); // HIGH usually = power down
    }

    enabled = false;
    Task::publish((CAMERA_IMAGE_ENTITY + STATE_TOPIC), ""); // clear image state
}

void CameraTask::startCamera()
{
    // optionally power down the sensor if PWDN is defined in your config
    if (config.pin_pwdn >= 0)
        digitalWrite(config.pin_pwdn, LOW); // HIGH usually = power down

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK)
        return;

    enabled = true;
    applyFlipSettings();
    publishImage();
}

// Usage: if (hasSignificantChange(fb->buf, prev_fb->buf, fb->len)) { publish... }

std::string CameraTask::getExifDateTime()
{
    time_t now = time(nullptr);
    if (now == (time_t)-1)
    {
        return std::string(); // no time source available: leave the datetime empty
    }

    struct tm *tmInfo = localtime(&now);
    if (tmInfo == NULL)
    {
        return std::string(); // no time source available: leave the datetime empty
    }

    char exifTime[20];
    snprintf(exifTime, sizeof(exifTime), "%04d:%02d:%02d %02d:%02d:%02d", tmInfo->tm_year + 1900, tmInfo->tm_mon + 1, tmInfo->tm_mday, tmInfo->tm_hour, tmInfo->tm_min, tmInfo->tm_sec);

    return std::string(exifTime);
}

std::string CameraTask::buildExifApp1Segment(const std::string &imageName, const std::string &dateTimeOriginal, const std::string &dateTimeDigitized)
{
    std::string seg;
    auto put16 = [&seg](unsigned int v)
    { seg.push_back(((v >> 8) & 0xFF)); seg.push_back((v & 0xFF)); };
    auto put32 = [&seg](unsigned int v)
    { for (int i = 3; i >= 0; i--) { seg.push_back(((v >> (8 * i)) & 0xFF)); } };

    // TIFF header (big endian): "MM", magic 42, offset of IFD0 = 8
    seg.push_back(0x4D);
    seg.push_back(0x4D);
    put16(42);
    put32(8);

    // datetime values are only included when available
    bool hasDateTimeOriginal = !dateTimeOriginal.empty();
    bool hasDateTimeDigitized = !dateTimeDigitized.empty();
    bool hasDateTime = hasDateTimeOriginal || hasDateTimeDigitized;

    // IFD0: entries = ImageDescription (+ ExifIFDPointer when the Exif IFD exists)
    unsigned int ifd0Offset = 8;
    unsigned int ifd0EntryCount = 1;
    if (hasDateTime)
    {
        ifd0EntryCount++;
    }
    unsigned int ifd0Size = 2 + (ifd0EntryCount * 12) + 4;
    unsigned int exifIfdOffset = ifd0Offset + ifd0Size; // only valid when hasDateTime

    // Exif IFD: one entry per available datetime (DateTimeOriginal + DateTimeDigitized)
    unsigned int exifIfdEntryCount = 0;
    if (hasDateTimeOriginal)
    {
        exifIfdEntryCount++;
    }
    if (hasDateTimeDigitized)
    {
        exifIfdEntryCount++;
    }
    unsigned int exifIfdSize = hasDateTime ? (2 + (exifIfdEntryCount * 12) + 4) : 0;
    unsigned int dataOffset = hasDateTime ? (exifIfdOffset + exifIfdSize) : (ifd0Offset + ifd0Size);

    unsigned int imageNameLen = (unsigned int)imageName.size() + 1; // string + null terminator
    unsigned int dateTimeLen = 20;                                  // "YYYY-MM-ddTHH:MM:SS" (19 chars) + null terminator
    unsigned int imageDescOffset = dataOffset;
    unsigned int dateTimeOriginalOffset = dataOffset + imageNameLen;
    unsigned int dateTimeDigitizedOffset = dateTimeOriginalOffset + (hasDateTimeOriginal ? dateTimeLen : 0);

    // IFD0
    put16(ifd0EntryCount);
    // ImageDescription (0x010E), ASCII (2), count, value = offset
    put16(0x010E);
    put16(2);
    put32(imageNameLen);
    put32(imageDescOffset);
    if (hasDateTime)
    {
        // ExifIFDPointer (0x8769), LONG (4), count 1, value = exif IFD offset
        put16(0x8769);
        put16(4);
        put32(1);
        put32(exifIfdOffset);
    }
    // next IFD offset = 0
    put32(0);

    if (hasDateTime)
    {
        // Exif IFD
        put16(exifIfdEntryCount);
        if (hasDateTimeOriginal)
        {
            // DateTimeOriginal (0x9003), ASCII (2), count, value = offset
            put16(0x9003);
            put16(2);
            put32(dateTimeLen);
            put32(dateTimeOriginalOffset);
        }
        if (hasDateTimeDigitized)
        {
            // DateTimeDigitized (0x9004), ASCII (2), count, value = offset
            put16(0x9004);
            put16(2);
            put32(dateTimeLen);
            put32(dateTimeDigitizedOffset);
        }
        // next IFD offset = 0
        put32(0);
    }

    // Data area: image name, then each available datetime
    for (unsigned int i = 0; i < (unsigned int)imageName.size(); i++)
    {
        seg.push_back(imageName[i]);
    }
    seg.push_back('\0');

    if (hasDateTimeOriginal)
    {
        std::string dateTimeOriginalValue(dateTimeOriginal);
        if (dateTimeOriginalValue.size() > 19)
        {
            dateTimeOriginalValue = dateTimeOriginalValue.substr(0, 19);
        }
        dateTimeOriginalValue.push_back('\0');
        while ((unsigned int)dateTimeOriginalValue.size() < 20)
        {
            dateTimeOriginalValue.push_back('\0');
        }
        for (unsigned int i = 0; i < (unsigned int)dateTimeOriginalValue.size(); i++)
        {
            seg.push_back(dateTimeOriginalValue[i]);
        }
    }

    if (hasDateTimeDigitized)
    {
        std::string dateTimeDigitizedValue(dateTimeDigitized);
        if (dateTimeDigitizedValue.size() > 19)
        {
            dateTimeDigitizedValue = dateTimeDigitizedValue.substr(0, 19);
        }
        dateTimeDigitizedValue.push_back('\0');
        while ((unsigned int)dateTimeDigitizedValue.size() < 20)
        {
            dateTimeDigitizedValue.push_back('\0');
        }
        for (unsigned int i = 0; i < (unsigned int)dateTimeDigitizedValue.size(); i++)
        {
            seg.push_back(dateTimeDigitizedValue[i]);
        }
    }

    // APP1 segment: marker + length + "Exif\0\0" + TIFF structure
    unsigned int payloadSize = 6 + (unsigned int)seg.size();
    unsigned int segmentLength = 2 + payloadSize;
    std::string app1;
    app1.push_back(0xFF);
    app1.push_back(0xE1);
    app1.push_back(((segmentLength >> 8) & 0xFF));
    app1.push_back((segmentLength & 0xFF));
    app1 += "Exif";
    app1.push_back('\0');
    app1.push_back('\0');
    app1 += seg;

    return app1;
}

uint8_t *CameraTask::buildJpegWithExif(const uint8_t *jpeg, unsigned int jpegLen, const std::string &exifApp1, unsigned int exifApp1Len, unsigned int &jpegWithExifLen)
{
    if (jpegLen < 2)
    {
        jpegWithExifLen = 0;
        return NULL;
    }

    uint8_t *jpegWithExif = (uint8_t *)malloc(jpegLen + exifApp1Len);
    if (!jpegWithExif)
    {
        jpegWithExifLen = 0;
        return NULL;
    }

    memcpy(jpegWithExif, jpeg, 2); // SOI
    memcpy(jpegWithExif + 2, exifApp1.c_str(), exifApp1Len);
    memcpy(jpegWithExif + 2 + exifApp1Len, jpeg + 2, jpegLen - 2);
    jpegWithExifLen = jpegLen + exifApp1Len;

    return jpegWithExif;
}

void CameraTask::publishImage()
{
    if (!enabled)
        return;

    camera_fb_t *fb = esp_camera_fb_get();
    if (fb)
    {
        // Build EXIF APP1 metadata: dynamic capture datetime + static image name.
        // DateTimeOriginal (0x9003) = when the image data was captured (original),
        // DateTimeDigitized (0x9004) = when the image was digitized (processed);
        // for a live camera snapshot both refer to the same capture/publish instant.
        // When no datetime is available (getExifDateTime() returned an empty string),
        // the datetime tags are skipped and only the image name is written.
        std::string imageName = CAMERA_IMAGE_NAME;
        std::string dateTimeOriginal = getExifDateTime();
        std::string dateTimeDigitized = dateTimeOriginal;
        std::string exifApp1 = buildExifApp1Segment(imageName, dateTimeOriginal, dateTimeDigitized);
        unsigned int exifApp1Len = (unsigned int)exifApp1.size();
        unsigned int jpegWithExifLen = 0;
        uint8_t *jpegWithExif = buildJpegWithExif((const uint8_t *)fb->buf, fb->len, exifApp1, exifApp1Len, jpegWithExifLen);
        if (jpegWithExif)
        {
            Task::publish((CAMERA_IMAGE_ENTITY + STATE_TOPIC), (const char *)jpegWithExif, jpegWithExifLen);
            free(jpegWithExif);
        }
        esp_camera_fb_return(fb);
    }
}

void CameraTask::applyFlipSettings()
{
    if (!enabled)
        return;

    sensor_t *s = esp_camera_sensor_get();
    if (s)
    {
        // Enable vertical flip (top <-> bottom)
        s->set_vflip(s, verticalFlip); // 1 is enable, 0 is disable
        // Enable horizontal mirror (left <-> right)
        s->set_hmirror(s, horizontalFlip); // 1 is enable, 0 is disable
    }
}

void CameraTask::handleEnableCommand(std::string msg)
{

    if (msg == CAMERA_COMMAND_ON && !enabled)
        startCamera();
    else if (msg == CAMERA_COMMAND_OFF && enabled)
        stopCamera();
    Task::publish((CAMERA_ENABLED_ENTITY + STATE_TOPIC), enabled ? CAMERA_COMMAND_ON : CAMERA_COMMAND_OFF);
}

void CameraTask::handleFpsCommand(std::string msg)
{
    float fps = std::stof(msg);
    fps = std::max(0.1f, std::min(fps, 10.0f));

    periodMs = 1000 / fps;
}

void CameraTask::handleHFlipCommand(std::string msg)
{
    if (msg == CAMERA_COMMAND_ON)
        horizontalFlip = 1;
    else if (msg == CAMERA_COMMAND_OFF)
        horizontalFlip = 0;

    applyFlipSettings();
    Task::publish((CAMERA_H_FLIP_ENTITY + STATE_TOPIC), horizontalFlip ? CAMERA_COMMAND_ON : CAMERA_COMMAND_OFF);
}

void CameraTask::handleVFlipCommand(std::string msg)
{
    if (msg == CAMERA_COMMAND_ON)
        verticalFlip = 1;
    else if (msg == CAMERA_COMMAND_OFF)
        verticalFlip = 0;

    applyFlipSettings();
    Task::publish((CAMERA_V_FLIP_ENTITY + STATE_TOPIC), verticalFlip ? CAMERA_COMMAND_ON : CAMERA_COMMAND_OFF);
}