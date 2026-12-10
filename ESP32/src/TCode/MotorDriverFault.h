#pragma once

#include <Arduino.h>
#include "logging/LogHandler.h"
#include "logging/TagHandler.h"

/*
 * Fault handling for a DRV8313-compatible 3-phase driver (the MS8313 on the
 * SSR1PCB V2.0) whose nRESET / nSLEEP / nFAULT pins reach the ESP.
 *
 * An overcurrent shutdown latches: the outputs stay off and nFAULT stays low
 * until nRESET is pulsed or the motor supply is cycled. An ESP soft reset does
 * neither, so without reset() a single trip leaves the motor dead through every
 * later soft reset (calibration then sees no movement). Overtemperature and
 * undervoltage also pull nFAULT low but recover on their own.
 *
 * Boards without these pins never call begin(); every method is then a no-op.
 */
class MotorDriverFault
{
public:
    void begin(int8_t nReset, int8_t nSleep, int8_t nFault)
    {
        m_nReset = nReset;
        m_nSleep = nSleep;
        m_nFault = nFault;
        if (m_nFault >= 0)
            pinMode(m_nFault, INPUT_PULLUP); // open drain, 10k pull-up on the board as well
        if (m_nSleep >= 0)
        {
            pinMode(m_nSleep, OUTPUT);
            digitalWrite(m_nSleep, HIGH); // awake
        }
        if (m_nReset >= 0)
        {
            pinMode(m_nReset, OUTPUT);
            digitalWrite(m_nReset, HIGH);
        }
        LogHandler::info(Tags::Motor, "Driver control: nRESET %d, nSLEEP %d, nFAULT %d", m_nReset, m_nSleep, m_nFault);
    }

    bool present() const { return m_nFault >= 0; }
    bool faulted() const { return m_nFault >= 0 && digitalRead(m_nFault) == LOW; }
    const char *faultState() const { return !present() ? "not wired" : (faulted() ? "LOW (driver fault)" : "high (ok)"); }

    /**
     * Pulse nRESET to clear a latched fault. Briefly disables the outputs, so
     * only call it while the motor is not under control. Returns false when
     * nFAULT is still low afterwards (a persistent short, or supply problem).
     */
    bool reset(const char *why)
    {
        if (m_nReset < 0)
            return !faulted();
        if (faulted())
            LogHandler::warning(Tags::Motor, "Driver: nFAULT was low before %s (latched overcurrent, overtemperature or undervoltage); resetting the driver", why);
        digitalWrite(m_nReset, LOW);
        delay(1);
        digitalWrite(m_nReset, HIGH);
        delay(2); // wake-up time
        m_reported = faulted();
        if (m_reported)
            LogHandler::error(Tags::Motor, "Driver: nFAULT still low after reset (%s). Check the motor wiring for a short and the motor supply.", why);
        else
            LogHandler::info(Tags::Motor, "Driver: reset (%s), nFAULT high", why);
        return !m_reported;
    }

    /** Call every control cycle; logs each fault edge once. Returns true while faulted. */
    bool poll()
    {
        if (m_nFault < 0)
            return false;
        const bool f = faulted();
        if (f && !m_reported)
        {
            m_reported = true;
            LogHandler::error(Tags::Motor, "Driver fault: nFAULT went low. Overcurrent latches until Recalibrate, Re-home or a power cycle; overtemperature recovers by itself.");
            LogHandler::postStatus("motorStatus", "Driver fault: nFAULT low");
        }
        else if (!f && m_reported)
        {
            m_reported = false;
            LogHandler::info(Tags::Motor, "Driver fault cleared (nFAULT high)");
        }
        return f;
    }

private:
    int8_t m_nReset = -1;
    int8_t m_nSleep = -1;
    int8_t m_nFault = -1;
    bool m_reported = false;
};
