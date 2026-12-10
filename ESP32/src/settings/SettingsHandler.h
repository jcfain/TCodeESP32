/* MIT License

Copyright (c) 2024 Jason C. Fain

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE. */

#pragma once

#include <sstream>
#include <memory>
#include <WiFi.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <vector>
#include <map>
#include <Wire.h>
// // #include "LogHandler.h"
#include "utils.h"
#include "logging/TagHandler.h"
#include "struct/voice.h"
#include "struct/motionProfile.h"
#include "struct/channel.h"
#include "struct/motionChannel.h"
#include "struct/buttonSet.h"
#include "enum.h"
#include "constants.h"
#include "channelMap.hpp"
#include "settingConstants.h"
#include "settingsFactory.h"
#include "TCode/PwmManager.h"

#define DESERIALIZE_SIZE 32768
#define SERIALIZE_SIZE 24576

#define LOG_BUILD_FEATURE(feature) LogHandler::debug(Tags::Settings, "Build feature: %s", #feature);

// using SETTING_STATE_FUNCTION_PTR_T = void (*)(const char *group, const char *settingNameThatChanged);

class SettingsHandler
{
public:
    static bool initialized;
    static int restartRequired;
    static bool saving;
    static bool motionPaused;
    static bool fullBuild;
    static inline bool channelRangesEnabled = true;
    static LogLevel logLevel;
    static std::vector<int> systemI2CAddresses;

    static ChannelMap channelMap;
    static BuildFeature buildFeatures[(int)BuildFeature::MAX_FEATURES];

    static inline MotionProfile *motionProfiles;
    static inline ButtonSet *buttonSets;

    // static bool staticIP;
    static char currentIP[IP_ADDRESS_LEN];
    static char currentGateway[IP_ADDRESS_LEN];
    static char currentSubnet[IP_ADDRESS_LEN];
    static char currentDns1[IP_ADDRESS_LEN];
    static char currentDns2[IP_ADDRESS_LEN];

    static bool apMode;

    // template<typename T,
    //          typename = std::enable_if<!std::is_const<T>::value || std::is_integral<T>::value || std::is_enum<T>::value || std::is_floating_point<T>::value || std::is_same<T, bool>::value>>
    // static void getValue(const char* name, T &value)
    // {
    //     m_settingsFactory->getValue(name, value);
    // }

    // static void getValue(const char* name, char* value, size_t len)
    // {
    //     m_settingsFactory->getValue(name, value, len);
    // }

    // static void defaultValue(const char* name)
    // {
    //     m_settingsFactory->defaultValue(name);
    // }

    static void init()
    {
        m_settingsFactory = SettingsFactory::getInstance();
        // Initialize SettingsFactory to load pin map and other cached settings
        if (!m_settingsFactory->init())
        {
            LogHandler::error(Tags::Settings, "SettingsFactory initialization failed");
            return;
        }

        motionProfiles = m_settingsFactory->getMotionProfiles();
        buttonSets = m_settingsFactory->getButtonSets();
        setBuildFeatures();
        setMotorType();

        // loadWifiInfo(false);
        // loadSettings(false);
        loadChannels(false);
        loadMotionProfiles(false);
        loadButtons(false);

        LogHandler::debug(Tags::Settings, "Last reset reason: %s", machine_reset_cause());
        recordBootReason();
        initialized = true;
    }

    static void setMessageCallback(SETTING_STATE_FUNCTION_PTR_T f)
    {
        LogHandler::debug(Tags::Settings, "setMessageCallback");
        if (f == nullptr)
        {
            message_callback = 0;
        }
        else
        {
            message_callback = f;
        }
    }

    // static bool isBoardType(BoardType value) {
    //     return m_settingsFactory->getBoardType() == value;
    // }

    static void printFree(bool forcePrint = false)
    {
        if (forcePrint || LogHandler::getLogLevel() == LogLevel::DEBUG)
        {
            uint32_t freeHEap = ESP.getFreeHeap();
            uint32_t heapSize = ESP.getHeapSize();
            // https://esp32.com/viewtopic.php?t=27780
            // https://github.com/espressif/esp-idf/blob/master/components/heap/include/esp_heap_caps.h#L20-L37
            // esp_get_free_internal_heap_size
            Serial.printf("Used heap INTERNAL: %u/%u Free: %u\n", heapSize - freeHEap, heapSize, freeHEap);
            Serial.printf("Free psram: %u\n", ESP.getFreePsram());
            Serial.printf("Total Psram: %u\n", ESP.getPsramSize());
            Serial.printf("LittleFS used: %i\n", LittleFS.usedBytes());
            Serial.printf("LittleFS total: %i\n", LittleFS.totalBytes());
            // LogHandler::debug(Tags::Settings, "Used Psram: %u/%u", ESP.getPsramSize() - ESP.getFreePsram(), ESP.getPsramSize());
            Serial.printf("Sketch size: %u\n", ESP.getSketchSize());
            Serial.printf("Sketch free space: %u\n", ESP.getFreeSketchSpace());
            Serial.printf("DRAM heaps free %u\n", heap_caps_get_free_size(MALLOC_CAP_8BIT));
            Serial.printf("IRAM %u\n", heap_caps_get_free_size(MALLOC_CAP_32BIT));
            Serial.printf("FREE_HEAP Default %u\n", esp_get_free_heap_size());
            Serial.printf("MIN_FREE_HEAP %u\n", esp_get_minimum_free_heap_size());
            // uxTaskGetStackHighWaterMark
        }
    }

    static void restart(const int delayInSec = 0)
    {
        LogHandler::info(Tags::Settings, "Schedule device restart in %ld seconds", delayInSec);
        // Restart in main task loop
        restartRequired = delayInSec;
    }

    static void printWebAddress(const char *hostAddress)
    {
        char webServerportString[6];
        int webServerPort = 0;
        m_settingsFactory->getValue(WEBSERVER_PORT, webServerPort);
        sprintf(webServerportString, ":%d", webServerPort);
        LogHandler::info(Tags::Settings, "Web address: http://%s%s", hostAddress, webServerPort == 80 ? "" : webServerportString);
    }

    static bool saveAll(JsonObject obj = JsonObject())
    {
        if (!m_settingsFactory->saveAllToDisk(obj) || !saveMotionProfiles(obj) || !saveButtons(obj))
            return false;
        return true;
    }

    static bool saveAll(const String &data)
    {
        LogHandler::debug(Tags::Settings, "Save frome string");
        printFree();
        JsonDocument doc;

        DeserializationError error = deserializeJson(doc, data);
        if (error)
        {
            LogHandler::error(Tags::Settings, "Settings save: Deserialize error: %s", error.c_str());
            return false;
        }
        printFree();
        JsonObject obj = doc.as<JsonObject>();
        if (!saveAll(obj))
        {
            LogHandler::error(Tags::Settings, "Settings save: save error");
            return false;
        }
        return true;
    }

    static void getWifiInfo(char* buf, size_t bufLen)
    {
        const JsonDocument& srcDoc = m_settingsFactory->getNetworkSettings();

        // We must copy because we need to mask passwords before serializing
        JsonDocument doc;
        doc.set(srcDoc);

        const char *wifiPass = doc[WIFI_PASS_SETTING];
        if (wifiPass && strcmp(wifiPass, WIFI_PASS_DONOTCHANGE_DEFAULT))
        {
            doc[WIFI_PASS_SETTING] = DECOY_PASS; // Never set to actual password
        }
        else
        {
            doc[WIFI_PASS_SETTING] = WIFI_PASS_DONOTCHANGE_DEFAULT;
        }
        const char *apPass = doc[AP_MODE_PASS];
        if (apPass && strcmp(apPass, AP_MODE_PASS_DEFAULT))
        {
            doc[AP_MODE_PASS] = DECOY_PASS; // Never set to actual password
        }
        else
        {
            doc[AP_MODE_PASS] = AP_MODE_PASS_DEFAULT;
        }

        size_t written = serializeJson(doc, buf, bufLen);
        doc.clear();
        if (written == 0)
            buf[0] = '\0';
        if (LogHandler::getLogLevel() == LogLevel::VERBOSE)
            Serial.printf("Network Info: %s\n", buf);
    }

    static void getSystemInfo(String &buf)
    {
        JsonDocument doc; // 3500

        doc["esp32Version"] = FIRMWARE_VERSION_NAME;
        doc["esp32VersionNum"] = FIRMWARE_VERSION;
        doc["TCodeVersion"] = m_settingsFactory->getTcodeVersion();
        doc["lastRebootReason"] = machine_reset_cause();
        doc["channelRangesEnabled"] = getChannelRangesEnabled();

        JsonArray logLevels = doc["logLevels"].to<JsonArray>();
        JsonObject logLevelNone = logLevels.add<JsonObject>();
        logLevelNone["name"] = "None";
        logLevelNone["value"] = LogLevel::NONE;
        JsonObject logLevelError = logLevels.add<JsonObject>();
        logLevelError["name"] = "Error";
        logLevelError["value"] = LogLevel::ERROR;
        JsonObject logLevelWarning = logLevels.add<JsonObject>();
        logLevelWarning["name"] = "Warning";
        logLevelWarning["value"] = LogLevel::WARNING;
        JsonObject logLevelInfo = logLevels.add<JsonObject>();
        logLevelInfo["name"] = "info";
        logLevelInfo["value"] = LogLevel::INFO;
        JsonObject logLevelDebug = logLevels.add<JsonObject>();
        logLevelDebug["name"] = "Debug";
        logLevelDebug["value"] = LogLevel::DEBUG;
        JsonObject logLevelVerbose = logLevels.add<JsonObject>();
        logLevelVerbose["name"] = "Verbose";
        logLevelVerbose["value"] = LogLevel::VERBOSE;

        JsonArray tcodeVersions = doc["tcodeVersions"].to<JsonArray>();
        JsonObject v03 = tcodeVersions.add<JsonObject>();
        v03["name"] = "v0.3";
        v03["value"] = TCodeVersion::v0_3;
        JsonObject v04 = tcodeVersions.add<JsonObject>();
        v04["name"] = "v0.4 (Experimental)";
        v04["value"] = TCodeVersion::v0_4;
        JsonArray boardTypes = doc["boardTypes"].to<JsonArray>();
#if CONFIG_IDF_TARGET_ESP32
        JsonObject devkit = boardTypes.add<JsonObject>();
        devkit["name"] = "Devkit";
        devkit["value"] = (uint8_t)BoardType::DEVKIT;
#if MOTOR_TYPE == 0
        JsonObject SR6MB = boardTypes.add<JsonObject>();
        SR6MB["name"] = "SR6MB";
        SR6MB["value"] = (uint8_t)BoardType::CRIMZZON;
        JsonObject INControl = boardTypes.add<JsonObject>();
        INControl["name"] = "IN-Control";
        INControl["value"] = (uint8_t)BoardType::ISAAC;
#elif MOTOR_TYPE == 1
        JsonObject SSR1PCB = boardTypes.add<JsonObject>();
        SSR1PCB["name"] = "SSR1PCB";
        SSR1PCB["value"] = (uint8_t)BoardType::SSR1PCB;
#endif
#elif CONFIG_IDF_TARGET_ESP32S3
#ifdef S3_ZERO
        JsonObject S3_Zero = boardTypes.add<JsonObject>();
        S3_Zero["name"] = "S3 Zero";
        S3_Zero["value"] = (uint8_t)BoardType::ZERO;
#else
        JsonObject N8R8 = boardTypes.add<JsonObject>();
        N8R8["name"] = "S3 N8R8";
        N8R8["value"] = (uint8_t)BoardType::N8R8;
#endif
#if MOTOR_TYPE == 0
        JsonObject SR6PCB = boardTypes.add<JsonObject>();
        SR6PCB["name"] = "SR6PCB";
        SR6PCB["value"] = (uint8_t)BoardType::SR6PCB;
#elif MOTOR_TYPE == 1
        JsonObject SSR1PCB_V2 = boardTypes.add<JsonObject>();
        SSR1PCB_V2["name"] = "SSR1PCB V2.0";
        SSR1PCB_V2["value"] = (uint8_t)BoardType::SSR1PCB_V2;
#endif
#endif
        int motorType = MOTOR_TYPE_DEFAULT;
        m_settingsFactory->getValue(MOTOR_TYPE_SETTING, motorType);
        doc["motorType"] = motorType;
        JsonArray buildFeaturesJsonArray = doc["buildFeatures"].to<JsonArray>();
        for (BuildFeature value : buildFeatures)
        {
            buildFeaturesJsonArray.add((int)value);
        }
        doc["moduleType"] = (int)MODULE_CURRENT;

        JsonArray availableTagsJsonArray = doc["availableTags"].to<JsonArray>();
        for (const char *tag : Tags::AvailableTags)
        {
            availableTagsJsonArray.add(tag);
        }
        JsonArray systemI2CAddressesJsonArray = doc["systemI2CAddresses"].to<JsonArray>();
        systemI2CAddressesJsonArray.add("0x0");
        for (int value : systemI2CAddresses)
        {
            char buf[10];
            hexToString(value, buf);
            systemI2CAddressesJsonArray.add(buf);
        }

        JsonArray deviceTypes = doc["deviceTypes"].to<JsonArray>();
        JsonObject defaultDevice = deviceTypes.add<JsonObject>();
#if MOTOR_TYPE == 0
        defaultDevice["name"] = "OSR";
        defaultDevice["value"] = DeviceType::OSR;
        JsonObject SR6 = deviceTypes.add<JsonObject>();
        SR6["name"] = "SR6";
        SR6["value"] = DeviceType::SR6;
        JsonObject TVIBE = deviceTypes.add<JsonObject>();
        TVIBE["name"] = "TVIBE";
        TVIBE["value"] = DeviceType::TVIBE;
#elif MOTOR_TYPE == 1
        defaultDevice["name"] = "SSR1";
        defaultDevice["value"] = DeviceType::SSR1;
        JsonArray encoderTypes = doc["encoderTypes"].to<JsonArray>();
        JsonObject defaultEncoder = encoderTypes.add<JsonObject>();
        defaultEncoder["name"] = "MT6701 SSI";
        defaultEncoder["value"] = BLDCEncoderType::MT6701;
        JsonObject PWM = encoderTypes.add<JsonObject>();
        PWM["name"] = "PWM";
        PWM["value"] = BLDCEncoderType::PWM;
        JsonObject SPI = encoderTypes.add<JsonObject>();
        SPI["name"] = "SPI";
        SPI["value"] = BLDCEncoderType::SPI;
#endif

        JsonArray lubeButtonPinModes = doc["lubeButtonPinModes"].to<JsonArray>();
        JsonObject lubePullUp = lubeButtonPinModes.add<JsonObject>();
        lubePullUp["name"] = "Pull-up";
        lubePullUp["value"] = LubeButtonPinMode::PULL_UP;
        JsonObject lubePullDown = lubeButtonPinModes.add<JsonObject>();
        lubePullDown["name"] = "Pull-down";
        lubePullDown["value"] = LubeButtonPinMode::PULL_DOWN;
        JsonObject lubeFloating = lubeButtonPinModes.add<JsonObject>();
        lubeFloating["name"] = "Floating";
        lubeFloating["value"] = LubeButtonPinMode::FLOAT;

        JsonArray bleDeviceTypes = doc["bleDeviceTypes"].to<JsonArray>();
        JsonObject defaultBleDevice = bleDeviceTypes.add<JsonObject>();
        defaultBleDevice["name"] = "TCode";
        defaultBleDevice["value"] = BLEDeviceType::TCODE;
        JsonObject loveDevice = bleDeviceTypes.add<JsonObject>();
        loveDevice["name"] = "Love";
        loveDevice["value"] = BLEDeviceType::LOVE;
        JsonObject hcDevice = bleDeviceTypes.add<JsonObject>();
        // HC has an unknown formatting.
        hcDevice["name"] = "HC";
        hcDevice["value"] = BLEDeviceType::HC;

        JsonArray bleLoveDevices = doc["bleLoveDeviceTypes"].to<JsonArray>();
        JsonObject defaultLoveDevice = bleLoveDevices.add<JsonObject>();
        defaultLoveDevice["name"] = "Edge";
        defaultLoveDevice["value"] = BLELoveDeviceType::EDGE;

        JsonArray availableChannels = doc["availableChannels"].to<JsonArray>();
        channelMap.serialize(availableChannels);
        doc[MOTION_ENABLED] = getMotionEnabled();
        // int motionProfileSelectedIndex = MOTION_PROFILE_SELECTED_INDEX_DEFAULT;
        // m_settingsFactory->getValue(MOTION_PROFILE_SELECTED_INDEX, motionProfileSelectedIndex);
        doc[MOTION_PROFILE_SELECTED_INDEX] = motionSelectedProfileIndex;

        JsonArray availableTimers = doc["availableTimers"].to<JsonArray>();
        JsonArray timerChannels = doc["timerChannels"].to<JsonArray>();
        JsonObject timerChannelNoneObj = timerChannels.add<JsonObject>();
        timerChannelNoneObj["name"] = "None";
        timerChannelNoneObj["value"] = ESPTimerChannelNum::NONE;
        PinMap *pinMap = m_settingsFactory->getPins();
        for (size_t i = 0; i < MAX_TIMERS; i++)
        {
            JsonObject timerObj = availableTimers.add<JsonObject>();
            ESPTimer *timer = pinMap->getTimer(i);
            timerObj["id"] = timer->id;
            timerObj["name"] = timer->name;
            timerObj["value"] = i;
            timerObj["pwmDriver"] = (int8_t)timer->pwmDriver;
            // Derive the driver setting key from the timer id so JS can write it back
            // e.g. "ESP_H_TIMER0_FREQUENCY" -> "ESP_H_TIMER0_DRIVER"
            String driverKey = String(timer->id);
            driverKey.replace("FREQUENCY", "DRIVER");
            timerObj["driverKey"] = driverKey;
            for (size_t j = 0; j < 2; j++)
            {
                JsonObject timerChannelObj = timerChannels.add<JsonObject>();
                timerChannelObj["name"] = timer->channels[j].name;
                timerChannelObj["value"] = timer->channels[j].channel;
                // Surface the timer's preferred PWM driver so the GUI can
                // relabel options as "LEDC:N" / "MCPWM:N" instead of the
                // old HIGH*/LOW* naming.
                timerChannelObj["driver"] = (int8_t)timer->pwmDriver;
            }
        }
        // MCPWM capacity: 2 groups × 3 operators × 2 generators = 12 max outputs
        doc["mcpwmMaxOutputs"] = 12;
        // LEDC capacity: 8 high-speed + 8 low-speed channels on ESP32; 8 on S3
#if CONFIG_IDF_TARGET_ESP32
        doc["ledcMaxOutputs"] = 16;
#else
        doc["ledcMaxOutputs"] = 8;
#endif

        doc["localIP"] = currentIP;
        doc["gateway"] = currentGateway;
        doc["subnet"] = currentSubnet;
        doc["dns1"] = currentDns1;
        doc["dns2"] = currentDns2; // Not being used currently
        char macTemp[18] = {0};
#ifdef ESP_ARDUINO3
        strlcpy(macTemp, Network.macAddress().c_str(), sizeof(macTemp));
#else
        strlcpy(macTemp, WiFi.macAddress().c_str(), sizeof(macTemp));
#endif
        doc["mac"] = macTemp;

        doc["chipModel"] = ESP.getChipModel();
        doc["chipRevision"] = ESP.getChipRevision();
        doc["chipCores"] = ESP.getChipCores();
        uint32_t chipId = 0;
        for (int i = 0; i < 17; i = i + 8)
        {
            chipId |= ((ESP.getEfuseMac() >> (40 - i)) & 0xff) << i;
        }
        doc["chipID"] = chipId;

        doc["decoyPass"] = DECOY_PASS;
        doc["apMode"] = apMode;
        doc["defaultIP"] = m_settingsFactory->getAPModeIP();

        // Surface PWM attach failures so the GUI can flag the offending pins
        // (couldn't allocate any LEDC channel / MCPWM operator at the
        // requested freq+resolution after auto-fallback).
        {
            PwmManager& pm = PwmManager::instance();
            JsonArray pwmErrors = doc["pwmAttachErrors"].to<JsonArray>();
            const PwmManager::Failure* fails = pm.failures();
            for (int i = 0; i < pm.failureCount(); i++)
            {
                JsonObject e = pwmErrors.add<JsonObject>();
                e["name"] = fails[i].name;
                e["pin"] = fails[i].pin;
                e["freq"] = fails[i].freq;
                e["resolution"] = fails[i].resolution;
                e["triedFirst"] = (uint8_t)fails[i].triedFirst; // 1=MCPWM, 2=LEDC
            }
        }

        // Measure required size, then serialize into a single fixed-size heap
        // allocation. Serializing directly into a String causes ArduinoJson's
        // String writer to call String::concat() on every flush, which in turn
        // calls realloc() and can crash inside the allocator under heap
        // fragmentation pressure (especially as the payload has grown). One
        // malloc + one assignment avoids the realloc churn.
        size_t jsonLen = measureJson(doc);
        std::unique_ptr<char[]> raw(new (std::nothrow) char[jsonLen + 1]);
        if (!raw)
        {
            LogHandler::error(Tags::Settings, "getSystemInfo: failed to allocate %u bytes", (unsigned)(jsonLen + 1));
            buf = "";
            doc.clear();
            return;
        }
        size_t written = serializeJson(doc, raw.get(), jsonLen + 1);
        raw[written] = '\0';
        doc.clear();
        buf = raw.get();
        if (LogHandler::getLogLevel() == LogLevel::VERBOSE)
            Serial.printf("SystemInfo: %s\n", buf.c_str());
        // buf[0] = {0};
        // strcpy(buf, output.c_str());
    }

    static bool loadButtons(bool loadDefault, JsonObject json = JsonObject())
    {
        LogHandler::info(Tags::Settings, "Loading buttons");
        return loadSettingsJson(BUTTON_SETTINGS_PATH, loadDefault, m_buttonsMutex, [](const JsonObject json, bool &mutableLoadDefault) -> bool
                                {

            // const bool bootButtonEnabled = SettingsHandler::getValue<const bool>(BOOT_BUTTON_ENABLED);
            // const bool buttonSetsEnabled = SettingsHandler::getValue<const bool>(BUTTON_SETS_ENABLED);;
            // const char* bootButtonCommand =  SettingsHandler::getValue<const char*>(BOOT_BUTTON_COMMAND);;
            // const int buttonAnalogDebounce = SettingsHandler::getValue<const int>(BUTTON_ANALOG_DEBOUNCE);
            // setValue(json, bootButtonEnabled, "buttonCommand", "bootButtonEnabled", BOOT_BUTTON_ENABLED_DEFAULT);
            // setValue(json, buttonSetsEnabled, "buttonCommand", "buttonSetsEnabled", BOOT_BUTTON_COMMAND_DEFAULT);
            // setValue(json, bootButtonCommand, "buttonCommand", "bootButtonCommand", BUTTON_SETS_ENABLED_DEFAULT);
            // setValue(json, buttonAnalogDebounce, "buttonCommand", "buttonAnalogDebounce", BUTTON_ANALOG_DEBOUNCE_DEFAULT);
            if(!json.isNull())
            {
                bool bootButtonEnabled = json[BOOT_BUTTON_ENABLED] | BOOT_BUTTON_ENABLED_DEFAULT;
                m_settingsFactory->setValue(BOOT_BUTTON_ENABLED, bootButtonEnabled);
                bool buttonSetsEnabled = json[BUTTON_SETS_ENABLED] | BUTTON_SETS_ENABLED_DEFAULT;
                m_settingsFactory->setValue(BUTTON_SETS_ENABLED, buttonSetsEnabled);
                const char* bootButtonCommand = json[BOOT_BUTTON_COMMAND] | BOOT_BUTTON_COMMAND_DEFAULT;
                m_settingsFactory->setValue(BOOT_BUTTON_COMMAND, bootButtonCommand);
                int buttonAnalogDebounce = json[BUTTON_ANALOG_DEBOUNCE] | BUTTON_ANALOG_DEBOUNCE_DEFAULT;
                m_settingsFactory->setValue(BUTTON_ANALOG_DEBOUNCE, buttonAnalogDebounce);
                m_settingsFactory->saveCommon();
            }

            JsonArray buttonSetsObj = json["buttonSets"].as<JsonArray>();
            if(buttonSetsObj.isNull()) {
                LogHandler::info(Tags::Settings, "No button sets stored, loading default");
                mutableLoadDefault = true;
                const PinMap* pinMap = m_settingsFactory->getPins();
                for(int i = 0; i < MAX_BUTTON_SETS; i++) {
                    buttonSets[i] = ButtonSet();
                    buttonSets[i].pin = pinMap->buttonSetPin(i);

                    sprintf(buttonSets[i].name, "Button set %u", i+1);
                    LogHandler::debug(Tags::Settings, "Default buttonset name: %s, index: %u, pin: %ld", buttonSets[i].name, i, buttonSets[i].pin);
                    for(int j = 0; j < MAX_BUTTONS; j++) {
                        buttonSets[i].buttons[j] = ButtonModel();
                        buttonSets[i].buttons[j].loadDefault(j);
                        LogHandler::debug(Tags::Settings, "Default button name: %s, index: %u, command: %s", buttonSets[i].name, buttonSets[i].buttons[j].index, buttonSets[i].buttons[j].command);

                    }
                }
            } else {
                std::vector<int> pins;
                for(int i = 0; i < MAX_BUTTON_SETS; i++) {
                    auto set = ButtonSet();
                    set.fromJson(buttonSetsObj[i].as<JsonObject>());
                    pins.push_back(set.pin);
                    LogHandler::debug(Tags::Settings, "Loaded button set '%s', pin: %ld", set.name, set.pin);
                    buttonSets[i] = set;
                    for(int j = 0; j < MAX_BUTTONS; j++) {
                        LogHandler::debug(Tags::Settings, "Loaded button, name: %s, index: %u, command: %s", buttonSets[i].name, buttonSets[i].buttons[j].index, buttonSets[i].buttons[j].command);
                    }
                }
                m_settingsFactory->setValue(BUTTON_SET_PINS, pins);
                m_settingsFactory->savePins();
            }

            if(initialized)
                sendMessage(SettingProfile::Button, "analogButtonCommands");

            return true; }, saveButtons, json);
    }

    static bool saveButtons(JsonObject json = JsonObject())
    {
        LogHandler::info(Tags::Settings, "Save buttons file");
        uint16_t docSize = 2000;
        // for(int i = 0; i < MAX_BUTTON_SETS; i++) {
        //     LogHandler::debug(Tags::Settings, "Save buttonSets[i] '%s', pin: %ld",  buttonSets[i].name, buttonSets[i].pin);
        //     for(int j = 0; j < MAX_BUTTONS; j++) {
        //         LogHandler::debug(Tags::Settings, "Save buttonSets[i].buttons, name: %s,  index: %ld, command: %s", buttonSets[i].name, buttonSets[i].buttons[j].index, buttonSets[i].buttons[j].command);
        //     }
        // }
        return saveSettingsJson(BUTTON_SETTINGS_PATH, m_buttonsMutex, docSize, [](JsonDocument &doc) -> bool
                                {

            bool bootButtonEnabled = BOOT_BUTTON_ENABLED_DEFAULT;
            m_settingsFactory->getValue(BOOT_BUTTON_ENABLED, bootButtonEnabled);
            doc[BOOT_BUTTON_ENABLED] = bootButtonEnabled;
            bool buttonSetsEnabled = BUTTON_SETS_ENABLED_DEFAULT;
            m_settingsFactory->getValue(BUTTON_SETS_ENABLED, buttonSetsEnabled);
            doc[BUTTON_SETS_ENABLED] = buttonSetsEnabled;
            // char bootButtonCommand[BOOT_BUTTON_COMMAND_LEN] = {0};
            // m_settingsFactory->getValue(BOOT_BUTTON_COMMAND, bootButtonCommand, BOOT_BUTTON_COMMAND_LEN);
            const char* bootButtonCommand = m_settingsFactory->getBootButtonCommand();
            doc[BOOT_BUTTON_COMMAND] = bootButtonCommand;
            int buttonAnalogDebounce = BUTTON_ANALOG_DEBOUNCE_DEFAULT;
            m_settingsFactory->getValue(BUTTON_ANALOG_DEBOUNCE, buttonAnalogDebounce);
            doc[BUTTON_ANALOG_DEBOUNCE] = buttonAnalogDebounce;

            //auto buttonSetArray = doc["buttonSets"].as<JsonArray>();
            std::vector<int> pins;
            for (size_t i = 0; i < MAX_BUTTON_SETS; i++)
            {
                //JsonObject obj;
                doc["buttonSets"][i]["name"] = buttonSets[i].name;

                doc["buttonSets"][i]["pin"] = buttonSets[i].pin;
                pins.push_back(buttonSets[i].pin);
                doc["buttonSets"][i]["pullMode"] = (uint8_t)buttonSets[i].pullMode;
                LogHandler::debug(Tags::Settings, "Saving button set '%s' from settings, pin: %ld",  doc["buttonSets"][i]["name"].as<const  char*>(), doc["buttonSets"][i]["pin"].as<int>());
                for(size_t j = 0; j < MAX_BUTTONS; j++) {
                    doc["buttonSets"][i]["buttons"][j]["name"] = buttonSets[i].buttons[j].name;
                    doc["buttonSets"][i]["buttons"][j]["index"] = buttonSets[i].buttons[j].index;
                    doc["buttonSets"][i]["buttons"][j]["command"] = buttonSets[i].buttons[j].command;
                    LogHandler::debug(Tags::Settings, "Saving button, name: %s, index: %u, command: %s", doc["buttonSets"][i]["buttons"][j]["name"].as<const char*>(), doc["buttonSets"][i]["buttons"][j]["index"].as<int>(), doc["buttonSets"][i]["buttons"][j]["command"].as<const char*>());
                }
                //buttonSetArray.add(obj);
            }
            m_settingsFactory->setValue(BUTTON_SET_PINS, pins);
            m_settingsFactory->savePins();
            return true; }, loadButtons, json);
    }

    static bool loadMotionProfiles(bool loadDefault, JsonObject json = JsonObject())
    {
        LogHandler::info(Tags::Settings, "Loading motion profiles");
        // bool mutableLoadDefault = loadDefault;
        // JsonDocument doc; //deserializeSize
        // if(mutableLoadDefault || json.isNull()) {
        //     xSemaphoreTake(m_motionMutex, portMAX_DELAY);
        //     if(!checkForFileAndLoad(MOTION_PROFILE_SETTINGS_PATH, doc, mutableLoadDefault)) {
        //         saving = false;
        //         xSemaphoreGive(m_motionMutex);
        //         return false;
        //     }
        //     json = doc.as<JsonObject>();
        // }
        return loadSettingsJson(MOTION_PROFILE_SETTINGS_PATH, loadDefault, m_motionMutex, [](const JsonObject json, bool &mutableLoadDefault) -> bool
                                {
            motionDefaultProfileIndex = json[MOTION_PROFILE_DEFAULT_INDEX] | MOTION_PROFILE_SELECTED_INDEX_DEFAULT;
            if(!initialized)
                motionSelectedProfileIndex = motionDefaultProfileIndex;

            JsonArray motionProfilesObj = json[MOTION_PROFILES].as<JsonArray>();
            if(motionProfilesObj.isNull()) {
                LogHandler::info(Tags::Settings, "No motion profiles stored, loading default");
                mutableLoadDefault = true;
                for(int i = 0; i < MAX_MOTION_PROFILE_COUNT; i++) {
                    motionProfiles[i] = MotionProfile(i + 1);
                    motionProfiles[i].addDefaultChannel("L0");
                    LogHandler::debug(Tags::Settings, "Added new Motion profile for: %s", motionProfiles[i].channels.back().name);
                }
            } else {
                int i = 0;
                for (JsonObject profileObj : motionProfilesObj) {
                    auto profile = MotionProfile();
                    profile.fromJson(profileObj);
                    LogHandler::debug(Tags::Settings, "Loading motion profile '%s' from settings", profile.motionProfileName);
                    motionProfiles[i] = profile;
                    i++;
                }
            }
        //xSemaphoreGive(m_motionMutex);
        // if(mutableLoadDefault)
        //     saveMotionProfiles();
        return true; }, saveMotionProfiles, json);
    }

    static bool saveMotionProfiles(JsonObject json = JsonObject())
    {
        LogHandler::info(Tags::Settings, "Save motion profiles file");
        saving = true;
        xSemaphoreTake(m_motionMutex, portMAX_DELAY);
        if (!LittleFS.exists(MOTION_PROFILE_SETTINGS_PATH))
        {
            LogHandler::error(Tags::Settings, "Motion profile file did not exist whan saving.");
            saving = false;
            xSemaphoreGive(m_motionMutex);
            return false;
        }
        if (!json.isNull())
        { // If passed in, load the json into memory before flushing it to disk.
            // WARNING: watchout for the mutex taken in this method. Changing these parameters below may result in hard locks.
            loadMotionProfiles(false, json); // DO NOT PASS loadDefault as true else infinit loop
        }
        JsonDocument doc; // serializeSize
        doc[MOTION_PROFILE_DEFAULT_INDEX] = motionDefaultProfileIndex;
        LogHandler::debug(Tags::Settings, "motion profiles index: %ld", motionDefaultProfileIndex);

        for (int i = 0; i < MAX_MOTION_PROFILE_COUNT; i++)
        {
            // if(motionProfiles[i].edited) { // TODO: this does not work because doc is empty and needs to be loaded from disk first bedore modifying sections of it.

            LogHandler::debug(Tags::Settings, "Edited motion profile name: %s", motionProfiles[i].motionProfileName);
            doc[MOTION_PROFILES][i]["name"] = motionProfiles[i].motionProfileName;
            for (size_t j = 0; j < motionProfiles[i].channels.size(); j++)
            {
                // if(motionProfiles[i].channels[j].edited) {
                LogHandler::debug(Tags::Settings, "motion profile channel: %s", motionProfiles[i].channels[j].name);
                doc[MOTION_PROFILES][i]["channels"][j]["name"] = motionProfiles[i].channels[j].name;
                doc[MOTION_PROFILES][i]["channels"][j]["update"] = motionProfiles[i].channels[j].motionUpdateGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["period"] = motionProfiles[i].channels[j].motionPeriodGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["amp"] = motionProfiles[i].channels[j].motionAmplitudeGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["offset"] = motionProfiles[i].channels[j].motionOffsetGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["phase"] = motionProfiles[i].channels[j].motionPhaseGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["reverse"] = motionProfiles[i].channels[j].motionReversedGlobal;
                doc[MOTION_PROFILES][i]["channels"][j]["periodRan"] = motionProfiles[i].channels[j].motionPeriodGlobalRandom;
                doc[MOTION_PROFILES][i]["channels"][j]["periodMin"] = motionProfiles[i].channels[j].motionPeriodGlobalRandomMin;
                doc[MOTION_PROFILES][i]["channels"][j]["periodMax"] = motionProfiles[i].channels[j].motionPeriodGlobalRandomMax;
                doc[MOTION_PROFILES][i]["channels"][j]["ampRan"] = motionProfiles[i].channels[j].motionAmplitudeGlobalRandom;
                doc[MOTION_PROFILES][i]["channels"][j]["ampMin"] = motionProfiles[i].channels[j].motionAmplitudeGlobalRandomMin;
                doc[MOTION_PROFILES][i]["channels"][j]["ampMax"] = motionProfiles[i].channels[j].motionAmplitudeGlobalRandomMax;
                doc[MOTION_PROFILES][i]["channels"][j]["offsetRan"] = motionProfiles[i].channels[j].motionOffsetGlobalRandom;
                doc[MOTION_PROFILES][i]["channels"][j]["offsetMin"] = motionProfiles[i].channels[j].motionOffsetGlobalRandomMin;
                doc[MOTION_PROFILES][i]["channels"][j]["offsetMax"] = motionProfiles[i].channels[j].motionOffsetGlobalRandomMax;
                doc[MOTION_PROFILES][i]["channels"][j]["phaseRan"] = motionProfiles[i].channels[j].motionPhaseRandom;
                doc[MOTION_PROFILES][i]["channels"][j]["phaseMin"] = motionProfiles[i].channels[j].motionPhaseRandomMin;
                doc[MOTION_PROFILES][i]["channels"][j]["phaseMax"] = motionProfiles[i].channels[j].motionPhaseRandomMax;
                doc[MOTION_PROFILES][i]["channels"][j]["ranMin"] = motionProfiles[i].channels[j].motionRandomChangeMin;
                doc[MOTION_PROFILES][i]["channels"][j]["ranMax"] = motionProfiles[i].channels[j].motionRandomChangeMax;
                motionProfiles[i].channels[j].edited = false;
                //}
            }
            if (initialized && motionSelectedProfileIndex == i)
            {
                sendMessage(SettingProfile::MotionProfile, MOTION_PROFILES);
            }
            motionProfiles[i].edited = false;
            //}
        }
        File file = LittleFS.open(MOTION_PROFILE_SETTINGS_PATH, FILE_WRITE);
        if (serializeJson(doc, file) == 0)
        {
            LogHandler::error(Tags::Settings, "Failed to write to motion profiles file");
            file.close();
            xSemaphoreGive(m_motionMutex);
            saving = false;
            return false;
        }

        xSemaphoreGive(m_motionMutex);
        saving = false;
        return true;
    }

    static bool loadChannels(bool loadDefault, JsonObject json = JsonObject())
    {

        MotorType motorType;
        DeviceType deviceType;
        m_settingsFactory->getValue(MOTOR_TYPE_SETTING, motorType);
        m_settingsFactory->getValue(DEVICE_TYPE, deviceType);
        // Init motor type BEFORE loading the channels else it will load the defaults
        channelMap.init(m_settingsFactory->getTcodeVersion(), motorType, deviceType);

        LogHandler::info(Tags::Settings, "Loading channel profile");
        return loadSettingsJson(CHANNELS_SETTINGS_PATH, loadDefault, m_channelsMutex, [](const JsonObject json, bool &mutableLoadDefault) -> bool
                                {

            JsonArray channelProfileObj = json[CHANNEL_PROFILE].as<JsonArray>();

            if(channelProfileObj.isNull()) {
                LogHandler::info(Tags::Settings, "No channel profile stored, loading default");
                mutableLoadDefault = true;
            } else {
                for (JsonObject profileObj : channelProfileObj) {
                    const char* name = profileObj[CHANNEL_NAME];
                    Channel* channel = channelMap.get(name);
                    if(!channel)
                    {
                        LogHandler::error(Tags::Settings, "Channel missing from stored profile: %s", name);
                        continue;
                    }
                    channel->userMin = profileObj[CHANNEL_USER_MIN] | TCODE_MIN;
                    channel->userMid = profileObj[CHANNEL_USER_MID] | TCODE_MID;
                    channel->userMax = profileObj[CHANNEL_USER_MAX] | TCODE_MAX;
                    channel->rangeLimitEnabled = profileObj[CHANNEL_RANGE_LIMIT_ENABLED];
                    LogHandler::debug(Tags::Settings, "Loading channel profile '%s' from settings", name);
                }
            }
        return true; }, saveChannels, json);
    }

    static bool saveChannels(JsonObject json = JsonObject())
    {
        LogHandler::info(Tags::Settings, "Save channel profile file");
        saving = true;
        xSemaphoreTake(m_channelsMutex, portMAX_DELAY);
        if (!LittleFS.exists(CHANNELS_SETTINGS_PATH))
        {
            LogHandler::error(Tags::Settings, "Channel profile file did not exist whan saving.");
            saving = false;
            xSemaphoreGive(m_channelsMutex);
            return false;
        }
        if (!json.isNull())
        { // If passed in, load the json into memory before flushing it to disk.
            // WARNING: watchout for the mutex taken in this method. Changing these parameters below may result in hard locks.
            loadChannels(false, json); // DO NOT PASS loadDefault as true else infinit loop
        }
        JsonDocument doc; // serializeSize
        for (int i = 0; i < channelMap.count(); i++)
        {
            Channel *channel = channelMap.get(i);
            doc[CHANNEL_PROFILE][i][CHANNEL_NAME] = channel->Name;
            doc[CHANNEL_PROFILE][i][CHANNEL_USER_MIN] = channel->userMin;
            doc[CHANNEL_PROFILE][i][CHANNEL_USER_MID] = channel->userMid;
            doc[CHANNEL_PROFILE][i][CHANNEL_USER_MAX] = channel->userMax;
            doc[CHANNEL_PROFILE][i][CHANNEL_RANGE_LIMIT_ENABLED] = channel->rangeLimitEnabled;
            if (initialized)
            {
                sendMessage(SettingProfile::ChannelRanges, CHANNEL_PROFILE);
            }
        }
        File file = LittleFS.open(CHANNELS_SETTINGS_PATH, FILE_WRITE);
        if (serializeJson(doc, file) == 0)
        {
            LogHandler::error(Tags::Settings, "Failed to write to channel profile file");
            file.close();
            xSemaphoreGive(m_channelsMutex);
            saving = false;
            return false;
        }

        xSemaphoreGive(m_channelsMutex);
        saving = false;
        return true;
    }

    static std::vector<MotionChannel> &getMotionChannels()
    {
        return motionProfiles[motionSelectedProfileIndex].channels;
    }

    static bool getMotionEnabled()
    {
        return motionEnabled;
    }
    static void setMotionEnabled(const bool &newValue)
    {
        setValue(newValue, motionEnabled, SettingProfile::MotionProfile, MOTION_ENABLED);
    }
    static bool getMotionPaused()
    {
        return motionPaused;
    }
    static void setMotionPaused(const bool &newValue)
    {
        setValue(newValue, motionPaused, SettingProfile::MotionProfile, MOTION_PAUSED);
    }

    static int getMotionDefaultProfileIndex()
    {
        return motionDefaultProfileIndex;
    }
    static void setMotionProfileName(const char newValue[MAX_MOTION_PROFILE_NAME_LENGTH])
    {
        strcpy(motionProfiles[motionSelectedProfileIndex].motionProfileName, newValue);
    }

    // static int getMotionUpdateGlobal(const char name[3])
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionUpdateGlobal;
    // }
    // static void setMotionUpdateGlobal(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionUpdateGlobal, "motionGenerator", "motionUpdateGlobal");
    // }
    // static int getMotionPeriodGlobal()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionPeriodGlobal;
    // }
    // static void setMotionPeriodGlobal(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionPeriodGlobal, "motionGenerator", "motionPeriodGlobal");
    // }
    // static int getMotionAmplitudeGlobal()
    //  {
    //     return motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobal;
    // }
    // static void setMotionAmplitudeGlobal(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobal, "motionGenerator", "motionAmplitudeGlobal");
    // }
    // static int getMotionOffsetGlobal()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionOffsetGlobal;
    // }
    // static void setMotionOffsetGlobal(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionOffsetGlobal, "motionGenerator", "motionOffsetGlobal");
    // }
    // static float getMotionPhaseGlobal()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionPhaseGlobal;
    // }
    // static void setMotionPhaseGlobal(const float& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionPhaseGlobal, "motionGenerator", "motionPhaseGlobal");
    // }
    // static bool getMotionReversedGlobal()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionReversedGlobal;
    // }
    // static void setMotionReversedGlobal(const bool& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionReversedGlobal, "motionGenerator", "motionReversedGlobal");
    // }
    // static bool getMotionPeriodGlobalRandom()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandom;
    // }
    // static void setMotionPeriodGlobalRandom(const bool& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandom, "motionGenerator", "motionPeriodGlobalRandom");
    // }
    // static int getMotionPeriodGlobalRandomMin()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandomMin;
    // }
    // static void setMotionPeriodGlobalRandomMin(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandomMin, "motionGenerator", "motionPeriodGlobalRandomMin");
    // }
    // static int getMotionPeriodGlobalRandomMax()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandomMax;
    // }
    // static void setMotionPeriodGlobalRandomMax(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionPeriodGlobalRandomMax, "motionGenerator", "motionPeriodGlobalRandomMax");
    // }
    // static bool getMotionAmplitudeGlobalRandom()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandom ;
    // }
    // static void setMotionAmplitudeGlobalRandom(const bool& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandom, "motionGenerator", "motionAmplitudeGlobalRandom");
    // }
    // static int getMotionAmplitudeGlobalRandomMin()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandomMin;
    // }
    // static void setMotionAmplitudeGlobalRandomMin(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandomMin = newValue, "motionGenerator", "motionAmplitudeGlobalRandomMin");
    // }
    // static int getMotionAmplitudeGlobalRandomMax()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandomMax;
    // }
    // static void setMotionAmplitudeGlobalRandomMax(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionAmplitudeGlobalRandomMax = newValue, "motionGenerator", "motionAmplitudeGlobalRandomMax");
    // }
    // static bool getMotionOffsetGlobalRandom()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandom;
    // }
    // static void setMotionOffsetGlobalRandom(const bool& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandom = newValue, "motionGenerator", "motionOffsetGlobalRandom");
    // }
    // static int getMotionOffsetGlobalRandomMin()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandomMin;
    // }
    // static void setMotionOffsetGlobalRandomMin(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandomMin, "motionGenerator", "motionOffsetGlobalRandomMin");
    // }
    // static int getMotionOffsetGlobalRandomMax()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandomMax;
    // }
    // static void setMotionOffsetGlobalRandomMax(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionOffsetGlobalRandomMax = newValue, "motionGenerator", "motionOffsetGlobalRandomMax");
    // }
    // static int getMotionRandomChangeMin()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionRandomChangeMin;
    // }
    // static void setMotionRandomChangeMin(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionRandomChangeMin, "motionGenerator", "motionRandomChangeMin");
    // }
    // static int getMotionRandomChangeMax()
    // {
    //     return motionProfiles[motionSelectedProfileIndex].motionRandomChangeMax;
    // }
    // static void setMotionRandomChangeMax(const int& newValue)
    // {
    //     setValue(newValue, motionProfiles[motionSelectedProfileIndex].motionRandomChangeMax, "motionGenerator", "motionRandomChangeMax");
    // }

    static int motionProfileExists(const char *profile)
    {
        for (size_t i = 0; i < MAX_MOTION_PROFILE_COUNT; i++)
        {
            if (strcmp(motionProfiles[i].motionProfileName, profile) == 0)
                return (int)i;
        }
        return -1;
    }

    static void setMotionDefaults()
    {
        setMotionEnabled(false);
        auto motionProfile = MotionProfile(motionSelectedProfileIndex + 1);
        setMotionProfile(motionProfile, motionSelectedProfileIndex);
    }

    static void setMotionProfile(const char profile[MAX_MOTION_PROFILE_NAME_LENGTH])
    {
        auto index = motionProfileExists(profile);
        if (index < 0)
        {
            LogHandler::error(Tags::Settings, "Motion profile %s does not exist", profile);
            return;
        }
        setMotionProfile(index);
    }

    static void setMotionProfile(const int &index)
    {
        if (index < 0 || index > MAX_MOTION_PROFILE_COUNT - 1)
        {
            LogHandler::error(Tags::Settings, "Invalid motion profile index: %ld", index);
            return;
        }
        auto newProfile = motionProfiles[index];
        setMotionProfile(newProfile, index);
    }

    static void setMotionProfile(const MotionProfile &profile, int profileIndex)
    {
        if (profileIndex < 0 || profileIndex > MAX_MOTION_PROFILE_COUNT - 1)
        {
            LogHandler::error(Tags::Settings, "Invalid motion profile index: %ld", profileIndex);
            return;
        }
        // m_settingsFactory->setValue(MOTION_PROFILE_SELECTED_INDEX, profileIndex);
        setValue(profileIndex, motionSelectedProfileIndex, SettingProfile::MotionProfile, MOTION_PROFILE_SELECTED_INDEX);
    }

    static void cycleMotionProfile()
    {
        if (!getMotionEnabled())
        {
            setMotionEnabled(true);
            return;
        }
        uint8_t newProfileIndex = motionSelectedProfileIndex + 1;
        if (newProfileIndex > MAX_MOTION_PROFILE_COUNT - 1)
        {
            newProfileIndex = 0;
            setMotionEnabled(false);
        }
        auto newProfile = motionProfiles[newProfileIndex];
        setMotionProfile(newProfile, newProfileIndex);
    }

    static const bool readFile(char *&buf, const char *path)
    {
        if (!LittleFS.exists(path))
        {
            LogHandler::error(Tags::Settings, "Path did not exist when reading contents: %s", path);
            return false;
        }
        File file = LittleFS.open(path, "r");
        printFree();
        String fileStr = file.readString();
        // buf = static_cast<char*>(malloc(fileStr.length() + 1));
        printFree();
        LogHandler::info(Tags::Settings, "Create buffer: %u", fileStr.length());
        buf = new char[fileStr.length() + 1];
        strcpy(buf, fileStr.c_str());
        return true;
    }

    static const int getDeserializeSize()
    {
        return deserializeSize;
    }

    // static void processTCodeJson(char *outbuf, const char *tcodeJson)
    // {
    //     StaticJsonDocument<512> doc;
    //     DeserializationError error = deserializeJson(doc, tcodeJson);
    //     if (error)
    //     {
    //         LogHandler::error(Tags::Settings, "Failed to read udp jsonobject, using default configuration");
    //         outbuf[0] = {0};
    //         return;
    //     }
    //     JsonArray arr = doc.as<JsonArray>();
    //     char buffer[MAX_COMMAND] = "";
    //     for (JsonObject repo : arr)
    //     {
    //         const char *channel = repo["c"];
    //         int value = repo["v"];
    //         if (channel != nullptr && value > 0)
    //         {
    //             if (buffer[0] == '\0')
    //             {
    //                 // Serial.println("tcode empty");
    //                 strcpy(buffer, channel);
    //             }
    //             else
    //             {
    //                 strcat(buffer, channel);
    //             }
    //             // Serial.print("channel: ");
    //             // Serial.print(channel);
    //             // Serial.print(" value: ");
    //             // Serial.println(value);
    //             char integer_string[4];
    //             sprintf(integer_string, SettingsHandler::TCodeVersionEnum == TCodeVersion::v0_2 ? "%03d" : "%04d", SettingsHandler::calculateRange(name, value));
    //             // pad(integer_string);
    //             // sprintf(integer_string, "%d", SettingsHandler::calculateRange(name, value));
    //             // Serial.print("integer_string");
    //             // Serial.println(integer_string);
    //             strcat(buffer, integer_string);
    //             int speed = repo["s"];
    //             int interval = repo["i"];
    //             if (interval > 0)
    //             {
    //                 char interval_string[5];
    //                 sprintf(interval_string, "%d", interval);
    //                 strcat(buffer, "I");
    //                 strcat(buffer, interval_string);
    //             }
    //             else if (speed > 0)
    //             {
    //                 char speed_string[5];
    //                 sprintf(speed_string, "%d", speed);
    //                 strcat(buffer, "S");
    //                 strcat(buffer, speed_string);
    //             }
    //             strcat(buffer, " ");
    //             // Serial.print("buffer ");
    //             // Serial.println(buffer);
    //         }
    //     }
    //     strcpy(outbuf, buffer);
    //     strcat(outbuf, "\n");
    //     // Serial.print("outbuf ");
    //     // Serial.println(outbuf);
    // }

    static bool waitForI2CDevices(const int &i2cAddress = 0)
    {
        int tries = 0;
        if (i2cAddress)
            LogHandler::info(Tags::Settings, "Looking for I2c address: %ld", i2cAddress);
        while ((systemI2CAddresses.size() == 0 || i2cAddress) && tries <= 3)
        {
            tries++;
            I2CScan();
            if (i2cAddress && std::find(systemI2CAddresses.begin(), systemI2CAddresses.end(), i2cAddress) != systemI2CAddresses.end())
            {
                return true;
            }
            else if (i2cAddress)
            {
                LogHandler::info(Tags::Settings, "I2c address: %ld not found. trying again...", i2cAddress);
            }
            else if (systemI2CAddresses.size() == 0)
            {
                LogHandler::info(Tags::Settings, "No I2C devices found in system, trying again...");
            }
            if (tries >= 3)
            {
                if (i2cAddress)
                {
                    LogHandler::error(Tags::Settings, "I2c address: %ld timed out.", i2cAddress);
                }
                else
                {
                    LogHandler::error(Tags::Settings, "No I2C devices found in system");
                }
                return false;
            }
            vTaskDelay(1000 / portTICK_PERIOD_MS);
        }
        return true;
    }

    static bool I2CScan()
    {
        systemI2CAddresses.clear();
        byte error, address;
        int nDevices;
        LogHandler::info(Tags::Settings, "Scanning for I2C...");
        nDevices = 0;
        int8_t sdaPin = I2C_SDA_PIN_DEFAULT;
        m_settingsFactory->getValue(I2C_SDA_PIN, sdaPin);
        int8_t sclPin = I2C_SCL_PIN_DEFAULT;
        m_settingsFactory->getValue(I2C_SCL_PIN, sclPin);
        if (sdaPin < 0 || sclPin < 0)
        {
            LogHandler::debug(Tags::Settings, "SDA or SCL is disabled when scaning for I2C devices sdaPin: %d, sclPin: %d", sdaPin, sclPin);
            return false;
        }
        Wire.begin(sdaPin, sclPin);
        for (address = 1; address < 127; address++)
        {
            Wire.beginTransmission(address);
            error = Wire.endTransmission();
            if (error == 0)
            {
                // Serial.print("I2C device found at address 0x");
                //  if (address<16)
                //  {
                //  	Serial.print("0");
                //  }
                //  Serial.println(address,HEX);

                // std::stringstream I2C_Address_String;
                // I2C_Address_String << "0x" << std::hex << address;
                // std::string foundAddress = I2C_Address_String.str();

                char buf[10];
                hexToString(address, buf);
                LogHandler::info(Tags::Settings, "I2C device found at address %s, byte %ld", buf, address);

                systemI2CAddresses.push_back((int)address);
                nDevices++;
            }
            else if (error == 4)
            {
                Serial.print("Unknow error at address 0x");
                if (address < 16)
                {
                    Serial.print("0");
                }
                Serial.println(address, HEX);
                // std::stringstream I2C_Address_String;
                // I2C_Address_String << "0x" << std::hex << address;
                // std::string foundAddress = I2C_Address_String.str();
                // LogHandler::error(Tags::Settings, "Unknow error at address %s", foundAddress);
            }
        }
        if (nDevices == 0)
        {
            LogHandler::info(Tags::Settings, "No I2C devices found");
            return false;
        }
        return true;
    }

    static Channel *getChannel(const char *name)
    {
        return channelMap.get(name);
    }

    static uint16_t getChannelMin(const char *name)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[getChannelMin] Invalid name for current map: %s", name);
            return TCODE_MIN;
        }
        return channelProfile->min;
    }

    static uint16_t getChannelMax(const char *name)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[getChannelMax] Invalid name for current map: %s", name);
            return TCODE_MAX;
        }
        return channelProfile->max;
    }

    static uint16_t getChannelUserMin(const char *name)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[getChannelUserMin] Invalid name for current map: %s", name);
            return TCODE_MIN;
        }
        return channelProfile->userMin;
    }

    static uint16_t getChannelUserMax(const char *name)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[getChannelUserMax] Invalid name for current map: %s", name);
            return TCODE_MAX;
        }
        return channelProfile->userMax;
    }

    static void setChannelMin(const char *name, uint16_t value)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[setChannelMin] Invalid name for current map: %s", name);
            return;
        }
        channelProfile->userMin = value;
    }

    static void setChannelMax(const char *name, uint16_t value)
    {
        Channel *channelProfile = channelMap.get(name);
        if (!channelProfile)
        {
            LogHandler::error(Tags::Settings, "[setChannelMax] Invalid name for current map: %s", name);
            return;
        }
        channelProfile->userMax = value;
    }

    static void setChannelRangesEnabled(bool enabled)
    {
        channelRangesEnabled = enabled;
        sendMessage(SettingProfile::ChannelRanges, "channelRangesEnabled");
    }
    static bool getChannelRangesEnabled()
    {
        return channelRangesEnabled;
    }

private:
    static SettingsFactory *m_settingsFactory;
    static SemaphoreHandle_t m_motionMutex;
    static SemaphoreHandle_t m_channelsMutex;
    static SemaphoreHandle_t m_wifiMutex;
    static SemaphoreHandle_t m_buttonsMutex;
    static SemaphoreHandle_t m_settingsMutex;
    static SETTING_STATE_FUNCTION_PTR_T message_callback;
    // Use http://arduinojson.org/assistant to compute the capacity.
    // static const size_t readCapacity = JSON_OBJECT_SIZE(100) + 2000;
    // static const size_t saveCapacity = JSON_OBJECT_SIZE(100);
    static const int deserializeSize = 32768;
    static const int serializeSize = 24576;
    // 3072

    static bool motionEnabled;
    static int motionSelectedProfileIndex;
    static int motionDefaultProfileIndex;
    // static MotionProfile motionProfiles[maxMotionProfileCount];

    // static bool voiceEnabled;
    // static bool voiceMuted;
    // static int voiceWakeTime ;
    // static int voiceVolume;

    //     static bool update(JsonObject json)
    //     {
    //         logLevel = (LogLevel)(json["logLevel"] | 2);
    //         LogHandler::setLogLevel(logLevel);
    //         LogHandler::debug(Tags::Settings, "Load Json: Memory usage: %u bytes", json.memoryUsage());

    //         boardType = (BoardType)(json["boardType"] | (uint8_t)BoardType::DEVKIT);

    //         if(isBoardType(BoardType::CRIMZZON) || isBoardType(BoardType::ISAAC)) {
    //             TCodeVersionEnum = TCodeVersion::v0_3;
    //             TCodeVersionName = TCodeVersionMapper(TCodeVersionEnum);
    //         }
    // std::vector<String> includesVec;
    // setValue(json, includesVec, "log", "log-include-tags");
    // LogHandler::setIncludes(includesVec);

    // std::vector<String> excludesVec;
    // setValue(json, excludesVec, "log", "log-exclude-tags");
    // LogHandler::setExcludes(excludesVec);

    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             TCodeVersionEnum = (TCodeVersion)(json["TCodeVersion"] | 1);
    //             TCodeVersionName = TCodeVersionMapper(TCodeVersionEnum);
    //         }

    //         channelMap.init(TCodeVersionEnum, motorType);

    // #if MOTOR_TYPE == 1
    //         for (auto x : ChannelMapBLDC) {
    //             currentChannels.push_back(x);
    //         }
    // #else
    //         currentChannels.clear();
    //         if(TCodeVersionEnum == TCodeVersion::v0_2) {
    //             // for (size_t i = 0; i < (sizeof(ChannelMapV2)/sizeof(Channel)); i++) {
    //             //     currentChannels.push_back(ChannelMapV2[i]);
    //             // }
    //             for (auto x : ChannelMapV2) {
    //                 currentChannels.push_back(x);
    //             }
    //         } else {
    //             for (auto x : ChannelMapV3) {
    //                 currentChannels.push_back(x);
    //             }
    //         }
    // #endif

    //         int tcodeMax = TCodeVersionEnum == TCodeVersion::v0_2 ? 999 : 9999;
    //         for (size_t i = 0; i < currentChannels.size(); i++)
    //         {
    //             uint16_t min = json["channelRanges"][currentChannels[i].Name]["min"].as<uint16_t>();
    //             uint16_t max = json["channelRanges"][currentChannels[i].Name]["max"].as<uint16_t>();
    //             currentChannels[i].min = !min ? 1 : min;
    //             currentChannels[i].max = !max ? tcodeMax : max;
    //         }

    //         sendMessage("channelRanges", "channelRanges");// TODO: channelranges should be in its own json

    //         udpServerPort = json["udpServerPort"] | 8000;
    //         webServerPort = json["webServerPort"] | 80;
    //         const char *hostnameTemp = json["hostname"] | "tcode";
    //         if (hostnameTemp != nullptr)
    //             strcpy(hostname, hostnameTemp);
    //         const char *friendlyNameTemp = json["friendlyName"] | "ESP32 TCode";
    //         if (friendlyNameTemp != nullptr)
    //             strcpy(friendlyName, friendlyNameTemp);

    //         bluetoothEnabled = json["bluetoothEnabled"] | false;

    //         // Servo motors//////////////////////////////////////////////////////////////////////////////////
    //         pitchFrequencyIsDifferent = json["pitchFrequencyIsDifferent"];
    //         msPerRad = json["msPerRad"] | 637;
    //         servoFrequency = json["servoFrequency"] | 50;
    //         pitchFrequency = json[pitchFrequencyIsDifferent ? "pitchFrequency" : "servoFrequency"] | servoFrequency;
    //         sr6Mode = json["sr6Mode"];

    //         RightServo_ZERO = json["RightServo_ZERO"] | 1500;
    //         LeftServo_ZERO = json["LeftServo_ZERO"] | 1500;
    //         RightUpperServo_ZERO = json["RightUpperServo_ZERO"] | 1500;
    //         LeftUpperServo_ZERO = json["LeftUpperServo_ZERO"] | 1500;
    //         PitchLeftServo_ZERO = json["PitchLeftServo_ZERO"] | 1500;
    //         PitchRightServo_ZERO = json["PitchRightServo_ZERO"] | 1500;

    //         BLDC_UsePWM = json["BLDC_UsePWM"] | false; // Must be before pinout is set
    //         BLDC_UseMT6701 = json["BLDC_UseMT6701"] | true;
    //         BLDC_UseHallSensor = json["BLDC_UseHallSensor"] | false;
    //         BLDC_Pulley_Circumference = json["BLDC_Pulley_Circumference"] | 60;
    //         BLDC_MotorA_Voltage = round2(json["BLDC_MotorA_Voltage"] | 20.0);
    //         BLDC_MotorA_Current = round2(json["BLDC_MotorA_Current"] | 1.0);
    //         BLDC_MotorA_ParametersKnown = json["BLDC_MotorA_ParametersKnown"] | false;
    //         BLDC_MotorA_ZeroElecAngle = round2(json["BLDC_MotorA_ZeroElecAngle"] | 0.00);
    //         BLDC_RailLength = json["BLDC_RailLength"] | 125;
    //         BLDC_StrokeLength = json["BLDC_StrokeLength"] | 120;

    //         setBoardPinout(json);

    //         if(isBoardType(BoardType::CRIMZZON)) {
    //             heaterResolution = json["heaterResolution"] | 8;
    //             caseFanResolution = json["caseFanResolution"] | 10;
    //             caseFanFrequency = json["caseFanFrequency"] | 25;
    //             Display_Screen_Height = json["Display_Screen_Height"] | 32;
    //         }

    //         twistFrequency = json["twistFrequency"] | 50;
    //         squeezeFrequency = json["squeezeFrequency"] | 50;
    //         valveFrequency = json["valveFrequency"] | 50;
    //         continuousTwist = json["continuousTwist"];
    //         feedbackTwist = json["feedbackTwist"];
    //         analogTwist = json["analogTwist"];
    //         TwistServo_ZERO = json["TwistServo_ZERO"] | 1500;
    //         ValveServo_ZERO = json["ValveServo_ZERO"] | 1500;
    //         SqueezeServo_ZERO = json["Squeeze_ZERO"] | 1500;

    //         staticIP = json["staticIP"];
    //         const char *localIPTemp = json["localIP"] | "192.168.0.150";
    //         if (localIPTemp != nullptr)
    //             strcpy(localIP, localIPTemp);
    //         const char *gatewayTemp = json["gateway"] | "192.168.0.1";
    //         if (gatewayTemp != nullptr)
    //             strcpy(gateway, gatewayTemp);
    //         const char *subnetTemp = json["subnet"] | "255.255.255.0";
    //         if (subnetTemp != nullptr)
    //             strcpy(subnet, subnetTemp);
    //         const char *dns1Temp = json["dns1"] | "8.8.8.8";
    //         if (dns1Temp != nullptr)
    //             strcpy(dns1, dns1Temp);
    //         const char *dns2Temp = json["dns2"] | "8.8.4.4";
    //         if (dns2Temp != nullptr)
    //             strcpy(dns2, dns2Temp);

    //         autoValve = json["autoValve"];
    //         inverseValve = json["inverseValve"];
    //         valveServo90Degrees = json["valveServo90Degrees"];
    //         inverseStroke = json["inverseStroke"];
    //         inversePitch = json["inversePitch"];
    //         lubeEnabled = json["lubeEnabled"];
    //         lubeAmount = json["lubeAmount"] | 255;
    //         displayEnabled = json["displayEnabled"] | true;
    //         sleeveTempDisplayed = json["sleeveTempDisplayed"];
    //         internalTempDisplayed = json["internalTempDisplayed"];
    //         versionDisplayed = json["versionDisplayed"] | true;
    //         Display_Screen_Width = json["Display_Screen_Width"] | 128;
    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             Display_Screen_Height = json["Display_Screen_Height"] | 64;
    //         }
    //         const char *Display_I2C_AddressTemp = json["Display_I2C_Address"] | "0x3c";
    //         if (Display_I2C_AddressTemp != nullptr)
    //             Display_I2C_Address = (int)strtol(Display_I2C_AddressTemp, NULL, 0);
    //         Display_Rst_PIN = json["Display_Rst_PIN"] | -1;

    //         tempSleeveEnabled = json["tempSleeveEnabled"];
    //         heaterThreshold = json["heaterThreshold"] | 5.0;
    //         heaterFrequency = json["heaterFrequency"] | 50;
    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             heaterResolution = json["heaterResolution"] | 8;
    //         }
    //         TargetTemp = json["TargetTemp"] | 40.0;
    //         HeatPWM = json["HeatPWM"] | 255;
    //         HoldPWM = json["HoldPWM"] | 110;

    //         tempInternalEnabled = json["tempInternalEnabled"];
    //         fanControlEnabled = json["fanControlEnabled"];
    //         internalTempForFan = json["internalTempForFan"] | 30.0;
    //         internalMaxTemp = json["internalMaxTemp"] | 50.0;

    //         batteryLevelEnabled = json["batteryLevelEnabled"];
    //         batteryLevelNumeric = json["batteryLevelNumeric"];
    //         batteryVoltageMax = json["batteryVoltageMax"] | 12.6;
    //         batteryCapacityMax = json["batteryCapacityMax"] | 3500;

    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             caseFanFrequency = json["caseFanFrequency"] | 25;
    //             caseFanResolution = json["caseFanResolution"] | 10;
    //         }
    //         caseFanMaxDuty = pow(2, caseFanResolution) - 1;

    //         lubeEnabled = json["lubeEnabled"];

    //         setValue(json, voiceEnabled, "voiceHandler", "voiceEnabled", false);
    //         setValue(json, voiceMuted, "voiceHandler", "voiceMuted", false);
    //         setValue(json, voiceVolume, "voiceHandler", "voiceVolume", 0);
    //         setValue(json, voiceWakeTime, "voiceHandler", "voiceWakeTime", 10);

    //         lastRebootReason = machine_reset_cause();
    //         LogHandler::debug(Tags::Settings, "Last reset reason: %s", SettingsHandler::lastRebootReason);

    //         LogUpdateDebug();
    //         return true;
    //     }

    //     static bool compileCommonJsonDocument(DynamicJsonDocument& doc)
    //     {
    //         // LogHandler::info(Tags::Settings, "Save settings");
    //         // Delete existing file, otherwise the configuration is appended to the file
    //         // Serial.print("LittleFS used: ");
    //         // Serial.println(LittleFS.usedBytes() + "/" + LittleFS.totalBytes());
    //         // if (!LittleFS.remove(userSettingsFilePath))
    //         // {
    //         //     LogHandler::error(Tags::Settings, "Failed to remove settings file: %s", userSettingsFilePath);
    //         // }
    //         // File file = LittleFS.open(userSettingsFilePath, FILE_WRITE);
    //         // if (!file)
    //         // {
    //         //     LogHandler::error(Tags::Settings, "Failed to create settings file: %s", userSettingsFilePath);
    //         //     return false;
    //         // }

    //         // // Allocate a temporary docdocument
    //         // DynamicdocDocument doc(serializeSize);

    //         doc["boardType"] = (uint8_t)boardType;
    //         doc["logLevel"] = (int)logLevel;
    //         LogHandler::setLogLevel(logLevel);
    //         // Serial.println("logLevel: ");
    //         // Serial.println((int)logLevel);
    //         // Serial.println( doc["logLevel"] .as<int>());
    //         // Serial.println((int)doc["logLevel"]);

    //         // std::vector<const char*> tags;
    //         //  tags.push_back(Tags::DisplayHandler);
    //         //  tags.push_back(Tags::BLDCHandler);
    //         //  tags.push_back(Tags::ServoHandler3);
    //         // LogHandler::setTags(tags);

    //         for (size_t i = 0; i < currentChannels.size(); i++)
    //         {
    //             doc["channelRanges"][currentChannels[i].Name]["min"] = currentChannels[i].min;
    //             doc["channelRanges"][currentChannels[i].Name]["max"] = currentChannels[i].max;
    //             // LogHandler::debug(Tags::Settings, "save %s min: %i", currentChannels[i].Name, doc["channelRanges"][currentChannels[i].Name]["min"].as<int>());
    //             // LogHandler::debug(Tags::Settings, "save %s max: %i", currentChannels[i].Name, doc["channelRanges"][currentChannels[i].Name]["max"].as<int>());
    //         }

    //         if (!tempInternalEnabled)
    //         {
    //             internalTempDisplayed = false;
    //             fanControlEnabled = false;
    //         }
    //         if (!tempSleeveEnabled)
    //         {
    //             sleeveTempDisplayed = false;
    //         }
    //         doc["fullBuild"] = fullBuild;
    //         doc["TCodeVersion"] = (int)TCodeVersionEnum;

    //         doc["udpServerPort"] = udpServerPort;
    //         doc["webServerPort"] = webServerPort;
    //         doc["hostname"] = hostname;
    //         doc["friendlyName"] = friendlyName;
    //         doc["bluetoothEnabled"] = bluetoothEnabled;
    //         doc["pitchFrequencyIsDifferent"] = pitchFrequencyIsDifferent;
    //         doc["msPerRad"] = msPerRad;
    //         doc["servoFrequency"] = servoFrequency;
    //         doc["pitchFrequency"] = pitchFrequency;
    //         doc["valveFrequency"] = valveFrequency;
    //         doc["twistFrequency"] = twistFrequency;
    //         doc["squeezeFrequency"] = squeezeFrequency;
    //         doc["continuousTwist"] = continuousTwist;
    //         doc["feedbackTwist"] = feedbackTwist;
    //         doc["analogTwist"] = analogTwist;
    //         doc["TwistFeedBack_PIN"] = TwistFeedBack_PIN;
    //         doc["RightServo_PIN"] = RightServo_PIN;
    //         doc["LeftServo_PIN"] = LeftServo_PIN;
    //         doc["RightUpperServo_PIN"] = RightUpperServo_PIN;
    //         doc["LeftUpperServo_PIN"] = LeftUpperServo_PIN;
    //         doc["PitchLeftServo_PIN"] = PitchLeftServo_PIN;
    //         doc["PitchRightServo_PIN"] = PitchRightServo_PIN;
    //         doc["ValveServo_PIN"] = ValveServo_PIN;
    //         doc["TwistServo_PIN"] = TwistServo_PIN;
    //         doc["Squeeze_PIN"] = Squeeze_PIN;
    //         doc["Vibe0_PIN"] = Vibe0_PIN;
    //         doc["Vibe1_PIN"] = Vibe1_PIN;
    //         doc["Vibe2_PIN"] = Vibe2_PIN;
    //         doc["Vibe3_PIN"] = Vibe3_PIN;
    //         doc["Case_Fan_PIN"] = Case_Fan_PIN;
    //         doc["LubeButton_PIN"] = LubeButton_PIN;
    //         doc["Internal_Temp_PIN"] = Internal_Temp_PIN;

    //         doc["BLDC_UsePWM"] = BLDC_UsePWM;
    //         doc["BLDC_UseMT6701"] = BLDC_UseMT6701;
    //         doc["BLDC_UseHallSensor"] = BLDC_UseHallSensor;
    //         doc["BLDC_Pulley_Circumference"] = BLDC_Pulley_Circumference;
    //         doc["BLDC_Encoder_PIN"] = BLDC_Encoder_PIN;
    //         doc["BLDC_ChipSelect_PIN"] = BLDC_ChipSelect_PIN;
    //         doc["BLDC_Enable_PIN"] = BLDC_Enable_PIN;
    //         doc["BLDC_HallEffect_PIN"] = BLDC_HallEffect_PIN;
    //         doc["BLDC_PWMchannel1_PIN"] = BLDC_PWMchannel1_PIN;
    //         doc["BLDC_PWMchannel2_PIN"] = BLDC_PWMchannel2_PIN;
    //         doc["BLDC_PWMchannel3_PIN"] = BLDC_PWMchannel3_PIN;
    //         doc["BLDC_MotorA_Voltage"] = round2(BLDC_MotorA_Voltage);
    //         doc["BLDC_MotorA_Current"] = round2(BLDC_MotorA_Current);
    //         doc["BLDC_MotorA_ParametersKnown"] = BLDC_MotorA_ParametersKnown;
    //         doc["BLDC_MotorA_ZeroElecAngle"] = round2(BLDC_MotorA_ZeroElecAngle);
    //         doc["BLDC_RailLength"] = BLDC_RailLength;
    //         doc["BLDC_StrokeLength"] = BLDC_StrokeLength;

    //         LogHandler::debug(Tags::Settings, "save %s max: %f", "BLDC_MotorA_Voltage", doc["BLDC_MotorA_Current"].as<float>());

    //         doc["staticIP"] = staticIP;
    //         doc["localIP"] = localIP;
    //         doc["gateway"] = gateway;
    //         doc["subnet"] = subnet;
    //         doc["dns1"] = dns1;
    //         doc["dns2"] = dns2;

    //         doc["sr6Mode"] = sr6Mode;
    //         doc["RightServo_ZERO"] = RightServo_ZERO;
    //         doc["LeftServo_ZERO"] = LeftServo_ZERO;
    //         doc["RightUpperServo_ZERO"] = RightUpperServo_ZERO;
    //         doc["LeftUpperServo_ZERO"] = LeftUpperServo_ZERO;
    //         doc["PitchLeftServo_ZERO"] = PitchLeftServo_ZERO;
    //         doc["PitchRightServo_ZERO"] = PitchRightServo_ZERO;
    //         doc["TwistServo_ZERO"] = TwistServo_ZERO;
    //         doc["ValveServo_ZERO"] = ValveServo_ZERO;
    //         doc["Squeeze_ZERO"] = SqueezeServo_ZERO;
    //         doc["autoValve"] = autoValve;
    //         doc["inverseValve"] = inverseValve;
    //         doc["valveServo90Degrees"] = valveServo90Degrees;
    //         doc["inverseStroke"] = inverseStroke;
    //         doc["inversePitch"] = inversePitch;
    //         doc["lubeAmount"] = lubeAmount;
    //         doc["lubeEnabled"] = lubeEnabled;
    //         doc["displayEnabled"] = displayEnabled;
    //         doc["sleeveTempDisplayed"] = sleeveTempDisplayed;
    //         doc["versionDisplayed"] = versionDisplayed;
    //         doc["internalTempDisplayed"] = internalTempDisplayed;
    //         doc["tempSleeveEnabled"] = tempSleeveEnabled;
    //         doc["Display_Screen_Width"] = Display_Screen_Width;
    //         doc["Display_Screen_Height"] = Display_Screen_Height;
    //         doc["TargetTemp"] = TargetTemp;
    //         doc["HeatPWM"] = HeatPWM;
    //         doc["HoldPWM"] = HoldPWM;
    //         std::stringstream Display_I2C_Address_String;
    //         Display_I2C_Address_String << "0x" << std::hex << Display_I2C_Address;
    //         doc["Display_I2C_Address"] = Display_I2C_Address_String.str();
    //         doc["Display_Rst_PIN"] = Display_Rst_PIN;
    //         doc["Temp_PIN"] = Sleeve_Temp_PIN;
    //         doc["Heater_PIN"] = Heater_PIN;
    //         // doc["heaterFailsafeTime"] = String(heaterFailsafeTime);
    //         doc["heaterThreshold"] = heaterThreshold;
    //         doc["heaterResolution"] = heaterResolution;
    //         doc["heaterFrequency"] = heaterFrequency;
    //         doc["fanControlEnabled"] = fanControlEnabled;
    //         doc["caseFanFrequency"] = caseFanFrequency;
    //         doc["caseFanResolution"] = caseFanResolution;
    //         doc["internalTempForFan"] = internalTempForFan;
    //         doc["internalMaxTemp"] = internalMaxTemp;
    //         doc["tempInternalEnabled"] = tempInternalEnabled;

    //         doc["batteryLevelEnabled"] = batteryLevelEnabled;
    //         //doc["Battery_Voltage_PIN"] = Battery_Voltage_PIN;
    //         doc["batteryLevelNumeric"] = batteryLevelNumeric;
    //         doc["batteryVoltageMax"] = round2(batteryVoltageMax);
    //         doc["batteryCapacityMax"] = batteryCapacityMax;

    //         doc["voiceEnabled"] = voiceEnabled;
    //         doc["voiceMuted"] = voiceMuted;
    //         doc["voiceWakeTime"] = voiceWakeTime;
    //         doc["voiceVolume"] = voiceVolume;

    //         JsonArray includes = doc.createNestedArray("log-include-tags");
    //         std::vector<String> includesVec = LogHandler::getIncludes();
    //         for (int i = 0; i < includesVec.size(); i++)
    //         {
    //             includes.add(includesVec[i]);
    //         }

    //         JsonArray excludes = doc.createNestedArray("log-exclude-tags");
    //         std::vector<String> excludesVec = LogHandler::getExcludes();
    //         for (int i = 0; i < excludesVec.size(); i++)
    //         {
    //             excludes.add(excludesVec[i]);
    //         }

    //         LogHandler::debug(Tags::Settings, "isNull: %u", doc.isNull());
    //         if (doc.isNull())
    //         {
    //             LogHandler::error(Tags::Settings, "document is null!");
    //             // file.close();
    //             return false;
    //         }

    //         LogHandler::debug(Tags::Settings, "Memory usage: %u bytes", doc.memoryUsage());
    //         if (doc.memoryUsage() == 0)
    //         {
    //             LogHandler::error(Tags::Settings, "document is empty!");
    //             // file.close();
    //             return false;
    //         }

    //         LogHandler::debug(Tags::Settings, "Is overflowed: %u", doc.overflowed());
    //         if (doc.overflowed())
    //         {
    //             LogHandler::error(Tags::Settings, "document is overflowed! Increase serialize size: %u", doc.memoryUsage());
    //             // file.close();
    //             return false;
    //         }

    //         return true;
    //     }

    /// @brief Locks the mutex checks for an existing file and creates  it if it doesnt exist. Calls the callback function and gives the mutex.
    /// @param filepath
    /// @param mutableLoadDefault
    /// @param mutex
    /// @param jsonSize
    /// @param loadFunction
    /// @param json
    /// @return
    static bool loadSettingsJson(const char *filepath, bool loadDefault, SemaphoreHandle_t &mutex, std::function<bool(const JsonObject, bool &mutableLoadDefault)> loadFunction, std::function<bool(JsonObject)> saveFunction, JsonObject json = JsonObject())
    {
        JsonDocument doc; // jsonSize
        bool mutableLoadDefault = loadDefault;
        if (mutableLoadDefault || json.isNull())
        {
            xSemaphoreTake(mutex, portMAX_DELAY);
            if (!checkForFileAndLoad(filepath, doc, mutableLoadDefault))
            {
                xSemaphoreGive(mutex);
                return false;
            }
            json = doc.as<JsonObject>();
        }
        if (!loadFunction(json, mutableLoadDefault))
        {
            xSemaphoreGive(mutex);
            return false;
        }
        xSemaphoreGive(mutex);
        if (mutableLoadDefault)
            saveFunction(JsonObject());
        return true;
    }

    /// @brief Locks the mutex and validates the file exists. calls the calback and serializes the data in a file to disk. Releases the mutex.
    /// @param filepath
    /// @param mutex
    /// @param jsonSize
    /// @param saveFunction
    /// @param json
    /// @return
    static bool saveSettingsJson(const char *filepath, SemaphoreHandle_t &mutex, int jsonSize, std::function<bool(JsonDocument &)> saveFunction, std::function<bool(bool, JsonObject)> loadFunction, JsonObject json = JsonObject())
    {
        saving = true;
        xSemaphoreTake(mutex, portMAX_DELAY);
        LogHandler::debug(Tags::Settings, "Saving File: %s", filepath);
        bool loadBeforeSetting = false;
        if (!LittleFS.exists(filepath))
        {
            LogHandler::error(Tags::Settings, "File did not exist whan saving: %s", filepath);
            xSemaphoreGive(mutex);
            saving = false;
            return false;
        }
        else
        {
            if (!json.isNull())
            {
                LogHandler::debug(Tags::Settings, "Loading from input json: %s", filepath);
                xSemaphoreGive(mutex);
                if (!loadFunction(false, json))
                {
                    LogHandler::error(Tags::Settings, "File loading input json failed: %s", filepath);
                    return false;
                }
                xSemaphoreTake(mutex, portMAX_DELAY);
            }
            LogHandler::debug(Tags::Settings, "jsonSize: %ld", jsonSize);
            JsonDocument doc; // jsonSize
            if (!saveFunction(doc))
            {
                LogHandler::error(Tags::Settings, "Failed to compile JSON object: %s", filepath);
                xSemaphoreGive(mutex);
                saving = false;
                return false;
            }
            LogHandler::debug(Tags::Settings, "Doc overflowed: %u", doc.overflowed());
            // LogHandler::debug(Tags::Settings, "Doc memory: %u", doc.memoryUsage());
            // LogHandler::debug(Tags::Settings, "Doc capacity: %u", doc.capacity());
            File file = LittleFS.open(filepath, FILE_WRITE);
            if (serializeJson(doc, file) == 0)
            {
                LogHandler::error(Tags::Settings, "Failed to write to file: %s", filepath);
                file.close();
                xSemaphoreGive(mutex);
                saving = false;
                return false;
            }
            LogHandler::debug(Tags::Settings, "File contents: %s", file.readString().c_str());
            file.close();
            printFree();
        }
        saving = false;
        xSemaphoreGive(mutex);
        return true;
    }

    static bool checkForFileAndLoad(const char *path, JsonDocument &doc, bool &loadDefault)
    {
        if (!LittleFS.exists(path))
        {
            loadDefault = true;
        }
        if (loadDefault)
        {
            if (!defaultJsonFile(path))
                return false;
        }
        return loadJsonFromFile(path, doc);
    }

    static bool defaultJsonFile(const char *path)
    {
        LogHandler::debug(Tags::Settings, "Defaulting file %s", path);
        if (LittleFS.exists(path))
        {
            LogHandler::debug(Tags::Settings, "Deleting file %s", path);
            if (!LittleFS.remove(path))
            {
                LogHandler::error(Tags::Settings, "Error deleting %s!", path);
                return false;
            }
        }
        LogHandler::debug(Tags::Settings, "Creating file %s", path);
        File newFile = LittleFS.open(path, FILE_WRITE, true);
        if (!newFile)
        {
            LogHandler::error(Tags::Settings, "Error creating %s!", path);
            return false;
        }
        newFile.print("{}");
        newFile.flush();
        newFile.close();
        return true;
    }

    static bool loadJsonFromFile(const char *path, JsonDocument &doc)
    {
        LogHandler::debug(Tags::Settings, "Loading json file %s", path);
        if (!LittleFS.exists(path))
        {
            LogHandler::error(Tags::Settings, "%s did not exist!", path);
            return false;
        }

        File file = LittleFS.open(path, FILE_READ);
        if (!file)
        {
            LogHandler::error(Tags::Settings, "%s failed to open!", path);
            return false;
        }
        if (LogDeserializationError(deserializeJson(doc, file), file.name()))
        {
            file.close();
            return false;
        }
        file.close();
        return true;
    }

    static bool LogDeserializationError(DeserializationError error, const char *filename)
    {
        if (error)
        {
            LogHandler::error(Tags::Settings, "Error deserializing json: %s", filename);
            switch (error.code())
            {
            case DeserializationError::Code::Ok:
                LogHandler::error(Tags::Settings, "Code: Ok");
                break;
            case DeserializationError::Code::EmptyInput:
                LogHandler::error(Tags::Settings, "Code: EmptyInput");
                break;
            case DeserializationError::Code::IncompleteInput:
                LogHandler::error(Tags::Settings, "Code: IncompleteInput");
                break;
            case DeserializationError::Code::InvalidInput:
                LogHandler::error(Tags::Settings, "Code: InvalidInput");
                break;
            case DeserializationError::Code::NoMemory:
                LogHandler::error(Tags::Settings, "Code: NoMemory");
                break;
            case DeserializationError::Code::TooDeep:
                LogHandler::error(Tags::Settings, "Code: TooDeep");
                break;
            }
            return true;
        }
        return false;
    }
    //     /** If the parameter json is ommited or the pin value doesnt exist on the object then the pins are set to default. */
    //     static void setBoardPinout(JsonObject json = JsonObject()) {

    // #if MOTOR_TYPE == 0
    //     if(isBoardType(BoardType::ISAAC)) {
    //         // RightServo_PIN = 2;
    //         // LeftServo_PIN = 13;
    //         // PitchLeftServo_PIN = 14;
    //         // ValveServo_PIN = 5;
    //         // TwistServo_PIN = 27;
    //         // TwistFeedBack_PIN = 33;
    //         // Vibe0_PIN = 15;
    //         // Vibe1_PIN = 16;
    //         // LubeButton_PIN = 36;
    //         // RightUpperServo_PIN = 4;
    //         // LeftUpperServo_PIN = 12;
    //         // PitchRightServo_PIN = 17;
    //         // Sleeve_Temp_PIN = 25;
    //         // Heater_PIN = 19;
    //         // Squeeze_PIN = 26;
    //         TwistFeedBack_PIN = json["TwistFeedBack_PIN"] | 32;
    //         RightServo_PIN = json["RightServo_PIN"] | 4;
    //         LeftServo_PIN = json["LeftServo_PIN"] | 13;
    //         RightUpperServo_PIN = json["RightUpperServo_PIN"] | 16;
    //         LeftUpperServo_PIN = json["LeftUpperServo_PIN"] | 27;
    //         PitchLeftServo_PIN = json["PitchLeftServo_PIN"] | 26;
    //         PitchRightServo_PIN = json["PitchRightServo_PIN"] | 17;
    //         ValveServo_PIN = json["ValveServo_PIN"] | 18;
    //         TwistServo_PIN = json["TwistServo_PIN"] | 25;
    //         // Common motor
    //         Squeeze_PIN = json["Squeeze_PIN"] | 19;
    //         LubeButton_PIN = json["LubeButton_PIN"] | 34;
    //         // Internal_Temp_PIN = json["Internal_Temp_PIN"] | 34;
    //         Sleeve_Temp_PIN = json["Temp_PIN"] | 33;
    //         // Case_Fan_PIN = json["Case_Fan_PIN"] | 16;
    //         Vibe0_PIN = json["Vibe0_PIN"] | 15;
    //         Vibe1_PIN = json["Vibe1_PIN"] | 2;
    //         // Vibe2_PIN = json["Vibe2_PIN"] | 23;
    //         // Vibe3_PIN = json["Vibe3_PIN"] | 32;
    //         Heater_PIN = json["Heater_PIN"] | 5;
    //     } else if(isBoardType(BoardType::CRIMZZON)) {

    //         Vibe3_PIN = json["Vibe3_PIN"] | 26;
    //         Internal_Temp_PIN = json["Internal_Temp_PIN"] | 32;

    //         // EXT
    //         //  EXT_Input2_PIN = 34;
    //         //  EXT_Input3_PIN = 39;
    //         //  EXT_Input4_PIN = 36;

    //         heaterResolution = json["heaterResolution"] | 8;
    //         caseFanResolution = json["caseFanResolution"] | 10;
    //         caseFanFrequency = json["caseFanFrequency"] | 25;
    //         Display_Screen_Height = json["Display_Screen_Height"] | 32;
    //         TwistFeedBack_PIN = json["TwistFeedBack_PIN"] | 0;
    //     }
    //     if(!isBoardType(BoardType::ISAAC)) { // Devkit v1 pins
    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             TwistFeedBack_PIN = json["TwistFeedBack_PIN"] | 26;
    //         }
    //         // Common motor
    //         Squeeze_PIN = json["Squeeze_PIN"] | 17;
    //         LubeButton_PIN = json["LubeButton_PIN"] | 35;
    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             Internal_Temp_PIN = json["Internal_Temp_PIN"] | 34;
    //         }
    //         Case_Fan_PIN = json["Case_Fan_PIN"] | 16;

    //         //Stock servo motors
    //         RightServo_PIN = json["RightServo_PIN"] | 13;
    //         LeftServo_PIN = json["LeftServo_PIN"] | 15;
    //         RightUpperServo_PIN = json["RightUpperServo_PIN"] | 12;
    //         LeftUpperServo_PIN = json["LeftUpperServo_PIN"] | 2;
    //         PitchLeftServo_PIN = json["PitchLeftServo_PIN"] | 4;
    //         PitchRightServo_PIN = json["PitchRightServo_PIN"] | 14;

    //         Heater_PIN = json["Heater_PIN"] | 33;
    //         ValveServo_PIN = json["ValveServo_PIN"] | 25;
    //         TwistServo_PIN = json["TwistServo_PIN"] | 27;
    //         Sleeve_Temp_PIN = json["Temp_PIN"] | 5;
    //         Vibe0_PIN = json["Vibe0_PIN"] | 18;
    //         Vibe1_PIN = json["Vibe1_PIN"] | 19;
    //         Vibe2_PIN = json["Vibe2_PIN"] | 23;
    //         if(!isBoardType(BoardType::CRIMZZON)) {
    //             Vibe3_PIN = json["Vibe3_PIN"] | 32;
    //         }
    //     }
    // #elif MOTOR_TYPE == 1
    //         // BLDC motor
    //         BLDC_Encoder_PIN = json["BLDC_Encoder_PIN"] | 33;
    //         BLDC_ChipSelect_PIN = json["BLDC_ChipSelect_PIN"] | 5;
    //         BLDC_Enable_PIN = json["BLDC_Enable_PIN"] | 14;
    //         BLDC_PWMchannel1_PIN = json["BLDC_PWMchannel1_PIN"] | 27;
    //         BLDC_PWMchannel2_PIN = json["BLDC_PWMchannel2_PIN"] | 26;
    //         BLDC_PWMchannel3_PIN = json["BLDC_PWMchannel3_PIN"] | 25;

    //         // PWM
    //         Heater_PIN = json["Heater_PIN"] | 15;
    //         Sleeve_Temp_PIN = json["Temp_PIN"] | 36;
    //         Vibe0_PIN = json["Vibe0_PIN"] | 2;
    //         Vibe1_PIN = json["Vibe1_PIN"] | 4;
    //         Vibe2_PIN = json["Vibe2_PIN"] | -1;
    //         Vibe3_PIN = json["Vibe3_PIN"] | -1;
    //         Case_Fan_PIN = json["Case_Fan_PIN"] | 16;

    //         // PWM servo
    //         ValveServo_PIN = json["ValveServo_PIN"] | 12;
    //         TwistServo_PIN = json["TwistServo_PIN"] | 13;
    //         Squeeze_PIN = json["Squeeze_PIN"] | 17;

    //         // Input
    //         TwistFeedBack_PIN = json["TwistFeedBack_PIN"] | 26;
    //         LubeButton_PIN = json["LubeButton_PIN"] | 35;
    //         Internal_Temp_PIN = json["Internal_Temp_PIN"] | 34;
    //         BLDC_HallEffect_PIN = json["BLDC_HallEffect_PIN"] | 35;
    // #endif
    // }

    static void setBuildFeatures()
    {
        int index = 0;
#if WIFI_TCODE
        LOG_BUILD_FEATURE(WIFI_TCODE);
        buildFeatures[index] = BuildFeature::WIFI;
        index++;
#endif
#if BLUETOOTH_TCODE
        LOG_BUILD_FEATURE(BLUETOOTH_TCODE);
        buildFeatures[index] = BuildFeature::BLUETOOTH;
        index++;
#endif
#if BLE_TCODE
        LOG_BUILD_FEATURE(BLE_TCODE);
        buildFeatures[index] = BuildFeature::BLE;
        index++;
#endif
#if DEBUG_BUILD
        LOG_BUILD_FEATURE(DEBUG_BUILD);
        buildFeatures[index] = BuildFeature::DEBUG;
        index++;
#endif
#ifdef ESP32_DA
        LOG_BUILD_FEATURE(ESP32_DA);
        buildFeatures[index] = BuildFeature::DA;
        index++;
#endif
#if BUILD_TEMP
        LOG_BUILD_FEATURE(BUILD_TEMP);
        buildFeatures[index] = BuildFeature::TEMP;
        index++;
#endif
#if BUILD_DISPLAY
        LOG_BUILD_FEATURE(BUILD_DISPLAY);
        buildFeatures[index] = BuildFeature::DISPLAY_;
        index++;
#endif
// #if TCODE_V2
//         LogHandler::debug("setBuildFeatures", "TCODE_V2");
//         buildFeatures[index] = BuildFeature::HAS_TCODE_V2;
//         index++;
// #endif
#if SECURE_WEB
        LOG_BUILD_FEATURE(HTTPS);
        buildFeatures[index] = BuildFeature::HTTPS;
        index++;
#endif
#if COEXIST
        LOG_BUILD_FEATURE(COEXIST);
        buildFeatures[index] = BuildFeature::COEXIST_FEATURE;
        index++;
#endif
        buildFeatures[(int)BuildFeature::MAX_FEATURES - 1] = {};
    }

    static void setMotorType()
    {
#if MOTOR_TYPE == 0
        m_settingsFactory->setValue(MOTOR_TYPE_SETTING, (int)MotorType::Servo);
#elif MOTOR_TYPE == 1
        m_settingsFactory->setValue(MOTOR_TYPE_SETTING, (int)MotorType::BLDC);
#endif
    }

    static void sendMessage(const SettingProfile &profile, const char *message)
    {
        if (message_callback)
        {
            LogHandler::debug(Tags::Settings, "sendMessage: message_callback %s", message);
            message_callback(profile, message);
        }
        else
        {
            LogHandler::debug(Tags::Settings, "sendMessage: message_callback null");
        }
    }

    static void setValue(JsonObject json, bool &variable, const SettingProfile &profile, const char *propertyName, bool defaultValue)
    {
        bool newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }

    template <size_t n>
    static void setValue(JsonObject json, char (&variable)[n], const SettingProfile &profile, const char *propertyName, const char *defaultValue)
    {
        const char *newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }

    static void setValue(JsonObject json, int &variable, const SettingProfile &profile, const char *propertyName, int defaultValue)
    {
        int newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }
    static void setValue(JsonObject json, uint8_t &variable, const SettingProfile &profile, const char *propertyName, uint8_t defaultValue)
    {
        uint8_t newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }
    static void setValue(JsonObject json, uint16_t &variable, const SettingProfile &profile, const char *propertyName, uint16_t defaultValue)
    {
        uint16_t newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }

    static void setValue(JsonObject json, float &variable, const SettingProfile &profile, const char *propertyName, float defaultValue)
    {
        float newValue = json[propertyName] | defaultValue;
        setValue(newValue, variable, profile, propertyName);
    }

    static void setValue(JsonObject json, std::vector<const char *> &variable, const SettingProfile &profile, const char *propertyName)
    {
        variable.clear();
        if (json[propertyName].isNull())
        {
            return;
        }
        JsonArray jsonArray = json[propertyName].as<JsonArray>();
        for (int i = 0; i < jsonArray.size(); i++)
        {
            variable.push_back(jsonArray[i]);
        }
        if (initialized)
            sendMessage(profile, propertyName);
    }

    static void setValue(JsonObject json, std::vector<String> &variable, const SettingProfile &profile, const char *propertyName)
    {
        variable.clear();
        if (json[propertyName].isNull())
        {
            return;
        }
        JsonArray jsonArray = json[propertyName].as<JsonArray>();
        for (int i = 0; i < jsonArray.size(); i++)
        {
            variable.push_back(jsonArray[i]);
        }
        if (initialized)
            sendMessage(profile, propertyName);
    }

    static void setValue(bool newValue, bool &variable, const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && variable != newValue;
        LogHandler::debug(Tags::Settings, "Set bool '%s' oldValue '%ld' newValue '%ld' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        variable = newValue;
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    template <size_t n>
    static void setValue(const char *newValue, char (&variable)[n], const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && strcmp(variable, newValue) != -1;
        LogHandler::debug(Tags::Settings, "Set char* '%s' oldValue '%s' newValue '%s' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        strcpy(variable, newValue);
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    static void setValue(int newValue, int &variable, const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && variable != newValue;
        LogHandler::debug(Tags::Settings, "Set int '%s' oldValue '%ld' newValue '%ld' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        variable = newValue;
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    static void setValue(uint8_t newValue, uint8_t &variable, const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && variable != newValue;
        LogHandler::debug(Tags::Settings, "Set int '%s' oldValue '%u' newValue '%u' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        variable = newValue;
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    static void setValue(uint16_t newValue, uint16_t &variable, const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && variable != newValue;
        LogHandler::debug(Tags::Settings, "Set int '%s' oldValue '%u' newValue '%u' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        variable = newValue;
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    static void setValue(float newValue, float &variable, const SettingProfile &profile, const char *propertyName)
    {
        bool valueChanged = initialized && variable != newValue;
        LogHandler::debug(Tags::Settings, "Set float '%s' oldValue '%f' newValue '%f' changed: '%ld'", propertyName, variable, newValue, valueChanged);
        variable = newValue;
        if (valueChanged)
            sendMessage(profile, propertyName);
    }

    static u_int16_t calculateRange(const char *channel, int value)
    {
        return constrain(value, getChannelMin(channel), getChannelMax(channel));
    }

    // Function that gets current epoch time
    static unsigned long getTime()
    {
        time_t now;
        struct tm timeinfo;
        if (!getLocalTime(&timeinfo))
        {
            // Serial.println("Failed to obtain time");
            return (0);
        }
        time(&now);
        return now;
    }

    static const char *machine_reset_cause()
    {
        switch (esp_reset_reason())
        {
        case ESP_RST_POWERON:
            return "Reset due to power-on event";
            break;
        case ESP_RST_BROWNOUT:
            return "Brownout reset (software or hardware)";
            break;
        case ESP_RST_INT_WDT:
            return "Reset (software or hardware) due to interrupt watchdog";
            break;
        case ESP_RST_TASK_WDT:
            return "Reset due to task watchdog";
            break;
        case ESP_RST_WDT:
            return "Reset due to other watchdogs";
            break;
        case ESP_RST_DEEPSLEEP:
            return "Reset after exiting deep sleep mode";
            break;
        case ESP_RST_SW:
            return "Software reset via esp_restart";
            break;
        case ESP_RST_PANIC:
            return "Software reset due to exception/panic";
            break;
        case ESP_RST_EXT: // Comment in ESP-IDF: "For ESP32, ESP_RST_EXT is never returned"
            return "Reset by external pin (not applicable for ESP32)";
            break;
        case ESP_RST_SDIO:
            return "Reset over SDIO";
            break;
        case ESP_RST_UNKNOWN:
            return "Reset reason can not be determined";
            break;
        default:
            return "";
            break;
        }
    }

    // Append the current boot's reset reason to the persisted history file
    // (/debugInfo.json) that the web UI reads from the /debugInfo endpoint.
    // Writing this on every boot (after LittleFS is mounted) is what makes the
    // reboot history both persist across resets and survive crash loops — the
    // entry is recorded before any later fault can occur. The file format
    // matches what setDebugInfo() in the UI expects: an array of
    // {eventID, reason} objects under the "lastBootReasons" key.
    static void recordBootReason()
    {
        const char *reason = machine_reset_cause();

        JsonDocument doc;
        if (LittleFS.exists(DEBUG_INFO_PATH))
        {
            File in = LittleFS.open(DEBUG_INFO_PATH, FILE_READ);
            if (in)
            {
                DeserializationError err = deserializeJson(doc, in);
                in.close();
                if (err)
                {
                    LogHandler::warning(Tags::Settings, "Could not parse %s (%s); recreating", DEBUG_INFO_PATH, err.c_str());
                    doc.clear();
                }
            }
        }

        JsonArray reasons = doc[DEBUG_INFO_LAST_BOOT_REASONS].is<JsonArray>()
                                ? doc[DEBUG_INFO_LAST_BOOT_REASONS].as<JsonArray>()
                                : doc[DEBUG_INFO_LAST_BOOT_REASONS].to<JsonArray>();

        // Next event id is one past the highest existing id so the sequence
        // keeps increasing across reboots even after trimming old entries.
        uint32_t nextEventId = 1;
        for (JsonObject entry : reasons)
        {
            uint32_t id = entry["eventID"] | 0u;
            if (id + 1 > nextEventId)
                nextEventId = id + 1;
        }

        JsonObject entry = reasons.add<JsonObject>();
        entry["eventID"] = nextEventId;
        entry["reason"] = reason;

        // Keep only the most recent LAST_BOOT_REASONS_MAX_DEFAULT entries.
        while ((int)reasons.size() > LAST_BOOT_REASONS_MAX_DEFAULT)
        {
            reasons.remove(0);
        }

        File out = LittleFS.open(DEBUG_INFO_PATH, FILE_WRITE);
        if (!out)
        {
            LogHandler::error(Tags::Settings, "Failed to open %s to record boot reason", DEBUG_INFO_PATH);
            return;
        }
        serializeJson(doc, out);
        out.close();
        LogHandler::info(Tags::Settings, "Boot reason #%u recorded: %s", nextEventId, reason);
    }

    // static bool LogDeserializationError(DeserializationError error, const char* filename) {
    //     if (error)
    //     {
    //         LogHandler::error(Tags::Settings, "Error deserializing json: %s", filename);
    //         switch (error.code())
    //         {
    //         case DeserializationError::Code::Ok:
    //             LogHandler::error(Tags::Settings, "Code: Ok");
    //             break;
    //         case DeserializationError::Code::EmptyInput:
    //             LogHandler::error(Tags::Settings, "Code: EmptyInput");
    //             break;
    //         case DeserializationError::Code::IncompleteInput:
    //             LogHandler::error(Tags::Settings, "Code: IncompleteInput");
    //             break;
    //         case DeserializationError::Code::InvalidInput:
    //             LogHandler::error(Tags::Settings, "Code: InvalidInput");
    //             break;
    //         case DeserializationError::Code::NoMemory:
    //             LogHandler::error(Tags::Settings, "Code: NoMemory");
    //             break;
    //         case DeserializationError::Code::TooDeep:
    //             LogHandler::error(Tags::Settings, "Code: TooDeep");
    //             break;
    //         }
    //         return true;
    //     }
    //     return false;
    // }

    // static void LogSaveDebug(const DynamicJsonDocument doc)
    // {
    // Commented out due to error in logger on hostname.
    // LogHandler::debug(Tags::Settings, "save TCodeVersionEnum: %i", doc["TCodeVersion"].as<int>());
    // LogHandler::debug(Tags::Settings, "save ssid: %s", doc["ssid"].as<String>());
    // // LogHandler::debug(Tags::Settings, "save pass: %s", doc["wifiPass"].as<String>());
    // LogHandler::debug(Tags::Settings, "save udpServerPort: %i", doc["udpServerPort"].as<int>());
    // LogHandler::debug(Tags::Settings, "save webServerPort: %i", doc["webServerPort"].as<int>());
    // LogHandler::debug(Tags::Settings, "save hostname: %s", doc["hostname"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save friendlyName: %s", doc["friendlyName"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save pitchFrequencyIsDifferent ", doc["pitchFrequencyIsDifferent"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save msPerRad: %i", doc["msPerRad"].as<int>());
    // LogHandler::debug(Tags::Settings, "save servoFrequency: %i", doc["servoFrequency"].as<int>());
    // LogHandler::debug(Tags::Settings, "save  pitchFrequency: %i", doc["pitchFrequency"].as<int>());
    // LogHandler::debug(Tags::Settings, "save valveFrequency: %i", doc["valveFrequency"].as<int>());
    // LogHandler::debug(Tags::Settings, "save twistFrequency: %i", doc["twistFrequency"].as<int>());
    // LogHandler::debug(Tags::Settings, "save continuousTwist: %i", doc["continuousTwist"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save feedbackTwist: %i", doc["feedbackTwist"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save analogTwist: %i", doc["analogTwist"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save TwistFeedBack_PIN: %i", doc["TwistFeedBack_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save RightServo_PIN: %i", doc["RightServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save LeftServo_PIN: %i", doc["LeftServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save RightUpperServo_PIN: %i", doc["RightUpperServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save LeftUpperServo_PIN: %i", doc["LeftUpperServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save PitchLeftServo_PIN: %i", doc["PitchLeftServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save PitchRightServo_PIN: %i", doc["PitchRightServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save ValveServo_PIN: %i", doc["ValveServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save TwistServo_PIN: %i", doc["TwistServo_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Vibe0_PIN: %i", doc["Vibe0_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Vibe1_PIN: %i", doc["Vibe1_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Lube_Pin: %i", doc["Lube_Pin"].as<int>());
    // LogHandler::debug(Tags::Settings, "save LubeButton_PIN: %i", doc["LubeButton_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save staticIP: %i", doc["staticIP"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save localIP: %s", doc["localIP"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save gateway: %s", doc["gateway"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save subnet: %s", doc["subnet"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save dns1: %s", doc["dns1"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save dns2: %s", doc["dns2"].as<const char*>());
    // LogHandler::debug(Tags::Settings, "save sr6Mode: %i", doc["sr6Mode"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save RightServo_ZERO: %i", doc["RightServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save LeftServo_ZERO: %i", doc["LeftServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save RightUpperServo_ZERO: %i", doc["RightUpperServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save LeftUpperServo_ZERO: %i", doc["LeftUpperServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save PitchLeftServo_ZERO: %i", doc["PitchLeftServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save PitchRightServo_ZERO: %i", doc["PitchRightServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save TwistServo_ZERO: %i", doc["TwistServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save ValveServo_ZERO: %i", doc["ValveServo_ZERO"].as<int>());
    // LogHandler::debug(Tags::Settings, "save autoValve: %i", doc["autoValve"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save inverseValve: %i", doc["inverseValve"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save valveServo90Degrees: %i", doc["valveServo90Degrees"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save inverseStroke: %i", doc["inverseStroke"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save inversePitch: %i", doc["inversePitch"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save lubeEnabled: %i", doc["lubeEnabled"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save lubeAmount: %i", doc["lubeAmount"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Temp_PIN: %i", doc["Temp_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Heater_PIN: %i", doc["Heater_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save displayEnabled: %i", doc["displayEnabled"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save sleeveTempDisplayed: %i", doc["sleeveTempDisplayed"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save internalTempDisplayed: %i", doc["internalTempDisplayed"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save tempSleeveEnabled: %i", doc["tempSleeveEnabled"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save tempInternalEnabled: %i", doc["tempInternalEnabled"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save Display_Screen_Width: %i", doc["Display_Screen_Width"].as<int>());
    // LogHandler::debug(Tags::Settings, "save internalMaxTemp: %f", doc["internalMaxTemp"].as<double>());
    // LogHandler::debug(Tags::Settings, "save internalTempForFan: %f", doc["internalTempForFan"].as<double>());
    // LogHandler::debug(Tags::Settings, "save Display_Screen_Height: %i", doc["Display_Screen_Height"].as<int>());
    // LogHandler::debug(Tags::Settings, "save TargetTemp: %f", doc["TargetTemp"].as<double>());
    // LogHandler::debug(Tags::Settings, "save HeatPWM: %i", doc["HeatPWM"].as<int>());
    // LogHandler::debug(Tags::Settings, "save HoldPWM: %i", doc["HoldPWM"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Display_I2C_Address: %i", doc["Display_I2C_Address"].as<int>());
    // LogHandler::debug(Tags::Settings, "save Display_Rst_PIN: %i", doc["Display_Rst_PIN"].as<int>());
    // LogHandler::debug(Tags::Settings, "save heaterFailsafeTime: %ld", doc["heaterFailsafeTime"].as<long>());
    // LogHandler::debug(Tags::Settings, "save heaterThreshold: %i", doc["heaterThreshold"].as<int>());
    // LogHandler::debug(Tags::Settings, "save heaterResolution: %i", doc["heaterResolution"].as<int>());
    // LogHandler::debug(Tags::Settings, "save heaterFrequency: %i", doc["heaterFrequency"].as<int>());
    // LogHandler::debug(Tags::Settings, "save newtoungeHatExists: %i", doc["newtoungeHatExists"].as<bool>());
    // LogHandler::debug(Tags::Settings, "save logLevel: %i", doc["logLevel"].as<int>());
    // LogHandler::debug(Tags::Settings, "save bluetoothEnabled: %i", doc["bluetoothEnabled"].as<bool>());
    // }

    // static void LogUpdateDebug()
    // {
    //     LogHandler::debug(Tags::Settings, "update TCodeVersionEnum: %i", TCodeVersionEnum);
    //     LogHandler::debug(Tags::Settings, "update ssid: %s", ssid);
    //     //LogHandler::debug(Tags::Settings, "update wifiPass: %s", wifiPass);
    //     LogHandler::debug(Tags::Settings, "update udpServerPort: %i", udpServerPort);
    //     LogHandler::debug(Tags::Settings, "update webServerPort: %i", webServerPort);
    //     LogHandler::debug(Tags::Settings, "update hostname: %s", hostname);
    //     LogHandler::debug(Tags::Settings, "update friendlyName: %s", friendlyName);
    //     LogHandler::debug(Tags::Settings, "update pitchFrequencyIsDifferent: %i", pitchFrequencyIsDifferent);
    //     LogHandler::debug(Tags::Settings, "update msPerRad: %i", msPerRad);
    //     LogHandler::debug(Tags::Settings, "update servoFrequency: %i", servoFrequency);
    //     LogHandler::debug(Tags::Settings, "update pitchFrequency: %i", pitchFrequency);
    //     LogHandler::debug(Tags::Settings, "update valveFrequency: %i", valveFrequency);
    //     LogHandler::debug(Tags::Settings, "update twistFrequency: %i", twistFrequency);
    //     LogHandler::debug(Tags::Settings, "update continuousTwist: %i", continuousTwist);
    //     LogHandler::debug(Tags::Settings, "update feedbackTwist: %i", feedbackTwist);max
    //     LogHandler::debug(Tags::Settings, "update PitchRightServo_ZERO: %i", PitchRightServo_ZERO);
    //     LogHandler::debug(Tags::Settings, "update TwistServo_ZERO: %i", TwistServo_ZERO);
    //     LogHandler::debug(Tags::Settings, "update ValveServo_ZERO: %i", ValveServo_ZERO);
    //     LogHandler::debug(Tags::Settings, "update autoValve: %i", autoValve);
    //     LogHandler::debug(Tags::Settings, "update inverseValve: %i", inverseValve);
    //     LogHandler::debug(Tags::Settings, "update valveServo90Degrees: %i", valveServo90Degrees);
    //     LogHandler::debug(Tags::Settings, "update inverseStroke: %i", inverseStroke);
    //     LogHandler::debug(Tags::Settings, "update inversePitch: %i", inversePitch);
    //     LogHandler::debug(Tags::Settings, "update lubeEnabled: %i", lubeEnabled);
    //     LogHandler::debug(Tags::Settings, "update lubeAmount: %i", lubeAmount);
    //     LogHandler::debug(Tags::Settings, "update displayEnabled: %i", displayEnabled);
    //     LogHandler::debug(Tags::Settings, "update sleeveTempDisplayed: %i", sleeveTempDisplayed);
    //     LogHandler::debug(Tags::Settings, "update internalTempDisplayed: %i", internalTempDisplayed);
    //     LogHandler::debug(Tags::Settings, "update tempSleeveEnabled: %i", tempSleeveEnabled);
    //     LogHandler::debug(Tags::Settings, "update tempInternalEnabled: %i", tempInternalEnabled);
    //     LogHandler::debug(Tags::Settings, "update Display_Screen_Width: %i", Display_Screen_Width);
    //     LogHandler::debug(Tags::Settings, "update Display_Screen_Height: %i", Display_Screen_Height);
    //     LogHandler::debug(Tags::Settings, "update TargetTemp: %i", TargetTemp);
    //     LogHandler::debug(Tags::Settings, "update HeatPWM: %i", HeatPWM);
    //     LogHandler::debug(Tags::Settings, "update HoldPWM: %i", HoldPWM);
    //     LogHandler::debug(Tags::Settings, "update Display_I2C_Address: %i", Display_I2C_Address);
    //     LogHandler::debug(Tags::Settings, "update Display_Rst_PIN: %i", Display_Rst_PIN);
    //     LogHandler::debug(Tags::Settings, "update Sleeve_Temp_PIN: %i", Sleeve_Temp_PIN);
    //     LogHandler::debug(Tags::Settings, "update Heater_PIN: %i", Heater_PIN);
    //     LogHandler::debug(Tags::Settings, "update heaterThreshold: %d", heaterThreshold);
    //     LogHandler::debug(Tags::Settings, "update heaterResolution: %i", heaterResolution);
    //     LogHandler::debug(Tags::Settings, "update heaterFrequency: %i", heaterFrequency);
    //     LogHandler::debug(Tags::Settings, "update logLevel: %i", (int)logLevel);
    //     LogHandler::debug(Tags::Settings, "update bluetoothEnabled: %i", (int)bluetoothEnabled);
    // }
};

SettingsFactory *SettingsHandler::m_settingsFactory;
SemaphoreHandle_t SettingsHandler::m_motionMutex = xSemaphoreCreateMutex();
SemaphoreHandle_t SettingsHandler::m_channelsMutex = xSemaphoreCreateMutex();
SemaphoreHandle_t SettingsHandler::m_wifiMutex = xSemaphoreCreateMutex();
SemaphoreHandle_t SettingsHandler::m_buttonsMutex = xSemaphoreCreateMutex();
SemaphoreHandle_t SettingsHandler::m_settingsMutex = xSemaphoreCreateMutex();
bool SettingsHandler::initialized = false;
int SettingsHandler::restartRequired = -1;
bool SettingsHandler::saving = false;
bool SettingsHandler::motionPaused = false;
bool SettingsHandler::fullBuild = false;
bool SettingsHandler::apMode = false;

// BoardType SettingsHandler::boardType = BoardType::DEVKIT;
BuildFeature SettingsHandler::buildFeatures[(int)BuildFeature::MAX_FEATURES];
std::vector<int> SettingsHandler::systemI2CAddresses;
SETTING_STATE_FUNCTION_PTR_T SettingsHandler::message_callback = 0;
ChannelMap SettingsHandler::channelMap;

char SettingsHandler::currentIP[IP_ADDRESS_LEN] = LOCALIP_DEFAULT;
char SettingsHandler::currentGateway[IP_ADDRESS_LEN] = GATEWAY_DEFAULT;
char SettingsHandler::currentSubnet[IP_ADDRESS_LEN] = SUBNET_DEFAULT;
char SettingsHandler::currentDns1[IP_ADDRESS_LEN] = DNS1_DEFAULT;
char SettingsHandler::currentDns2[IP_ADDRESS_LEN] = DNS2_DEFAULT;

// MotorType SettingsHandler::motorType = MotorType::Servo;
// const char SettingsHandler::HandShakeChannel[4] = "D1\n";
// const char SettingsHandler::SettingsChannel[4] = "D2\n";
// const char *SettingsHandler::userSettingsFilePath = "/userSettings.json";
// const char *SettingsHandler::wifiPassFilePath = "/wifiInfo.json";
// const char *SettingsHandler::buttonsFilePath = "/buttons.json";
// const char *SettingsHandler::motionProfilesFilePath = "/motionProfiles.json";
// const char *SettingsHandler::logPath = "/log.json";
// const char *SettingsHandler::defaultWifiPass = "YOUR PASSWORD HERE";
// const char *SettingsHandler::decoyPass = "Too bad haxor!";
// const char SettingsHandler::defaultIP[15] = "192.168.69.1";
// const char SettingsHandler::defaultGateWay[15] = "192.168.69.254";
// const char SettingsHandler::defaultSubnet[15] = "255.255.255.0";
// bool SettingsHandler::bluetoothEnabled = true;
// LogLevel SettingsHandler::logLevel = LogLevel::INFO;
// bool SettingsHandler::isTcp = true;
// char SettingsHandler::ssid[32];
// char SettingsHandler::wifiPass[63];
// char SettingsHandler::hostname[63];
// char SettingsHandler::friendlyName[100];
// int SettingsHandler::udpServerPort;
// int SettingsHandler::webServerPort;
// int SettingsHandler::PitchRightServo_PIN;
// int SettingsHandler::RightUpperServo_PIN;
// int SettingsHandler::RightServo_PIN;
// int SettingsHandler::PitchLeftServo_PIN;
// int SettingsHandler::LeftUpperServo_PIN;
// int SettingsHandler::LeftServo_PIN;
// int SettingsHandler::ValveServo_PIN;
// int SettingsHandler::TwistServo_PIN;
// int SettingsHandler::TwistFeedBack_PIN;
// int SettingsHandler::Vibe0_PIN;
// int SettingsHandler::Vibe1_PIN;
// int SettingsHandler::LubeButton_PIN;
// int SettingsHandler::Sleeve_Temp_PIN;
// int SettingsHandler::Heater_PIN;
// int SettingsHandler::I2C_SDA_PIN_obsolete = 21;
// int SettingsHandler::I2C_SCL_PIN_obsolete = 22;

// int SettingsHandler::Internal_Temp_PIN;
// int SettingsHandler::Case_Fan_PIN;
// int SettingsHandler::Squeeze_PIN;
// int SettingsHandler::Vibe2_PIN;
// int SettingsHandler::Vibe3_PIN;

// // int SettingsHandler::HeatLED_PIN = 32;
// //  pin 25 cannot be servo. Throws error
// bool SettingsHandler::lubeEnabled = true;

// bool SettingsHandler::pitchFrequencyIsDifferent;
// int SettingsHandler::msPerRad;
// int SettingsHandler::servoFrequency;
// int SettingsHandler::pitchFrequency;
// int SettingsHandler::valveFrequency;
// int SettingsHandler::twistFrequency;
// int SettingsHandler::squeezeFrequency;
// bool SettingsHandler::feedbackTwist = false;
// bool SettingsHandler::continuousTwist;
// bool SettingsHandler::analogTwist;
// bool SettingsHandler::staticIP;
// char SettingsHandler::localIP[15];
// char SettingsHandler::gateway[15];
// char SettingsHandler::subnet[15];
// char SettingsHandler::dns1[15];
// char SettingsHandler::dns2[15];
// bool SettingsHandler::sr6Mode;
// int SettingsHandler::RightServo_ZERO = 1500;
// int SettingsHandler::LeftServo_ZERO = 1500;
// int SettingsHandler::RightUpperServo_ZERO = 1500;
// int SettingsHandler::LeftUpperServo_ZERO = 1500;
// int SettingsHandler::PitchLeftServo_ZERO = 1500;
// int SettingsHandler::PitchRightServo_ZERO = 1500;

// bool SettingsHandler::BLDC_UsePWM = false;
// bool SettingsHandler::BLDC_UseMT6701 = true;
// bool SettingsHandler::BLDC_UseHallSensor = false;
// int SettingsHandler::BLDC_Pulley_Circumference = 60;
// int SettingsHandler::BLDC_Encoder_PIN = 33;// PWM feedback pin (if used) - P pad on AS5048a
// int SettingsHandler::BLDC_Enable_PIN = 14;// Motor enable - EN on SFOCMini
// int SettingsHandler::BLDC_HallEffect_PIN = 12;
// int SettingsHandler::BLDC_PWMchannel1_PIN = 27;
// int SettingsHandler::BLDC_PWMchannel2_PIN = 26;
// int SettingsHandler::BLDC_PWMchannel3_PIN = 25;
// float SettingsHandler::BLDC_MotorA_Voltage = 20.0; // BLDC Motor operating voltage (12-20V)
// float SettingsHandler::BLDC_MotorA_Current = 1.0;  // BLDC Maximum operating current (Amps)
// int SettingsHandler::BLDC_ChipSelect_PIN = 5;         // SPI chip select pin - CSn on AS5048a (By default on ESP32: MISO = D19, MOSI = D23, CLK = D18)
// bool SettingsHandler::BLDC_MotorA_ParametersKnown = false;     // Once you know the zero elec angle for the motor enter it below and set this flag to true.
// float SettingsHandler::BLDC_MotorA_ZeroElecAngle = 0.00; // This number is the zero angle (in radians) for the motor relative to the encoder.
// int SettingsHandler::BLDC_RailLength;
// int SettingsHandler::BLDC_StrokeLength;

// int SettingsHandler::TwistServo_ZERO = 1500;
// int SettingsHandler::ValveServo_ZERO = 1500;
// int SettingsHandler::SqueezeServo_ZERO = 1500;
// bool SettingsHandler::autoValve = false;
// bool SettingsHandler::inverseValve = false;
// bool SettingsHandler::valveServo90Degrees = false;
// bool SettingsHandler::inverseStroke = false;
// bool SettingsHandler::inversePitch = false;
// int SettingsHandler::lubeAmount = 255;

// bool SettingsHandler::displayEnabled = false;
// bool SettingsHandler::sleeveTempDisplayed = false;
// bool SettingsHandler::internalTempDisplayed = false;
// bool SettingsHandler::versionDisplayed = true;
// bool SettingsHandler::tempSleeveEnabled = false;
// bool SettingsHandler::tempInternalEnabled = false;
// bool SettingsHandler::fanControlEnabled = false;
// bool SettingsHandler::batteryLevelEnabled = true;
// //int SettingsHandler::Battery_Voltage_PIN = 32;
// bool SettingsHandler::batteryLevelNumeric = false;
// double SettingsHandler::batteryVoltageMax = 12.6;
// int SettingsHandler::batteryCapacityMax;
// int SettingsHandler::Display_Screen_Width = 128;
// int SettingsHandler::Display_Screen_Height = 64;
// int SettingsHandler::caseFanMaxDuty = 255;
// double SettingsHandler::internalTempForFan = 20.0;
// double SettingsHandler::internalMaxTemp = 50.0;
// int SettingsHandler::TargetTemp = 40;
// int SettingsHandler::HeatPWM = 255;
// int SettingsHandler::HoldPWM = 110;
// int SettingsHandler::Display_I2C_Address = 0x3C;
// int SettingsHandler::Display_Rst_PIN = -1;
// // long SettingsHandler::heaterFailsafeTime = 60000;
// float SettingsHandler::heaterThreshold = 5.0;
// int SettingsHandler::heaterResolution = 8;
// int SettingsHandler::heaterFrequency = 5000;
// int SettingsHandler::caseFanFrequency = 25;
// int SettingsHandler::caseFanResolution = 10;
// const char *SettingsHandler::lastRebootReason;

// bool SettingsHandler::voiceEnabled = false;
// bool SettingsHandler::voiceMuted = false;
// int SettingsHandler::voiceWakeTime = 10;
// int SettingsHandler::voiceVolume = 10;

// bool SettingsHandler::bootButtonEnabled;
// bool SettingsHandler::buttonSetsEnabled;
// char SettingsHandler::bootButtonCommand[MAX_COMMAND];

bool SettingsHandler::motionEnabled = false;
// char SettingsHandler::motionSelectedProfileName[MAX_MOTION_PROFILE_NAME_LENGTH];
int SettingsHandler::motionSelectedProfileIndex = 0;
int SettingsHandler::motionDefaultProfileIndex = 0;
// uint8_t SettingsHandler::defaultButtonSetPin;
// uint16_t SettingsHandler::buttonAnalogDebounce;
// std::map<const char*, MotionProfile*, StrCompare> SettingsHandler::motionProfiles;
// int SettingsHandler::motionUpdateGlobal;
// int SettingsHandler::motionPeriodGlobal;
// int SettingsHandler::motionAmplitudeGlobal;
// int SettingsHandler::motionOffsetGlobal;
// float SettingsHandler::motionPhaseGlobal;
// bool SettingsHandler::motionReversedGlobal = false;
// bool SettingsHandler::motionPeriodGlobalRandom = false;
// bool SettingsHandler::motionAmplitudeGlobalRandom = false;
// bool SettingsHandler::motionOffsetGlobalRandom = false;
// int SettingsHandler::motionPeriodGlobalRandomMin;
// int SettingsHandler::motionPeriodGlobalRandomMax;
// int SettingsHandler::motionAmplitudeGlobalRandomMin;
// int SettingsHandler::motionAmplitudeGlobalRandomMax;
// int SettingsHandler::motionOffsetGlobalRandomMin;
// int SettingsHandler::motionOffsetGlobalRandomMax;
// int SettingsHandler::motionRandomChangeMin;
// int SettingsHandler:: motionRandomChangeMax;