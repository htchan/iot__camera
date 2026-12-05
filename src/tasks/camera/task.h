#ifndef CAMERA_TASK_H
#define CAMERA_TASK_H

#include "../task.h"
#include "const.h"

#include "esp_camera.h"
#include "esp_http_server.h"

class CameraTask : public Task
{
public:
    CameraTask(PubSubClient *);
    void setup() override;
    void loop(unsigned long *) override;
    void cleanup() override;
    void publishDiscovery() override;

private:
    camera_config_t config;
    int periodMs = 1000;
    bool enabled = false;
    unsigned long lastImagePublishAt = 0;
    bool horizontalFlip = false;
    bool verticalFlip = false;
    unsigned long lastNtpRefreshAt = 0;
    void stopCamera();
    void startCamera();
    void publishImage();
    std::string getExifDateTime();
    std::string buildExifApp1Segment(const std::string &imageName, const std::string &dateTimeOriginal, const std::string &dateTimeDigitized);
    uint8_t *buildJpegWithExif(const uint8_t *jpeg, unsigned int jpegLen, const std::string &exifApp1, unsigned int exifApp1Len, unsigned int &jpegWithExifLen);
    void applyFlipSettings();
    void handleEnableCommand(std::string);
    void handleFpsCommand(std::string);
    void handleVFlipCommand(std::string);
    void handleHFlipCommand(std::string);
};

#endif