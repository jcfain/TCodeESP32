/* MIT License

Copyright (c) 2026 Jason C. Fain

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

#include <esp32-hal-ledc.h>
#include <Arduino.h>
#ifdef ESP_ARDUINO3
#include <esp32-hal-periman.h>
#include <driver/ledc.h>
#include "soc/ledc_reg.h"
#include "soc/ledc_struct.h"
#endif
#include "Global.h"
#include "SettingsHandler.h"
#include "TagHandler.h"
#include "TCodeBase.h"

class MotorHandler {
public:
    virtual bool setup() = 0;
    virtual void read(byte inByte) = 0;
    // virtual void read(const String &input) = 0;
    virtual void read(const char* input, size_t len) = 0;
    virtual void execute() = 0;
protected:
    int servoResolution = MAX_PWM_RESOLUTION;
    #ifdef ESP_ARDUINO3
    // void attachPin(const char* name, uint8_t pin, uint32_t freq, int8_t res = -1) {
    void attachPin(const char* name, uint8_t pin, uint32_t freq, int8_t channel = -1, uint8_t res = 0) {
        uint8_t resolution = res > 0 ? res : servoResolution;
        bool success = false;
        if(channel > -1) 
        {
            LogHandler::debug(TagHandler::MotorHandler, "Connecting %s servo to pin: %d @ freq: %d channel: %d resolution: %d", name, pin, freq, channel, resolution);
            success = ledcAttachChannel(pin, freq, resolution, channel);
        } 
        else
        {
            LogHandler::debug(TagHandler::MotorHandler, "Connecting %s servo to pin: %d @ freq: %d resolution: %d", name, pin, freq, resolution);
            success = ledcAttach(pin, freq, resolution);
        }
        if(!success) {
            LogHandler::error(TagHandler::MotorHandler, "Error attaching %s pin", name);
        }
    }
    #else
    void attachPin(const char* name, uint8_t pin, uint32_t freq, int8_t channel, int8_t res = -1) {
        uint8_t resolution = res > -1 ? res : servoResolution;
        LogHandler::debug(TagHandler::MotorHandler, "Connecting %s servo to pin: %d @ freq: %d on channel: %d", name, pin, freq, channel);
        ledcSetup(channel,freq,resolution);
        ledcAttachPin(pin,channel);
    }
    #endif
    
    #ifdef ESP_ARDUINO3
#if defined(CONFIG_IDF_TARGET_ESP32)
    /**
     * (Classic ESP32 only) Latch a new duty with direct LEDC register writes.
     * Never blocks the caller.
     *
     * Why this exists: the prebuilt libs shipped with platform 55.03.313
     * (IDF release/v5.5, built Nov 2026) made every LEDC duty write block on
     * classic ESP32:
     *  - ledc_set_duty() -> _ledc_fade_hw_acquire() now spins (vTaskDelay)
     *    until duty_start self-clears: up to one full PWM period (20 ms at
     *    50 Hz) per call.
     *  - ledc_update_duty() -> ledc_ll_set_duty_start() busy-waits on the
     *    same bit inside the LEDC spinlock.
     * Writing several servos per control-loop tick therefore stalls the loop
     * for tens of ms and the servos move roughly. Platform 55.03.32 (IDF
     * v5.5.1 libs) has neither wait - ledc_set_duty() was a plain register
     * write - which is why a direct duty_start write worked there.
     *
     * This restores that 55.03.32 behavior: write the duty register, then set
     * duty_start; the hardware applies it at the next PWM period boundary and
     * self-clears the bit. To stay clear of the ESP32 hardware issue Espressif
     * guards against in newer IDF (IDFGH-18343: reconfiguring a channel while
     * a previous duty update is still pending can corrupt the in-flight
     * operation), a write is skipped while duty_start is still set. Every
     * caller rewrites its PWM every control-loop tick, so the next tick (a
     * few ms later) applies it - a servo only needs one latch per PWM period,
     * so nothing is lost.
     *
     * @return true if the duty was latched, false if deferred (update pending)
     */
    static bool writePwmDutyFast(uint8_t group, uint8_t channel, uint32_t duty) {
        ledc_dev_t *hw = (ledc_dev_t *)DR_REG_LEDC_BASE;
        if(hw->channel_group[group].channel[channel].conf1.duty_start) {
            return false; // previous duty update still pending; retry next tick
        }
        // Duty register: integer part in bits [24:4] (same as ledc_ll_set_duty_int_part)
        hw->channel_group[group].channel[channel].duty.duty = duty << 4;
        // conf1 as a single 32-bit store (atomic, no read-modify-write race):
        // plain (non-fade) update params - duty_cycle=1, duty_num=1, duty_inc=1 -
        // plus duty_start=1, exactly what ledc_set_duty() + ledc_update_duty()
        // programmed before 55.03.313.
        hw->channel_group[group].channel[channel].conf1.val =
            (1U << 10)    // duty_cycle = 1
            | (1U << 20)  // duty_num = 1
            | (1U << 30)  // duty_inc = 1
            | (1U << 31); // duty_start = 1
        return true;
    }
#endif

    /**
     * Drop-in replacement for the Arduino HAL ledcWrite(pin, duty) that never
     * blocks on the timer's update event.
     *
     * On the classic ESP32 it latches the duty via direct register writes (see
     * writePwmDutyFast()), avoiding the blocking waits the LEDC driver gained
     * in platform 55.03.313 (IDF libs built Nov 2026) that stall slow servo
     * timers. On all other targets the driver has no such waits, so the
     * standard HAL calls are used unchanged.
     * Blocking waits introduced by https://github.com/espressif/esp-idf/pull/19077
     * https://github.com/madhephaestus/ESP32Servo/issues/113 
     * https://github.com/espressif/esp-idf/commit/723a926b26760832241e19896a582b9043ffecd9
     *
     * Use this for all per-loop PWM writes (servos on 50-330 Hz timers, vibe
     * motors on 8 kHz timers) so a slow timer can never stall the control loop.
     */
    void ledcWriteNoSpinLock(uint8_t pin, uint32_t duty) {
        ledc_channel_handle_t *bus = (ledc_channel_handle_t *)perimanGetPinBus(pin, ESP32_BUS_TYPE_LEDC);
        if(bus == NULL) {
            LogHandler::error(TagHandler::MotorHandler, "Error writing PWM duty: pin %u has no LEDC bus", pin);
            return;
        }
        uint8_t group = bus->channel / SOC_LEDC_CHANNEL_NUM;
        uint8_t channel = bus->channel % SOC_LEDC_CHANNEL_NUM;
        // Same full-on fixup as the HAL ledcWrite()
        uint32_t max_duty = (1 << bus->channel_resolution) - 1;
        if((duty == max_duty) && (max_duty != 1)) {
            duty = max_duty + 1;
        }
#if defined(CONFIG_IDF_TARGET_ESP32)
        // Direct register latch - never blocks (see writePwmDutyFast())
        writePwmDutyFast(group, channel, duty);
#else
        if(ledc_set_duty((ledc_mode_t)group, (ledc_channel_t)channel, duty) != ESP_OK) {
            LogHandler::error(TagHandler::MotorHandler, "Error writing PWM duty: ledc_set_duty failed on pin %u", pin);
            return;
        }
        ledc_update_duty((ledc_mode_t)group, (ledc_channel_t)channel);
#endif
    }
    #endif
    
    /**
     * This method gets the period of the frequency 1/f
     * and converts the units to microseconds * 1000000
     */
    int frequencyToMicroseconds(int freq) {
        if(freq <= 0)
            return 0;
        return 1000000/freq;
    }
};