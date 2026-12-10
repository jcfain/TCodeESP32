#pragma once

#include <Arduino.h>
#include <math.h>

/*
 * Multi-turn tracking for a single-turn absolute encoder, owned by the motor
 * handler instead of SimpleFOC.
 *
 * SimpleFOC counts a full rotation only when two consecutive samples differ
 * by more than 0.8 of a turn. Any motion between 0.2 and 0.8 of a turn across
 * the 0/2pi seam is therefore read as motion the other way, and from then on
 * the position is off by a whole turn: one pulley circumference, 60 mm on the
 * SSR1. At the ~1 kHz control rate that takes about 200 turns/s, which the
 * mechanics cannot do, until the motor task is frozen. A LittleFS save erases
 * flash with the instruction cache disabled and stops every task for 50-300
 * ms; at vibration speeds the shaft turns several times in that window.
 *
 * This tracker:
 *  - unwraps on the nearest half turn, so it tolerates 0.5 turn per sample;
 *  - after a long gap, picks the turn count closest to where the carriage
 *    was being commanded (it cannot have strayed half a turn, 30 mm, from
 *    its target while the loop was frozen), or dead-reckons from velocity
 *    when no command is available;
 *  - keeps gap and reconciliation statistics so the log shows whether the
 *    loop is being stalled at all, and by how much.
 */

#define ENC_GAP_WARN_US 5000        // loop gaps longer than this are counted
#define ENC_GAP_RECONCILE_US 20000  // ... and longer than this are reconciled
#define ENC_GAP_PREDICT_MAX_S 0.25f // velocity dead-reckoning horizon
#define ENC_VEL_FILTER 0.85f

class EncoderTracker
{
public:
    void reset(float mechanicalAngle, uint32_t nowUs)
    {
        m_rawPrev = mechanicalAngle;
        m_angle = mechanicalAngle;
        m_velocity = 0.0f;
        m_lastUs = nowUs;
    }

    /**
     * @param mechanicalAngle  sensor angle in [0, 2pi)
     * @param fresh            false when the sensor rejected this sample and
     *                         is repeating the previous one
     * @param nowUs            micros()
     * @param hintAngle        where the shaft should be (unwrapped rad) if the
     *                         carriage is at its commanded position
     * @param hintValid        false before homing, when the hint means nothing
     * @return unwrapped shaft angle (rad)
     */
    float update(float mechanicalAngle, bool fresh, uint32_t nowUs, float hintAngle, bool hintValid)
    {
        if (!fresh)
            return m_angle; // keep the timestamp too, so the gap is measured

        const uint32_t dtUs = nowUs - m_lastUs;
        m_lastUs = nowUs;

        float delta = mechanicalAngle - m_rawPrev;
        m_rawPrev = mechanicalAngle;
        if (delta > (float)PI)
            delta -= (float)TWO_PI;
        else if (delta < -(float)PI)
            delta += (float)TWO_PI;
        float candidate = m_angle + delta;

        if (dtUs > ENC_GAP_WARN_US)
        {
            m_gapEvents++;
            if (dtUs > m_maxGapUs)
                m_maxGapUs = dtUs;
        }
        if (dtUs > ENC_GAP_RECONCILE_US)
        {
            float expected;
            if (hintValid)
            {
                expected = hintAngle;
            }
            else
            {
                float dt = dtUs * 1e-6f;
                if (dt > ENC_GAP_PREDICT_MAX_S)
                    dt = ENC_GAP_PREDICT_MAX_S;
                expected = m_angle + m_velocity * dt;
            }
            const float turns = roundf((expected - candidate) / (float)TWO_PI);
            if (turns != 0.0f)
            {
                candidate += turns * (float)TWO_PI;
                m_reconciled++;
            }
            m_report.pending = true;
            m_report.gapUs = dtUs;
            m_report.movedTurns = (candidate - m_angle) / (float)TWO_PI;
            m_report.turnsAdjusted = (int32_t)turns;
            m_report.usedHint = hintValid;
        }

        if (dtUs > 0)
        {
            const float v = (candidate - m_angle) / (dtUs * 1e-6f);
            m_velocity = ENC_VEL_FILTER * m_velocity + (1.0f - ENC_VEL_FILTER) * v;
        }
        m_angle = candidate;
        return m_angle;
    }

    struct GapReport
    {
        bool pending = false;
        uint32_t gapUs = 0;
        float movedTurns = 0.0f;
        int32_t turnsAdjusted = 0;
        bool usedHint = false;
    };

    /** Details of the last reconciled gap; reading clears the pending flag. */
    bool takeGapReport(GapReport &out)
    {
        if (!m_report.pending)
            return false;
        out = m_report;
        m_report.pending = false;
        return true;
    }

    float angle() const { return m_angle; }
    float velocity() const { return m_velocity; }
    uint32_t gapEvents() const { return m_gapEvents; }
    uint32_t maxGapUs() const { return m_maxGapUs; }
    uint32_t reconciled() const { return m_reconciled; }

private:
    float m_rawPrev = 0.0f;
    float m_angle = 0.0f;
    float m_velocity = 0.0f;
    uint32_t m_lastUs = 0;
    uint32_t m_gapEvents = 0;
    uint32_t m_maxGapUs = 0;
    uint32_t m_reconciled = 0;
    GapReport m_report;
};
