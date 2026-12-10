// SSR1-P_TCode_ESP32_Alpha2
// by TempestMAx 23-2-2023
// Please copy, share, learn, innovate, give attribution.
// Decodes T-code commands and uses them to control servos a single brushless motor
// It can handle:
//   3x linear channels (L0, L1, L2)
//   3x rotation channels (R0, R1, R2)
//   3x vibration channels (V0, V1, V2)
//   3x auxilliary channels (A0, A1, A2)
// This code is designed to drive the SSR1 stroker robot, but is also intended to be
// used as a template to be adapted to run other t-code controlled arduino projects
// Have fun, play safe!
// History:
// Alpha1 - First release. 2-2-2023
// Alpha2 - Encoder moved to PIN33, End switch pin removed and start sequence changed. 23-2-2023
// Modifications by Khrull (Fain)

#pragma once

#include <SimpleFOC.h>
#include <SimpleFOCDrivers.h>
#include <encoders/mt6701/MagneticSensorMT6701SSI.h>
#include "TCode0_3.h"
#include "settings/SettingsHandler.h"
#include "Global.h"
#include "MotorHandler0_3.h"
#include "logging/TagHandler.h"
#include "settingsFactory.h"
#include "MT6701SSIChecked.h"
#include "EncoderTracker.h"
#include "BLDCAlignment.h"
#include "MotorDriverFault.h"

#define ENCODER_HEALTH_PERIOD_MS 30000

// Control constants
// (a.k.a. magic numbers for Eve)
// P_CONST and LOW_PASS are now sourced from BLDC_PID_PROPORTIONAL_CONST and
// BLDC_LOWPASS_FILTER settings (defaults in settingConstants.h).
#define MAX_CONTROL_VOLTAGE 3.0f // Maximum voltage the P-controller can command in normal operation

#define STALL_ANGLE_THRESHOLD 0.05f        // Minimum angle change (rad) to count as movement
#define STALL_TIMEOUT_MS 2000              // Time (ms) of no movement before declaring a stall
#define STALL_POSITION_ERROR_THRESHOLD 500 // Min position error (0-9999) to consider motor "trying to move"

// // encoder position monitor variables
// volatile int encoderPulseLength = 464;
// volatile int encoderPulseCycle = 920;
// volatile int encoderPulseStart = 0;
// volatile int lastEncoderPulseCycle;
// // range is 5-928
// volatile int longest = 500;
// volatile int shortest = 500;

// Encoder Interrupt detector
// void IRAM_ATTR encoderChange() {
//     long currentMicros = esp_timer_get_time();
//     if(digitalRead(SettingsHandler::getBLDC_Encoder_PIN()) == HIGH)
//     {
//         encoderPulseCycle = currentMicros-encoderPulseStart;
//         encoderPulseStart = currentMicros;
//     }
//     else
//     {
//         encoderPulseLength = currentMicros-encoderPulseStart;
//     }
// }

class BLDCHandler0_3 : public MotorHandler0_3
{

public:
    BLDCHandler0_3() : MotorHandler0_3(new TCode0_3()) {}

    void setup() override
    {
        LogHandler::debug(Tags::Motor, "BLDCHandler0_3::setup");
        bootmode = true;
        m_settingsFactory = SettingsFactory::getInstance();
        // PinMapInfo pinMapInfo = m_settingsFactory->getPins();
        PinMapSSR1PCB *pinMap = PinMapSSR1PCB::getInstance();
        int pullyCircumference = -1;
        m_settingsFactory->getValue(BLDC_PULLEY_CIRCUMFERENCE, pullyCircumference);
        int strokeLength = -1;
        m_settingsFactory->getValue(BLDC_STROKELENGTH, strokeLength);
        int railLength = -1;
        m_settingsFactory->getValue(BLDC_RAILLENGTH, railLength);
        ANG_TO_POS = (10000 * pullyCircumference) / (2 * 3.14159 * strokeLength); // Number to convert a motor angle to a 0-10000 axis position
        LogHandler::debug(Tags::Motor, "ANG_TO_POS: %f", ANG_TO_POS);
        TOP_START_OFFSET = 2 * 3.14156 * strokeLength / pullyCircumference; // Angle turned by pulley for a full stroke
        LogHandler::debug(Tags::Motor, "TOP_START_OFFSET: %f", TOP_START_OFFSET);
        ENDSTOP_START_OFFSET = 2 * 3.14159 * (railLength - strokeLength) / (2 * pullyCircumference); // Offset angle from bottom endstop on startup (rad)
        LogHandler::debug(Tags::Motor, "ENDSTOP_START_OFFSET: %f", ENDSTOP_START_OFFSET);

        // Control loop tunables (loaded once at boot)
        m_pConst = BLDC_PID_PROPORTIONAL_CONST_DEFAULT;
        m_settingsFactory->getValue(BLDC_PID_PROPORTIONAL_CONST, m_pConst);
        m_lowPass = BLDC_LOWPASS_FILTER_DEFAULT;
        m_settingsFactory->getValue(BLDC_LOWPASS_FILTER, m_lowPass);
        LogHandler::info(Tags::Motor, "BLDC P-const: %f, LowPass: %f", m_pConst, m_lowPass);

        // Begin tracking encoder
        // SSR1PCB always ships with an MT6701 SSI encoder, so the encoder
        // type is hardcoded here. Any saved BLDC_Encoder value is ignored
        // (the web UI also locks the dropdown for SSR1PCB).
        BLDCEncoderType encoderType = BLDCEncoderType::MT6701;
        LogHandler::debug(Tags::Motor, "Encoder type: %d (forced MT6701 SSI for SSR1PCB)", encoderType);

        if (encoderType == BLDCEncoderType::MT6701)
        {
            LogHandler::info(Tags::Motor, "Selected encoder: MT6701");
            if (pinMap->chipSelect() > -1)
            {
                LogHandler::info(Tags::Motor, "Setup BLDC motor on MT6701 chip select pin: %d", pinMap->chipSelect());
                m_mt6701 = new MT6701SSIChecked(pinMap->chipSelect());
                sensorMT6701 = m_mt6701;
            }
            else
            {
                LogHandler::error(Tags::Motor, "Invalid ChipSelect pin %d", pinMap->chipSelect());
                m_initFailed = true;
                return;
            }
        }
        else if (encoderType == BLDCEncoderType::PWM)
        {
            LogHandler::info(Tags::Motor, "Selected encoder: PWM");
            if (pinMap->encoder() > -1)
            {
                LogHandler::info(Tags::Motor, "Setup BLDC motor on PWM encoder pin: %d", pinMap->encoder());
                sensorPWM = new MagneticSensorPWM(pinMap->encoder(), 5, 928);
            }
            else
            {
                LogHandler::error(Tags::Motor, "Invalid encoder pin %d", pinMap->encoder());
                m_initFailed = true;
                return;
            }
        }
        else
        {
            if (pinMap->chipSelect() > -1)
            {
                LogHandler::info(Tags::Motor, "Selected encoder: SPI");
                LogHandler::info(Tags::Motor, "Setup BLDC motor on SPI chip select pin: %d", pinMap->chipSelect());
                sensorSPI = new MagneticSensorSPI(pinMap->chipSelect(), 14, 0x3FFF);
            }
            else
            {
                LogHandler::error(Tags::Motor, "Invalid ChipSelect pin %d", pinMap->chipSelect());
                m_initFailed = true;
                return;
            }
        }
#if CONFIG_IDF_TARGET_ESP32S3
        // SSR1PCB V2.0 wires the MS8313's nRESET/nSLEEP/nFAULT to the ESP: clear a fault
        // latched in an earlier session (it survives a soft reset) before using the driver.
        if (pinMap->boardType() == BoardType::SSR1PCB_V2)
        {
            m_driverFault.begin(PinMapSSR1PCBV2::DRIVER_NRESET_PIN, PinMapSSR1PCBV2::DRIVER_NSLEEP_PIN, PinMapSSR1PCBV2::DRIVER_NFAULT_PIN);
            m_driverFault.reset("boot");
        }
#endif
        // BLDC motor & driver instance
        motorA = new BLDCMotor(11, 11.1);
        // BLDCDriver3PWM driver = BLDCDriver3PWM(pwmA, pwmB, pwmC, Enable(optional));
        LogHandler::info(Tags::Motor, "Setup BLDC PWM pins 1: %d, 2: %d, 3: %d, enable: %d", pinMap->pwmChannel1(), pinMap->pwmChannel2(), pinMap->pwmChannel3(), pinMap->enable());
        driverA = new BLDCDriver3PWM(pinMap->pwmChannel1(), pinMap->pwmChannel2(), pinMap->pwmChannel3(), pinMap->enable());

        // Start serial connection and report status
        m_tcode->setup(FIRMWARE_VERSION_NAME);

        // #ESP32# Enable EEPROM
        // EEPROM.begin(320); Done in TCode class

        // Register device axes
        m_tcode->RegisterAxis(TCODE_CHANNEL_STROKE, "Up");
        m_settingsFactory->getValue(BLDC_USEHALLSENSOR, m_useHallSensor);
        m_hallSensorPin = pinMap->hallEffect();
        if (m_useHallSensor && m_hallSensorPin > -1)
        {
            LogHandler::info(Tags::Motor, "Using Hall Sensor");
            // Set pinmode for hall sensor
            pinMode(m_hallSensorPin, INPUT_PULLUP);
        }
        else if (m_useHallSensor)
        {
            LogHandler::warning(Tags::Motor, "Use hall sensor true but pin is invalid %d...ignoring", pinMap->hallEffect());
            m_useHallSensor = false;
            // m_settingsFactory->setValue(BLDC_USEHALLSENSOR, m_useHallSensor);
        }

        // initialise encoder hardware
        if (sensorMT6701)
        {
            // SPI.begin(pinMap->i2cScl(), pinMap->i2cSda(), 11, pinMap->chipSelect()); // Do we need MOSI custom?
            sensorMT6701->init();
            LogHandler::debug(Tags::Motor, "init sensorMT6701");
        }
        else if (sensorPWM)
        {
            sensorPWM->init();
            LogHandler::debug(Tags::Motor, "init sensorPWM");
        }
        else
        {
            // SPI.begin(pinMap->i2cScl(), pinMap->i2cSda(), 11, pinMap->chipSelect()); // Do we need this custom?
            sensorSPI->init();
            LogHandler::debug(Tags::Motor, "init sensorSPI");
        }

        // driver config
        // Max DC voltage allowed - default voltage_limit
        double motorAVoltage = BLDC_MOTORA_VOLTAGE_DEFAULT;
        m_settingsFactory->getValue(BLDC_MOTORA_VOLTAGE, motorAVoltage);
        LogHandler::info(Tags::Motor, "BLDC voltage_limit: %f", motorAVoltage);
        driverA->voltage_limit = motorAVoltage;
        // power supply voltage [V]
        double supplyAVoltage = BLDC_MOTORA_SUPPLY_DEFAULT;
        m_settingsFactory->getValue(BLDC_MOTORA_SUPPLY, supplyAVoltage);
        LogHandler::info(Tags::Motor, "BLDC voltage_power_supply: %f", supplyAVoltage);
        driverA->voltage_power_supply = supplyAVoltage;
        // driver init
        int driverInitStatus = driverA->init();
        LogHandler::info(Tags::Motor, "BLDCDriver3PWM->init() returned: %d (1=ok, 0=fail)", driverInitStatus);
        // Force the driver into the enabled state so the gate-driver chip
        // is actually receiving its EN signal during alignment. Some boards
        // (and some SimpleFOC code paths) leave this de-asserted until the
        // first move(); without it the alignment voltage is never reflected
        // on the motor windings and we get "Failed to notice movement".
        driverA->enable();
        LogHandler::info(Tags::Motor, "BLDCDriver3PWM enabled (EN pin %d driven HIGH)", pinMap->enable());

        // limiting motor movements
        double motorACurrent = BLDC_MOTORA_CURRENT_DEFAULT;
        m_settingsFactory->getValue(BLDC_MOTORA_CURRENT, motorACurrent);
        LogHandler::debug(Tags::Motor, "Current: %f", motorACurrent);
        motorA->current_limit = motorACurrent; // [Amps]

        // set control loop type to be used
        motorA->torque_controller = TorqueControlType::voltage;
        motorA->controller = MotionControlType::torque;

        // link the motor to the sensor
        if (sensorMT6701)
        {
            motorA->linkSensor(sensorMT6701);
            LogHandler::debug(Tags::Motor, "linkSensor sensorMT6701");
        }
        else if (sensorPWM)
        {
            motorA->linkSensor(sensorPWM);
            LogHandler::debug(Tags::Motor, "linkSensor sensorPWM");
        }
        else
        {
            motorA->linkSensor(sensorSPI);
            LogHandler::debug(Tags::Motor, "linkSensor sensorSPI");
        }
        // link the motor and the driver
        motorA->linkDriver(driverA);

        // initialize motor
        motorA->init();
        // Route SimpleFOC monitor/debug output to the web UI motor status
        // (debug info DEBUG_INFO_MOTOR_STATE) and the log instead of raw Serial.
        LogHandler::clearStatus();
        motorA->useMonitoring(m_motorAStatus);
        SimpleFOCDebug::enable(&m_motorStatus);

        // init current sense
        bool paramsKnown = BLDC_MOTORA_PARAMETERSKNOWN_DEFAULT;
        m_settingsFactory->getValue(BLDC_MOTORA_PARAMETERSKNOWN, paramsKnown);
        if (paramsKnown)
        {
            double zeroElecAngle = BLDC_MOTORA_ZEROELECANGLE_DEFAULT;
            m_settingsFactory->getValue(BLDC_MOTORA_ZEROELECANGLE, zeroElecAngle);
            // Set sensor angle and pre-set zero angle to current angle
            LogHandler::info(Tags::Motor, "Setting MotorA parameters: %f", zeroElecAngle);
            motorA->sensor_direction = MotorA_SensorDirection;
            motorA->zero_electric_angle = zeroElecAngle; // rad
        }

        // Detect the sensor direction ourselves so calibration also works with the
        // carriage against either end stop: SimpleFOC's sweep, retried in the
        // opposite order if the first fails (BLDCAlignment.h).
        bool aligned = true;
        if (!paramsKnown)
            aligned = BLDCAlignment::alignFromAnyPosition(motorA, activeSensor(), m_motorStatus);

        if (aligned && motorA->initFOC())
        {
            LogHandler::info(Tags::Motor, "FOC init success!");
        }
        else
        {
            LogHandler::error(Tags::Motor, aligned ? "FOC init failed!" : "FOC init skipped: sensor alignment failed");
            motorA->disable();
            // return;
            m_initFailed = true;
        }
        LogHandler::info(Tags::Motor, "BLDC_MotorA_ZeroElecAngle %f", motorA->zero_electric_angle);
        LogHandler::info(Tags::Motor, "Sensor direction %s; position loop uses the direction-normalized angle",
                         motorA->sensor_direction == Direction::CCW ? "CCW" : motorA->sensor_direction == Direction::CW ? "CW" : "UNKNOWN");

        // link the motor to the sensor
        {
            // Multi-turn tracking is owned by m_tracker from here on (EncoderTracker.h).
            Sensor *sensor = activeSensor();
            sensor->update();
            m_tracker.reset(driveMechanicalAngle(sensor), micros());
            zeroAngle = m_tracker.angle();
            LogHandler::debug(Tags::Motor, "Encoder zeroAngle: %f", zeroAngle);
        }

        setupCommon();
        sendStartupInfo();

        // Signal ready to start
        if (m_initFailed)
            LogHandler::info(Tags::Motor, "Error in setup");
        else
            LogHandler::info(Tags::Motor, "Ready!");
    }

    void read(byte inByte) override
    {
        m_tcode->read(inByte);
    }

    void read(const char *input, size_t len) override
    {
        for (int i = 0; i < len; i++)
        {
            read(input[i]);
        }
    }

    void setMessageCallback(TCodeCommandCallback function) override
    {
        m_tcode->setMessageCallback(function);
    }

    /**
     * Re-run the FOC calibration: sensor direction and pole pair check
     * (BLDCAlignment, either sweep order, so it works at an end stop) and the
     * zero electrical angle (initFOC), ignoring any stored parameters. Then
     * re-home. This is also the way out of a failed calibration at boot, which
     * leaves m_initFailed set and the motor disabled.
     */
    void recalibrate() override
    {
        if (!motorA || !(sensorMT6701 || sensorPWM || sensorSPI))
        {
            LogHandler::error(Tags::Motor, "Recalibrate ignored: motor hardware was never set up (check the pin settings)");
            return;
        }
        LogHandler::info(Tags::Motor, "Recalibrate: re-running FOC calibration");
        LogHandler::clearStatus();
        m_initFailed = true; // until calibration succeeds, execute() stays idle
        m_driverFault.reset("recalibrate");
        motorA->enable();
        motorA->sensor_direction = Direction::UNKNOWN;
        motorA->zero_electric_angle = NOT_SET;
        const bool aligned = BLDCAlignment::alignFromAnyPosition(motorA, activeSensor(), m_motorStatus);
        if (!aligned || !motorA->initFOC())
        {
            LogHandler::error(Tags::Motor, aligned ? "Recalibrate: FOC init failed" : "Recalibrate: sensor alignment failed");
            motorA->disable();
            return;
        }
        LogHandler::info(Tags::Motor, "Recalibrate: FOC init success, zero elec angle %f, sensor direction %s",
                         motorA->zero_electric_angle, motorA->sensor_direction == Direction::CCW ? "CCW" : "CW");
        m_initFailed = false;
        // The direction may have changed: restart multi-turn tracking in the new frame.
        Sensor *sensor = activeSensor();
        sensor->update();
        m_tracker.reset(driveMechanicalAngle(sensor), micros());
        zeroAngle = m_tracker.angle();
        rehome();
    }

    /**
     * Re-run the homing routine that finds the endpoint and establishes
     * zeroAngle. Also the recovery path out of a stall: that leaves the driver
     * disabled and the axis zero untrustworthy, which is exactly what homing
     * fixes.
     */
    void rehome() override
    {
        if (m_initFailed)
        {
            LogHandler::error(Tags::Motor, "Re-home ignored: motor is not calibrated, run Recalibrate first");
            return;
        }
        LogHandler::info(Tags::Motor, "Re-home: restarting position zeroing routine");
        m_driverFault.reset("re-home");
        motorA->enable();
        m_stalled = false;
        m_stallPinsKilled = false;
        m_stallStartMs = millis();
        bootmode = true;
        startTime = 0; // execute() re-stamps it and restarts the ramp
        motorVoltage = 0.00;
    }

    void execute() override
    {

        if (m_initFailed)
        {
            return;
        }
        // Once stalled, use SimpleFOC's disable which properly zeroes PWM
        // duty via the LEDC peripheral.  Plain pinMode()/digitalWrite()
        // does NOT detach the pin from LEDC on ESP-IDF 5.x, so the motor
        // would keep spinning at whatever voltage was last commanded.
        if (m_stalled)
        {
            if (!m_stallPinsKilled)
            {
                motorA->disable();
                m_stallPinsKilled = true;
                LogHandler::error(Tags::Motor, "Motor disabled via SimpleFOC after stall");
            }
            return;
        }
        m_driverFault.poll();
        if (!startTime)
        {
            // Record start time
            startTime = millis();
            LogHandler::info(Tags::Motor, "Bootmode calibration starting, startTime: %lu, hallSensor: %s", startTime, m_useHallSensor ? "yes" : "no");
        }
        // Run motor FOC loop
        motorA->loopFOC();

        // Collect inputs
        // These functions query the t-code object for the position/level at a specified time
        // Number recieved will be an integer, 0-9999
        int xLin = channelRead(TCODE_CHANNEL_STROKE);
        if (m_settingsFactory->getInverseStroke())
        {
            xLin = 9999 - xLin;
        }
        // LogHandler::verbose(Tags::Motor, "xLin: %ld", xLin);

        // Update sensor position. Multi-turn tracking is done here rather than
        // by SimpleFOC (see EncoderTracker.h); the hint lets a long loop gap be
        // reconciled against where the carriage was being commanded.
        const uint32_t nowUs = micros();
        Sensor *sensor = activeSensor();
        sensor->update();
        const bool freshSample = m_mt6701 ? m_mt6701->lastReadOk() : true;
        // Loop gaps are bridged by velocity dead-reckoning only. The commanded
        // position is not a usable hint: during fast strokes the carriage lags the
        // command by more than half a pulley turn, and reconciling against it added
        // or removed whole turns (60 mm) after each gap.
        float angle = m_tracker.update(driveMechanicalAngle(sensor), freshSample, nowUs, 0.0f, false);
        EncoderTracker::GapReport gap;
        if (m_tracker.takeGapReport(gap))
        {
            LogHandler::warning(Tags::Motor, "Encoder: control loop stalled %lu ms, shaft moved %.2f turns, turn count adjusted by %ld (%s)",
                                (unsigned long)(gap.gapUs / 1000), gap.movedTurns, (long)gap.turnsAdjusted,
                                gap.usedHint ? "against commanded position" : "dead-reckoned");
        }
        // Determine the linear position of the receiver in (0-10000)
        xPosition = (angle - zeroAngle) * ANG_TO_POS;
        // LogHandler::verbose(Tags::Motor, "zeroAngle: %f", zeroAngle);

        // Control by motor voltage
        float motorVoltageNew;
        // Mode 0 is startup mode.
        // Distance of travel is 12,000 (>10,000) just to make sure that the receiver reaches the top/bottom.
        if (bootmode)
        {
            // If using a hall sensor, roll upwards until the magnet triggers the hall effect sensor
            if (m_useHallSensor)
            {
                // LogHandler::verbose(Tags::Motor, "Hall senso millis()-startTime: %ld", millis()-startTime);
                xLin = map(millis() - startTime, 0, 2000, 0, 12000);
                if (!digitalRead(m_hallSensorPin))
                {
                    LogHandler::info(Tags::Motor, "Set bootmode false read hall");
                    bootmode = false;
                    zeroAngle = angle - TOP_START_OFFSET;
                    m_stallAngle = angle;
                    m_stallStartMs = millis();
                }
                else if (millis() > (startTime + 2000))
                {
                    // Timeout after two seconds if sensor not triggered
                    bootmode = false;
                    LogHandler::info(Tags::Motor, "Set bootmode false hall timeout");
                    zeroAngle = angle - TOP_START_OFFSET - ENDSTOP_START_OFFSET;
                    m_stallAngle = angle;
                    m_stallStartMs = millis();
                }
                motorVoltageNew = m_pConst * (xLin - xPosition);
            }
            else
            {
                // Otherwise roll downwards for two seconds and press against bottom stop.
                // LogHandler::verbose(Tags::Motor, "millis()-startTime: %ld", millis()-startTime);
                xLin = map(millis() - startTime, 0, 2000, 0, -12000);
                if (millis() > (startTime + 2000))
                {
                    bootmode = false;
                    LogHandler::info(Tags::Motor, "Set bootmode false NO HALL timeout");
                    zeroAngle = angle + ENDSTOP_START_OFFSET;
                    m_stallAngle = angle;
                    m_stallStartMs = millis();
                }
                motorVoltageNew = m_pConst * (xLin - xPosition);
                if (motorVoltageNew < -0.5)
                {
                    motorVoltageNew = -0.5;
                }
            }
            // Otherwise set motor voltage based on position error
        }
        else
        {
            motorVoltageNew = m_pConst * (xLin - xPosition);
            // Clamp voltage to prevent full-speed runaway
            if (motorVoltageNew > MAX_CONTROL_VOLTAGE)
                motorVoltageNew = MAX_CONTROL_VOLTAGE;
            else if (motorVoltageNew < -MAX_CONTROL_VOLTAGE)
                motorVoltageNew = -MAX_CONTROL_VOLTAGE;
        }
        // Low pass filter to reduce motor noise
        motorVoltage = m_lowPass * motorVoltage + (1 - m_lowPass) * motorVoltageNew;

        // Encoder stall detection: only trigger when motor has significant
        // position error (should be moving) but encoder shows no change.
        if (!bootmode)
        {
            float posError = fabs((float)xLin - xPosition);
            if (posError > STALL_POSITION_ERROR_THRESHOLD)
            {
                // Motor should be moving - check if encoder is changing
                if (fabs(angle - m_stallAngle) > STALL_ANGLE_THRESHOLD)
                {
                    m_stallAngle = angle;
                    m_stallStartMs = millis();
                }
                else if (millis() - m_stallStartMs > STALL_TIMEOUT_MS)
                {
                    LogHandler::error(Tags::Motor,
                                      "Motor stalled: encoder moved < %.2f rad in %d ms while %.0f from target (position %.0f, command %d), voltage %.2f; "
                                      "encoder %lu bad frames / %lu reads, status 0x%x; driver nFAULT %s. Disabling motor.",
                                      STALL_ANGLE_THRESHOLD, STALL_TIMEOUT_MS, posError, xPosition, xLin, motorVoltage,
                                      (unsigned long)(m_mt6701 ? m_mt6701->badFrames() : 0), (unsigned long)(m_mt6701 ? m_mt6701->reads() : 0),
                                      (unsigned)(m_mt6701 ? m_mt6701->lastStatus() : 0), m_driverFault.faultState());
                    m_motorStatus.printf("Stalled %.0f from target, driver nFAULT %s\n", posError, m_driverFault.faultState());
                    m_stalled = true;
                    return;
                }
            }
            else
            {
                // Motor near target - reset stall timer
                m_stallAngle = angle;
                m_stallStartMs = millis();
            }
        }

        // Motion control function
        motorA->move(motorVoltage);

        if (!bootmode)
            reportEncoderHealth(millis());

        if (LogHandler::getLogLevel() == LogLevel::VERBOSE)
        {
            unsigned long currentMillis = millis();
            if (currentMillis - previousMillis >= interval)
            {
                previousMillis = currentMillis;
                LogHandler::verbose(Tags::Motor, "xPosition: %f \t motorVoltage: %f \t bootmode: %ld \t xLin: %ld \t zeroAngle: %f \t angle: %f", xPosition, motorVoltage, bootmode, xLin, zeroAngle, angle);
                counter = 0;
            }
            counter++;
        }

        executeCommon(xLin);
    }

private:
    // Print adapter that forwards SimpleFOC monitor/debug output to the web UI
    // motor status (SettingsFactory::addMotorStatus) and the log.
    // SimpleFOC emits numbers one character at a time, so output is buffered
    // per line: one status entry (and one debug-info save) per line instead of
    // per character, and no reads past a single, unterminated byte.
    class PrintMotorStatus : public Print
    {
    public:
        PrintMotorStatus(const char *name) : m_name(name) {}

        size_t write(uint8_t c) override
        {
            if (c == 0)
                return 0;
            if (c == '\r')
                return 1;
            if (c == '\n')
            {
                flushLine();
                return 1;
            }
            m_line[m_len++] = (char)c;
            if (m_len >= sizeof(m_line) - 1)
                flushLine();
            return 1;
        }

        size_t write(const uint8_t *buffer, size_t size) override
        {
            if (!buffer)
                return 0;
            for (size_t i = 0; i < size; i++)
                write(buffer[i]);
            return size;
        }

    private:
        void flushLine()
        {
            if (!m_len)
                return;
            m_line[m_len] = '\0';
            LogHandler::postStatus(m_name, m_line); // persisted on the log drain task, not here
            LogHandler::info(Tags::Motor, "[%s] %s", m_name, m_line);
            m_len = 0;
        }
        const char *m_name;
        char m_line[128] = {0};
        size_t m_len = 0;
    };
    PrintMotorStatus m_motorAStatus{"motorAStatus"};
    PrintMotorStatus m_motorStatus{"motorStatus"};

    SettingsFactory *m_settingsFactory;
    bool m_useHallSensor = false;
    int8_t m_hallSensorPin = -1;
    // Tunables loaded from settings at boot
    float m_pConst = BLDC_PID_PROPORTIONAL_CONST_DEFAULT;
    float m_lowPass = BLDC_LOWPASS_FILTER_DEFAULT;
    // Drive Parameters

    // The control code needs to know the angle of the motor relative to the encoder - "Zero elec. angle".
    // If a value is not entered it will perform a quick operation on startup to estimate this.
    // This will be displayed in the serial monitor each time the device starts up.
    // If the device is noticably faster in one direction the angle is out of alignment, try increasing or decreasing it by small increments (eg +/- 0.1).
    // Direction assumed when the FOC parameters are loaded from settings instead of
    // being detected by initFOC() (BLDC_MotorA_ParametersKnown). The position loop
    // normalizes the encoder by motorA->sensor_direction (see driveMechanicalAngle),
    // so a unit that aligns as CCW no longer runs away; only use the known-parameter
    // path on units that aligned as CW, since the stored zero electric angle was
    // measured with that direction. If homing drives to the TOP stop instead of the
    // bottom, the phase order is reversed: rotate the motor connector 180 degrees.
    Direction MotorA_SensorDirection = Direction::CW;

    // BLDC motor & driver instance
    BLDCMotor *motorA;
    // BLDCDriver3PWM driver = BLDCDriver3PWM(pwmA, pwmB, pwmC, Enable(optional));
    BLDCDriver3PWM *driverA;
    // Declare a PWM and an SPI sensor. Only one will be used.
    MagneticSensorMT6701SSI *sensorMT6701 = 0;
    MagneticSensorPWM *sensorPWM = 0;
    MagneticSensorSPI *sensorSPI = 0;

    // Position variables
    float zeroAngle = 0.00;
    float xPosition = 0.00;
    bool bootmode = true;
    unsigned long startTime = 0;
    float motorVoltage = 0.00;

    // Stall detection
    float m_stallAngle = 0.00;
    unsigned long m_stallStartMs = 0;
    bool m_stalled = false;
    bool m_stallPinsKilled = false;

    // IGNORE!
    unsigned long previousMillis = 0; // variable to store the time of the last report
    const long interval = 10;         // interval at which to send reports (in ms)
    int counter = 0;

    // Derived constants
    // Encoder integrity: CRC-checked reads and handler-owned multi-turn tracking.
    MT6701SSIChecked *m_mt6701 = 0;
    MotorDriverFault m_driverFault; // SSR1PCB V2.0 only; no-op elsewhere
    EncoderTracker m_tracker;
    uint32_t m_lastHealthMs = 0;
    uint32_t m_healthBadFrames = 0;
    uint32_t m_healthGaps = 0;
    uint32_t m_healthReconciled = 0;

    Sensor *activeSensor()
    {
        if (sensorMT6701)
            return sensorMT6701;
        if (sensorPWM)
            return sensorPWM;
        return sensorSPI;
    }

    // Mechanical angle in [0, 2pi) in the direction the motor drives.
    //
    // SimpleFOC rotates the rotor so that sensor_direction * rawAngle increases
    // for positive voltage, and normalizes its own shaft_angle the same way. This
    // handler tracks the sensor itself (EncoderTracker) instead of using
    // shaft_angle, so it must apply the same normalization: the position loop is
    // only negative feedback if the tracked angle grows with positive voltage.
    // On a unit whose encoder reads the other way (initFOC reports
    // "sensor_direction==CCW") the raw angle shrinks as the carriage rises, the
    // error grows with motion, and the carriage runs to the top stop until the
    // stall detector disables the motor. Mirroring the angle here fixes that
    // without touching the connector. UNKNOWN is treated as CW.
    float driveMechanicalAngle(Sensor *sensor)
    {
        float a = sensor->getMechanicalAngle();
        if (motorA->sensor_direction == Direction::CCW)
        {
            a = (float)TWO_PI - a;
            if (a >= (float)TWO_PI)
                a -= (float)TWO_PI;
        }
        return a;
    }

    // Periodic one-line summary so a walking zero can be attributed: bad
    // encoder frames, stalled loop iterations and turn reconciliations.
    void reportEncoderHealth(uint32_t nowMs)
    {
        if (nowMs - m_lastHealthMs < ENCODER_HEALTH_PERIOD_MS)
            return;
        m_lastHealthMs = nowMs;
        const uint32_t bad = m_mt6701 ? m_mt6701->badFrames() : 0;
        const uint32_t reads = m_mt6701 ? m_mt6701->reads() : 0;
        const uint32_t statusFrames = m_mt6701 ? m_mt6701->statusFrames() : 0;
        const bool changed = bad != m_healthBadFrames || m_tracker.gapEvents() != m_healthGaps ||
                             m_tracker.reconciled() != m_healthReconciled;
        m_healthBadFrames = bad;
        m_healthGaps = m_tracker.gapEvents();
        m_healthReconciled = m_tracker.reconciled();
        if (!changed)
            return;
        LogHandler::info(Tags::Motor,
                         "Encoder health: %lu bad frames / %lu reads, %lu status flags, %lu loop gaps (max %lu ms), %lu turn reconciliations",
                         (unsigned long)bad, (unsigned long)reads, (unsigned long)statusFrames,
                         (unsigned long)m_tracker.gapEvents(), (unsigned long)(m_tracker.maxGapUs() / 1000), (unsigned long)m_tracker.reconciled());
    }

    float ANG_TO_POS;           // Number to convert a motor angle to a 0-10000 axis position
    float TOP_START_OFFSET;     // Angle turned by pulley for a full stroke
    float ENDSTOP_START_OFFSET; // Offset angle from bottom endstop on startup (rad)
};
