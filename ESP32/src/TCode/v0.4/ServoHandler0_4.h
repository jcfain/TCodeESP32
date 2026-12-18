
// OSR-Alpha3_ESP32
// by TempestMAx 9-7-21
// Please copy, share, learn, innovate, give attribution.
// Decodes T-code commands and uses them to control servos and vibration motors
// It can handle:
//   10x linear channels (L0, L1, L2... L9)
//   10x rotation channels (R0, R1, R2... L9) 
//   10x vibration channels (V0, V1, V2... V9)
//   10x auxilliary channels (A0, A1, A2... A9)
// This code is for the ESP32 DevKit v1 and is designed to drive the SR6 stroker robot, 
// but is also able to drive the OSR2. See below for servo pin assignments
// Have fun, play safe!
// History:
// Alpha3 - First ESP32 release, 9-7-2021


// ----------------------------
//   Settings
// ----------------------------

#pragma once

#include "Global.h"
#include "LogHandler.h"
#include "settingsFactory.h"
#include "SettingsHandler.h"
#include "TagHandler.h"
#include "pinMap.h"
#include "TCode0_4.h"
#include "MotorHandler0_4.h"
#ifdef ESP_ARDUINO3
#include <esp32-hal-periman.h>
#include <driver/ledc.h>
#endif

class ServoHandler0_4 : public MotorHandler0_4 {

public:
    ServoHandler0_4(TCode0_4* tcode) : MotorHandler0_4(tcode) { }
    // Setup function
    // This is run once, when the arduino starts
    bool setup() override 
    {
        LogHandler::debug(_TAG, "Setting up servo handler v4");
        m_settingsFactory = SettingsFactory::getInstance();
        
        m_settingsFactory->getValue(DEVICE_TYPE, m_deviceType);
        LogHandler::debug(_TAG, "DEVICE_TYPE: %d", m_deviceType);
        if(m_deviceType == DeviceType::NONE)
        {
            LogHandler::error(_TAG, "No device type selected. Visit the web config or use the command to set a device before starting the firmware.");
            snprintf(setupError, sizeof setupError, "No device type selected. Visit the web config or use the command to set a device before starting the firmware.");
            SettingsHandler::addPersistentError(setupError);
            return false;
        }
        if(m_deviceType == DeviceType::TVIBE) 
        {
            LogHandler::info(_TAG, "Setting up motor for device type TVibe");
            setupCommon();
            m_tcode->sendMessage("Ready!");
            m_initialized = true;
            return true;
        }
        setupCommon();
        LogHandler::debug(_TAG, "MS_PER_RAD: %d", ms_per_rad);

        // Set SR6 arms to startup positions
        if (m_deviceType == DeviceType::SR6) 
        {
            read("R2750\n", 7); 
        }
        Channel* strokeChannel = SettingsHandler::getChannel(TCODE_CHANNEL_STROKE);
        Channel* pitchChannel = SettingsHandler::getChannel(TCODE_CHANNEL_PITCH);
        Channel* rollChannel = SettingsHandler::getChannel(TCODE_CHANNEL_ROLL);
        if(!strokeChannel) 
        {
            LogHandler::error(_TAG, "Error getting stroke channel from channel setup.");
            return false;
        }
        if(!pitchChannel) 
        {
            LogHandler::error(_TAG, "Error getting pitch channel from channel setup.");
            return false;
        }
        if(!rollChannel) 
        {
            LogHandler::error(_TAG, "Error getting roll channel from channel setup.");
            return false;
        }

        // Register device axes
        stroke = new Axis(strokeChannel->FriendlyName, TCODE_MID);
        m_tcode->addAxis(TCODE_CHANNEL_STROKE, *stroke);
        if (m_deviceType == DeviceType::SR6) 
        {
            Channel* surgeChannel = SettingsHandler::getChannel(TCODE_CHANNEL_SURGE);
            Channel* swayChannel = SettingsHandler::getChannel(TCODE_CHANNEL_SWAY);
            if(!surgeChannel) 
            {
                LogHandler::error(_TAG, "Error getting surge channel from channel setup.");
                return false;
            }
            if(!swayChannel) 
            {
                LogHandler::error(_TAG, "Error getting sway channel from channel setup.");
                return false;
            }
            surge = new Axis(surgeChannel->FriendlyName, TCODE_MID);
            m_tcode->addAxis(TCODE_CHANNEL_SURGE, *surge);
            sway = new Axis(swayChannel->FriendlyName, TCODE_MID);
            m_tcode->addAxis(TCODE_CHANNEL_SWAY, *sway);
        }
        roll = new Axis(rollChannel->FriendlyName, TCODE_MID);
        m_tcode->addAxis(TCODE_CHANNEL_ROLL, *roll);
        pitch = new Axis(pitchChannel->FriendlyName, TCODE_MID);
        m_tcode->addAxis(TCODE_CHANNEL_PITCH, *pitch);
        PinMap* pinMap;
        if (m_deviceType == DeviceType::SR6) 
        {
            pinMap = PinMapSR6::getInstance();
        } 
        else 
        {
            pinMap = PinMapOSR::getInstance();
        }
        // Lower Left Servo
        #ifndef ESP_PROG// The default pins for these are used on the debugger board.
        m_leftServoPin = ((PinMapOSR*)pinMap)->leftServo();
        m_lowerLeftServoChannel = ((PinMapOSR*)pinMap)->leftServoChannel();
        if(m_leftServoPin > -1 && m_lowerLeftServoChannel > -1) {
            int freq = ((PinMapOSR*)pinMap)->getChannelFrequency(m_lowerLeftServoChannel);
            m_leftServo_Int = frequencyToMicroseconds(freq);
            attachPin("left servo", m_leftServoPin, freq, m_lowerLeftServoChannel);
        } else {
            LogHandler::error(_TAG, "Invalid left servo to pin: %d for channel: %d", m_leftServoPin, m_lowerLeftServoChannel);
            snprintf(setupError, sizeof setupError, "Invalid left servo to pin: %d for channel: %d", m_leftServoPin, m_lowerLeftServoChannel);
            SettingsHandler::addPersistentError(setupError);
            m_initialized = false;
            return false;
        }
        m_rightServoPin = ((PinMapOSR*)pinMap)->rightServo();
        m_lowerRightServoChannel = ((PinMapOSR*)pinMap)->rightServoChannel();
        if(m_rightServoPin > -1 && m_lowerRightServoChannel > -1) {
            int freq = ((PinMapOSR*)pinMap)->getChannelFrequency(m_lowerRightServoChannel);
            m_rightServo_Int = frequencyToMicroseconds(freq);
            attachPin("right servo", m_rightServoPin, freq, m_lowerRightServoChannel);
        } else {
            LogHandler::error(_TAG, "Invalid right servo to pin: %d for channel: %d", m_rightServoPin, m_lowerRightServoChannel);
            snprintf(setupError, sizeof setupError, "Invalid right servo to pin: %d for channel: %d", m_rightServoPin, m_lowerRightServoChannel);
            SettingsHandler::addPersistentError(setupError);
            m_initialized = false;
            return false;
        }
        #endif
        if(m_deviceType == DeviceType::SR6)
        {
            m_leftUpperServoPin = ((PinMapSR6*)pinMap)->leftUpperServo();
            m_upperLeftServoChannel = ((PinMapSR6*)pinMap)->leftUpperServoChannel();
            if(m_leftUpperServoPin > -1 && m_upperLeftServoChannel > -1) {
                int freq = ((PinMapSR6*)pinMap)->getChannelFrequency(m_upperLeftServoChannel);
                m_leftUpperServo_Int = frequencyToMicroseconds(freq);
                attachPin("left upper servo", m_leftUpperServoPin, freq, m_upperLeftServoChannel);
            } else {
                LogHandler::error(_TAG, "Invalid left upper servo to pin: %d for channel: %d", m_leftUpperServoPin, m_upperLeftServoChannel);
                snprintf(setupError, sizeof setupError, "Invalid left upper servo to pin: %d for channel: %d", m_leftUpperServoPin, m_upperLeftServoChannel);
                SettingsHandler::addPersistentError(setupError);
                m_initialized = false;
                return false;
            }
            #ifndef ESP_PROG// The default pins for these are used on the debugger board. 12, 13, 14 & 15
                m_rightUpperServoPin = ((PinMapSR6*)pinMap)->rightUpperServo();
                m_upperRightServoChannel = ((PinMapSR6*)pinMap)->rightUpperServoChannel();
                if(m_rightUpperServoPin > -1 && m_upperRightServoChannel > -1) {
                    int freq = ((PinMapSR6*)pinMap)->getChannelFrequency(m_upperRightServoChannel);
                    m_rightUpperServo_Int = frequencyToMicroseconds(freq);
                    attachPin("right upper servo", m_rightUpperServoPin, freq, m_upperRightServoChannel);
                } else {
                    LogHandler::error(_TAG, "Invalid right upper servo to pin: %d for channel: %d", m_rightUpperServoPin, m_upperRightServoChannel);
                    snprintf(setupError, sizeof setupError, "Invalid right upper servo to pin: %d for channel: %d", m_rightUpperServoPin, m_upperRightServoChannel);
                    SettingsHandler::addPersistentError(setupError);
                    m_initialized = false;
                    return false;
                }
                m_rightPitchServoPin = ((PinMapSR6*)pinMap)->pitchRight();
                m_rightPitchServoChannel = ((PinMapSR6*)pinMap)->pitchRightChannel();
                if(m_rightPitchServoPin > -1 && m_rightPitchServoChannel > -1) {
                    int freq = ((PinMapSR6*)pinMap)->getChannelFrequency(m_rightPitchServoChannel);
                    m_pitchRightServo_Int = frequencyToMicroseconds(freq);
                    attachPin("right pitch servo", m_rightPitchServoPin, freq, m_rightPitchServoChannel);
                } else {
                    LogHandler::error(_TAG, "Invalid right pitch servo to pin: %d for channel: %d", m_rightPitchServoPin, m_rightPitchServoChannel);
                    snprintf(setupError, sizeof setupError, "Invalid right pitch servo to pin: %d for channel: %d", m_rightPitchServoPin, m_rightPitchServoChannel);
                    SettingsHandler::addPersistentError(setupError);
                    m_initialized = false;
                    return false;
                }
            #endif
        }
        m_leftPitchServoPin = ((PinMapSR6*)pinMap)->pitchLeft();
        m_leftPitchServoChannel = ((PinMapSR6*)pinMap)->pitchLeftChannel();
        if(m_leftPitchServoPin > -1 && m_leftPitchServoChannel > -1) {
            int freq = ((PinMapSR6*)pinMap)->getChannelFrequency(m_leftPitchServoChannel);
            m_pitchLeftServo_Int = frequencyToMicroseconds(freq);
            attachPin("pitch servo", m_leftPitchServoPin, freq, m_leftPitchServoChannel);
        } else {
            LogHandler::error(_TAG, "Invalid pitch servo to pin: %d for channel: %d", m_leftPitchServoPin, m_leftPitchServoChannel);
            snprintf(setupError, sizeof setupError, "Invalid pitch servo to pin: %d for channel: %d", m_leftPitchServoPin, m_leftPitchServoChannel);
            SettingsHandler::addPersistentError(setupError);
            m_initialized = false;
            return false;
        }
        
        // === SERVO PWM DIAGNOSTIC (disabled - re-enable for perf analysis) ===
        // Reads back the actual LEDC hardware configuration to compare between platform versions.
        #if 0 // DIAGNOSTICS OFF
        #ifdef ESP_ARDUINO3
        {
            // Use IDF API directly — ledcReadFreq has a bug where it returns 0 if duty==0
            // Main servos are on channels 0,1,2 in group 0 (LS mode on ESP32)
            // Print actual frequency for all 4 LS timers to find which ones are active
            for (uint8_t t = 0; t < 4; t++) {
                uint32_t freq = ledc_get_freq(LEDC_LOW_SPEED_MODE, (ledc_timer_t)t);
                if (freq > 0) {
                    LogHandler::info("ServoDiag", "LS timer %d: actualFreq=%u Hz", t, freq);
                }
            }
            for (uint8_t t = 0; t < 4; t++) {
                uint32_t freq = ledc_get_freq(LEDC_HIGH_SPEED_MODE, (ledc_timer_t)t);
                if (freq > 0) {
                    LogHandler::info("ServoDiag", "HS timer %d: actualFreq=%u Hz", t, freq);
                }
            }
            // Also print per-man bus info for the servo pins
            int8_t diagPins[] = {m_leftServoPin, m_rightServoPin, m_leftPitchServoPin};
            const char* diagNames[] = {"leftServo", "rightServo", "leftPitch"};
            for (int i = 0; i < 3; i++) {
                if (diagPins[i] >= 0) {
                    void* bus = perimanGetPinBus(diagPins[i], ESP32_BUS_TYPE_LEDC);
                    if (bus != NULL) {
                        ledc_channel_handle_t *h = (ledc_channel_handle_t *)bus;
                        LogHandler::info("ServoDiag", "%s pin %d: ch=%d timer=%d reqFreq=%u res=%d",
                            diagNames[i], diagPins[i], h->channel, h->timer_num, h->freq_hz, h->channel_resolution);
                        uint32_t actual = ledc_get_freq((ledc_mode_t)(h->channel / SOC_LEDC_CHANNEL_NUM), (ledc_timer_t)h->timer_num);
                        LogHandler::info("ServoDiag", "%s pin %d: ACTUAL freq=%u Hz", diagNames[i], diagPins[i], actual);
                    } else {
                        LogHandler::error("ServoDiag", "%s pin %d: perimanGetPinBus returned NULL!", diagNames[i], diagPins[i]);
                    }
                }
            }
        }
        #endif
        #endif // DIAGNOSTICS OFF
        // === END DIAGNOSTIC ===
        
        // Signal done
        m_initialized = true;
        return true;
    }

    // void read(const String &input) override
    // {
    //     m_tcode->read(input);
    // }
    
    void read(const char* input, size_t len) override
    {
        // for (int i = 0; i < len; i++) 
        // {
        //     read(input[i]);
        // }
        m_tcode->stringInput(input);
    }

    void read(byte input) override 
    {
        m_tcode->byteInput(input);
    }

    // String getDeviceSettings() {
    //     return m_tcode->getDeviceSettings();
    // }
// int testVar = -1;
// int testVar2 = -1;
    void execute() override {
        if(!m_initialized) 
            return;

        // === LOOP TIMING DIAGNOSTIC (disabled - re-enable for perf analysis) ===
        #if 0 // DIAGNOSTICS OFF
        #ifdef ESP_ARDUINO3
        {
            m_diagLoopCount++;
            uint32_t now = millis();
            if (now - m_diagLastPrint >= 1000) {
                uint32_t elapsed = now - m_diagLastPrint;
                float rate = (float)m_diagLoopCount * 1000.0f / (float)elapsed;
                LogHandler::info("ServoDiag", "execute() rate: %.1f Hz (%u loops in %lums)", rate, m_diagLoopCount, elapsed);
                LogHandler::info("ServoDiag", "  chRead=%uus kin=%uus common=%uus osrLedc=%uus",
                    m_diagChRead / m_diagLoopCount, m_diagKin / m_diagLoopCount,
                    m_diagCommon / m_diagLoopCount, m_diagOsrLedc / m_diagLoopCount);
                LogHandler::info("ServoDiag", "    twist=%uus squeeze=%uus valve=%uus vibe=%uus",
                    m_diagCommonTwist / m_diagLoopCount, m_diagCommonSqueeze / m_diagLoopCount,
                    m_diagCommonValve / m_diagLoopCount, m_diagCommonVibe / m_diagLoopCount);
                LogHandler::info("ServoDiag", "      valveRead=%uus valveLedc=%uus",
                    m_diagValveRead / m_diagLoopCount, m_diagValveLedc / m_diagLoopCount);
                LogHandler::info("ServoDiag", "        valveSetDuty=%uus valveUpdDuty=%uus",
                    m_diagValveSetDuty / m_diagLoopCount, m_diagValveUpdDuty / m_diagLoopCount);
                m_diagLoopCount = 0;
                m_diagChRead = m_diagKin = m_diagCommon = m_diagLedc = m_diagOsrLedc = 0;
                m_diagCommonTwist = m_diagCommonSqueeze = m_diagCommonValve = m_diagCommonVibe = 0;
                m_diagValveRead = m_diagValveLedc = 0;
                m_diagValveSetDuty = m_diagValveUpdDuty = 0;
                m_diagLastPrint = now;
            }
        }
        #endif
        #endif // DIAGNOSTICS OFF
        // === END LOOP TIMING DIAGNOSTIC ===

        if(m_deviceType != DeviceType::TVIBE)
        {
            // Collect inputs
            // These functions query the t-code object for the position/level at a specified time
            // Number recieved will be an integer, 0-9999
            //#ifdef ESP_ARDUINO3
            //uint32_t _t0 = micros();
            //#endif
            strokeTCode = channelRead(TCODE_CHANNEL_STROKE, stroke);
            rollTCode = channelRead(TCODE_CHANNEL_ROLL, roll);
            pitchTCode = channelRead(TCODE_CHANNEL_PITCH, pitch);
            //#ifdef ESP_ARDUINO3
            //uint32_t _t1 = micros(); m_diagChRead += _t1 - _t0;
            //#endif
            // If you want to mix your servos differently, enter your code below:

            if(m_deviceType == DeviceType::OSR)
            {
                //#ifdef ESP_ARDUINO3
                //uint32_t _t2 = micros();
                //#endif
                executeOSR(strokeTCode, rollTCode, pitchTCode);
                //#ifdef ESP_ARDUINO3
                //uint32_t _t3 = micros(); m_diagKin += _t3 - _t2;
                //#endif
            }
            else if(m_deviceType == DeviceType::SR6)
            {
                //#ifdef ESP_ARDUINO3
                //uint32_t _t2 = micros();
                //#endif
                executeSR6(strokeTCode, rollTCode, pitchTCode);
                //#ifdef ESP_ARDUINO3
                //uint32_t _t3 = micros(); m_diagKin += _t3 - _t2;
                //#endif
            }
        }

        //#ifdef ESP_ARDUINO3
        //uint32_t _t4 = micros();
        //#endif
        executeCommon(stroke);
        //#ifdef ESP_ARDUINO3
        //uint32_t _t5 = micros(); m_diagCommon += _t5 - _t4;
        //#endif
        // Done with servo channels

    }

private:
    const char* _TAG = TagHandler::ServoHandler;
    SettingsFactory* m_settingsFactory;
    DeviceType m_deviceType;
    bool m_initialized = false;
    char setupError[125];

	// Declare axes
    Axis* stroke = 0;
    Axis* surge = 0;
    Axis* sway = 0;
    Axis* roll = 0;
    Axis* pitch = 0;

    int8_t m_leftServoPin = -1;
    int8_t m_rightServoPin = -1;
    int8_t m_rightUpperServoPin = -1;
    int8_t m_leftUpperServoPin = -1;
    int8_t m_leftPitchServoPin = -1;
    int8_t m_rightPitchServoPin = -1;

    int8_t m_lowerLeftServoChannel = -1;
    int8_t m_lowerRightServoChannel = -1;
    int8_t m_upperLeftServoChannel = -1;
    int8_t m_upperRightServoChannel = -1;
    int8_t m_leftPitchServoChannel = -1;
    int8_t m_rightPitchServoChannel = -1;

    int m_leftServo_Int = -1;
    int m_rightServo_Int = -1;
    int m_leftUpperServo_Int = -1;
    int m_rightUpperServo_Int = -1;
    int m_pitchLeftServo_Int = -1;
    int m_pitchRightServo_Int = -1;

    // Position variables
    int strokeTCode = 5000,
        surgeTCode = 5000,
        swayTCode = 5000;
    // Rotation variables
    int rollTCode,pitchTCode;

    // Loop timing diagnostic
    #ifdef ESP_ARDUINO3
    uint32_t m_diagLoopCount = 0;
    uint32_t m_diagLastPrint = 0;
    uint32_t m_diagChRead = 0;
    uint32_t m_diagKin = 0;
    uint32_t m_diagCommon = 0;
    uint32_t m_diagLedc = 0;
    uint32_t m_diagOsrLedc = 0;
    #endif

    void executeOSR(int strokeTcode, int rollTcode, int pitchTcode) {
        // Calculate arm angles
        // Linear scale inputs to servo appropriate numbers
        int stroke,roll,pitch;
        if(m_settingsFactory->getInverseStroke()) 
        {
            stroke = map(strokeTcode,TCODE_MIN,TCODE_MAX,350,-350);
            roll   = map(rollTcode,TCODE_MIN,TCODE_MAX,180,-180);
        } 
        else 
        {
            stroke = map(strokeTcode,TCODE_MIN,TCODE_MAX,-350,350);
            roll   = map(rollTcode,TCODE_MIN,TCODE_MAX,-180,180);
        }
        if(m_settingsFactory->getInversePitch()) 
        {
            pitch  = map(pitchTcode,TCODE_MIN,TCODE_MAX,350,-350);
        }
        else
        {
            pitch  = map(pitchTcode,TCODE_MIN,TCODE_MAX,-350,350);
        }

        int leftDuty = map(m_settingsFactory->getLeftServo_ZERO() + stroke + roll,0,m_leftServo_Int,0,m_servoPWMMaxDuty);
        int rightDuty = map(m_settingsFactory->getRightServo_ZERO() - stroke + roll,0,m_rightServo_Int,0,m_servoPWMMaxDuty);
        int pitchDuty = map(m_settingsFactory->getPitchLeftServo_ZERO() - pitch,0,m_pitchLeftServo_Int,0,m_servoPWMMaxDuty);

#ifndef ESP_PROG
        #ifdef ESP_ARDUINO3
        ledcWriteNoSpinLock(m_leftServoPin, leftDuty);
        ledcWriteNoSpinLock(m_rightServoPin, rightDuty);
        ledcWriteNoSpinLock(m_leftPitchServoPin, pitchDuty);
        #else
        ledcWrite(m_lowerLeftServoChannel, leftDuty);
        ledcWrite(m_lowerRightServoChannel, rightDuty);
        ledcWrite(m_leftPitchServoChannel, pitchDuty);
        #endif
#endif
}

    void executeSR6(int strokeTcode, int rollTcode, int pitchTcode) 
    {
        surgeTCode = channelRead(TCODE_CHANNEL_SURGE, surge);
        swayTCode = channelRead(TCODE_CHANNEL_SWAY, sway);
        // SR6 Kinematics
        // Calculate arm angles
        int roll,pitch,fwd,thrust,side;
        if(m_settingsFactory->getInverseStroke()) 
        {
            roll = map(rollTcode,TCODE_MIN,TCODE_MAX,3000,-3000);
            pitch = map(pitchTcode,TCODE_MIN,TCODE_MAX,2500,-2500);
            fwd = map(surgeTCode,TCODE_MIN,TCODE_MAX,3000,-3000);
            thrust = map(strokeTcode,TCODE_MIN,TCODE_MAX,6000,-6000);
            side = map(swayTCode,TCODE_MIN,TCODE_MAX,3000,-3000);   
        } 
        else 
        {
            roll = map(rollTcode,TCODE_MIN,TCODE_MAX,-3000,3000);
            pitch = map(pitchTcode,TCODE_MIN,TCODE_MAX,-2500,2500);
            fwd = map(surgeTCode,TCODE_MIN,TCODE_MAX,-3000,3000);
            thrust = map(strokeTcode,TCODE_MIN,TCODE_MAX,-6000,6000);
            side = map(swayTCode,TCODE_MIN,TCODE_MAX,-3000,3000); 
        }

        // Main arms
        int lowerLeftValue = SetMainServo(16248 - fwd, 1500 + thrust + roll); // Lower left servo
        int lowerRightValue = SetMainServo(16248 - fwd, 1500 + thrust - roll); // Lower right servo
        int upperLeftValue = SetMainServo(16248 - fwd, 1500 - thrust - roll); // Upper left servo
        int upperRightValue = SetMainServo(16248 - fwd, 1500 - thrust + roll); // Upper right servo
        int pitchLeftValue = SetPitchServo(16248 - fwd, 4500 - thrust, side - 1.5*roll, -pitch);
        int pitchRightValue = SetPitchServo(16248 - fwd, 4500 - thrust, -side + 1.5*roll, -pitch);

        int lowerLeftDuty = map(m_settingsFactory->getLeftServo_ZERO() - lowerLeftValue,0,m_leftServo_Int,0,m_servoPWMMaxDuty);
        int lowerRightDuty = map(m_settingsFactory->getRightServo_ZERO() + lowerRightValue,0,m_rightServo_Int,0,m_servoPWMMaxDuty);
        int upperLeftDuty = map(m_settingsFactory->getLeftUpperServo_ZERO() + upperLeftValue,0,m_leftUpperServo_Int,0,m_servoPWMMaxDuty);
        int upperRightDuty = map(m_settingsFactory->getRightUpperServo_ZERO() - upperRightValue,0,m_rightUpperServo_Int,0,m_servoPWMMaxDuty);
        uint16_t pitchLeftZero = m_settingsFactory->getPitchLeftServo_ZERO();
        uint16_t pitchRightZero = m_settingsFactory->getPitchRightServo_ZERO();
        int pitchLeftDuty = map(constrain(pitchLeftZero - pitchLeftValue, pitchLeftZero - 600, pitchLeftZero + 1000), 0, m_pitchLeftServo_Int, 0, m_servoPWMMaxDuty);
        int pitchRightDuty = map(constrain(pitchRightZero + pitchRightValue, pitchRightZero - 1000, pitchRightZero + 600), 0, m_pitchRightServo_Int, 0, m_servoPWMMaxDuty);
        // Set Servos
#if !ESP_PROG
        #ifdef ESP_ARDUINO3
        ledcWriteNoSpinLock(m_leftServoPin, lowerLeftDuty);
        ledcWriteNoSpinLock(m_rightServoPin, lowerRightDuty);
        ledcWriteNoSpinLock(m_leftUpperServoPin, upperLeftDuty);
        ledcWriteNoSpinLock(m_rightUpperServoPin, upperRightDuty);
        ledcWriteNoSpinLock(m_leftPitchServoPin, pitchLeftDuty);
        ledcWriteNoSpinLock(m_rightPitchServoPin, pitchRightDuty);
        #else
        ledcWrite(m_lowerLeftServoChannel, lowerLeftDuty);
        ledcWrite(m_lowerRightServoChannel, lowerRightDuty);
        ledcWrite(m_upperLeftServoChannel, upperLeftDuty);
        ledcWrite(m_upperRightServoChannel, upperRightDuty);
        ledcWrite(m_leftPitchServoChannel, pitchLeftDuty);
        ledcWrite(m_rightPitchServoChannel, pitchRightDuty);
        #endif
#endif
    }

    // Function to calculate the angle for the main arm servos
    // Inputs are target x,y coords of receiver pivot in 1/100 of a mm
    int SetMainServo(float x, float y) 
    {
        x /= 100; y /= 100;          // Convert to mm
        float gamma = atan2(x,y);    // Angle of line from servo pivot to receiver pivot
        float csq = sq(x) + sq(y);   // Square of distance between servo pivot and receiver pivot
        float c = sqrt(csq);         // Distance between servo pivot and receiver pivot
        float beta = acos(constrain((csq - 28125)/(100*c), -1, 1));  // Angle between c-line and servo arm
        int out = ms_per_rad*(gamma + beta - 3.14159); // Servo signal output, from neutral
        return out;
    }


    // Function to calculate the angle for the pitcher arm servos
    // Inputs are target x,y,z coords of receiver upper pivot in 1/100 of a mm
    // Also pitch in 1/100 of a degree
    int SetPitchServo(float x, float y, float z, float pitch) 
    {
        pitch *= 0.0001745; // Convert to radians
        x += 5500*sin(0.2618 + pitch);
        y -= 5500*cos(0.2618 + pitch);
        x /= 100; y /= 100; z /= 100;   // Convert to mm
        float bsq = 36250 - sq(75 + z); // Equivalent arm length
        float gamma = atan2(x,y);       // Angle of line from servo pivot to receiver pivot
        float csq = sq(x) + sq(y);      // Square of distance between servo pivot and receiver pivot
        float c = sqrt(csq);            // Distance between servo pivot and receiver pivot
        float beta = acos(constrain((csq + 5625 - bsq)/(150*c), -1, 1)); // Angle between c-line and servo arm
        int out = ms_per_rad*(gamma + beta - 3.14159); // Servo signal output, from neutral
        return out;
    }
};
