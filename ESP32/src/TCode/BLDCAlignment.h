#pragma once

#include <Arduino.h>
#include <SimpleFOC.h>
#include "logging/LogHandler.h"
#include "logging/TagHandler.h"

/*
 * Sensor direction / pole-pair detection that works with the carriage at
 * either end stop.
 *
 * This is SimpleFOC's own alignSensor() direction check, run up to twice:
 *
 *   attempt 1: field one electrical revolution forward, then back
 *   attempt 2: field one electrical revolution back, then forward
 *
 * Each attempt reads the angle after the first leg (mid) and after the second
 * (end) and needs them to differ by MIN_ANGLE_DETECT_MOVEMENT, exactly like
 * SimpleFOC. With the carriage against a stop one order fails, because the
 * first leg cannot move it, and the other order succeeds. Both attempts and
 * initFOC's zero-angle hold run at BLDC_ALIGN_VOLTAGE.
 *
 * On success motor->sensor_direction is set, so initFOC() skips its own
 * direction sweep and only measures the zero electrical angle. Before that,
 * the rotor is moved one electrical revolution in a direction the sweep showed
 * to be free, so the measurement is never taken against an end stop. Every
 * move ends with the field at 3pi/2, where that measurement holds it.
 */

#define BLDC_ALIGN_STEPS_PER_REV 500 // same as SimpleFOC
// Alignment voltage. SimpleFOC's 3 V default cannot drag the SSR1 carriage
// reliably; clamped below to the motor and driver voltage limits.
#define BLDC_ALIGN_VOLTAGE 12.0f
#define BLDC_ALIGN_STEP_MS 2
#define BLDC_ALIGN_SETTLE_MS 300
#define BLDC_ALIGN_FREE_FRACTION 0.7f // of one electrical rev: the first leg moved freely

class BLDCAlignment
{
public:
    static bool alignFromAnyPosition(BLDCMotor *motor, Sensor *sensor, Print &status)
    {
        float v = BLDC_ALIGN_VOLTAGE;
        if (v > motor->voltage_limit)
            v = motor->voltage_limit;
        if (motor->driver && v > motor->driver->voltage_limit)
            v = motor->driver->voltage_limit;
        if (v < BLDC_ALIGN_VOLTAGE)
            LogHandler::warning(Tags::Motor, "Align: voltage clamped to %.2f V by the voltage limit", v);
        // initFOC's zero electrical angle hold uses the same voltage.
        motor->voltage_sensor_align = v;
        // Attempt 1: forward then back (SimpleFOC's order).
        if (attempt(motor, sensor, v, 1.0f, status))
            return true;
        // Attempt 2: back then forward.
        if (attempt(motor, sensor, v, -1.0f, status))
            return true;

        motor->setPhaseVoltage(0, 0, 0);
        LogHandler::error(Tags::Motor, "Align: failed to notice movement in either sweep order at %.2f V", v);
        status.printf("Align failed: no movement in either sweep order\n");
        return false;
    }

private:
    // firstLeg = +1: forward then back. firstLeg = -1: back then forward.
    static bool attempt(BLDCMotor *motor, Sensor *sensor, float v, float firstLeg, Print &status)
    {
        const char *order = firstLeg > 0 ? "forward then back" : "back then forward";
        LogHandler::info(Tags::Motor, "Align: sweeping %s at %.2f V", order, v);

        // Let the rotor settle on the start field before measuring, so the
        // first leg's movement says whether that direction is free.
        motor->setPhaseVoltage(v, 0, _3PI_2);
        delay(BLDC_ALIGN_SETTLE_MS);
        sensor->update();
        const float start = sensor->getAngle();

        const float far = _3PI_2 + firstLeg * _2PI;
        sweep(motor, sensor, v, _3PI_2, far);
        sensor->update();
        const float mid = sensor->getAngle();
        sweep(motor, sensor, v, far, _3PI_2);
        sensor->update();
        const float end = sensor->getAngle();
        delay(200);

        const float moved = fabsf(mid - end);
        if (moved < MIN_ANGLE_DETECT_MOVEMENT)
        {
            LogHandler::warning(Tags::Motor, "Align: %s - failed to notice movement (%.3f rad)", order, moved);
            status.printf("Align: %s - failed to notice movement\n", order);
            return false;
        }

        // The second leg turns the field by -firstLeg * 2pi. The sensor moving the
        // same way as the field is CW (SimpleFOC's convention).
        const float secondLegField = -firstLeg;
        const Direction dir = ((end - mid) * secondLegField > 0) ? Direction::CW : Direction::CCW;
        motor->sensor_direction = dir;
        LogHandler::info(Tags::Motor, "Align: %s - sensor_direction==%s (moved %.3f rad)", order,
                         dir == Direction::CW ? "CW" : "CCW", moved);
        status.printf("Align: sensor_direction==%s (%s)\n", dir == Direction::CW ? "CW" : "CCW", order);

        // Pole pair check, same tolerance as SimpleFOC (warning only).
        const int pp = motor->pole_pairs;
        if (fabsf(moved * pp - _2PI) > 0.5f)
        {
            LogHandler::warning(Tags::Motor, "Align: PP check fail - estimated pp %.2f, configured %d", _2PI / moved, pp);
            status.printf("Align: PP check fail - estimated pp %.2f\n", _2PI / moved);
        }
        else
        {
            LogHandler::info(Tags::Motor, "Align: PP check OK");
        }

        // Move off the stop before initFOC() measures the zero electrical angle.
        // That measurement holds the field at 3pi/2 and assumes the rotor got
        // there; against an end stop it may not, and the angle comes out wrong
        // (seen as a zero electrical angle that changes from one calibration to
        // the next, weak torque and stalls). The sweep ended back at the start.
        // If the first leg moved a full electrical revolution, that direction
        // is known to be free for at least one revolution: park one revolution
        // that way. Otherwise the first leg was blocked, so park the other way.
        const float expected = _2PI / (pp > 0 ? pp : 1);
        const float firstLegMoved = fabsf(mid - start);
        const float parkDir = (firstLegMoved >= BLDC_ALIGN_FREE_FRACTION * expected) ? firstLeg : -firstLeg;
        sweep(motor, sensor, v, _3PI_2, _3PI_2 + parkDir * _2PI); // ends with the field at 3pi/2 again
        delay(BLDC_ALIGN_SETTLE_MS);
        sensor->update();
        const float parked = sensor->getAngle();
        LogHandler::info(Tags::Motor, "Align: first leg moved %.3f rad; parked %s by %.3f rad before the zero angle measurement",
                         firstLegMoved, parkDir > 0 ? "forward" : "backward", parked - end);
        if (fabsf(parked - end) < 0.5f * expected)
            LogHandler::warning(Tags::Motor, "Align: park move was blocked; the zero electrical angle may be inaccurate");
        return true;
    }

    static void sweep(BLDCMotor *motor, Sensor *sensor, float v, float fromEl, float toEl)
    {
        for (int i = 1; i <= BLDC_ALIGN_STEPS_PER_REV; i++)
        {
            motor->setPhaseVoltage(v, 0, fromEl + (toEl - fromEl) * i / BLDC_ALIGN_STEPS_PER_REV);
            sensor->update();
            delay(BLDC_ALIGN_STEP_MS);
        }
    }
};
