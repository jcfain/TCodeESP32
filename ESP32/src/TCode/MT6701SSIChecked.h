#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <encoders/mt6701/MagneticSensorMT6701SSI.h>

/*
 * MT6701 over SSI with every frame validated.
 *
 * SimpleFOC's driver clocks 16 bits and keeps 14 of them. The 4 status bits
 * and the 6-bit CRC the sensor sends after the angle are never looked at, so
 * a corrupted frame (noise on DATA or CLK, a chip-select glitch, a read that
 * lands inside the sensor's own update) turns into a real angle jump for one
 * control cycle. Isolated jumps mostly cancel in SimpleFOC's turn counter,
 * but two in a row, or one on the 0/2pi seam, leave the position a whole
 * turn out.
 *
 * This subclass clocks the full frame and checks the CRC. A bad frame is
 * rejected by returning a negative angle, which Sensor::update() treats as
 * "no new sample", so the previous good angle is kept. Counters expose how
 * often that happens; a healthy bus shows zero bad frames for hours.
 *
 * Frame, MSB first: 1 leading bit, 14-bit angle, 4 status bits, 6-bit CRC.
 * Status bits are all zero when healthy (magnetic field normal, push button
 * idle, tracking OK); any non-zero status is counted but the angle is still
 * used, because the datasheet's bit assignment within the nibble has not
 * been verified on hardware.
 */
class MT6701SSIChecked : public MagneticSensorMT6701SSI
{
public:
    explicit MT6701SSIChecked(int nCS) : MagneticSensorMT6701SSI(nCS) {}

    float getSensorAngle() override
    {
        spi->beginTransaction(settings);
        if (nCS >= 0)
            digitalWrite(nCS, LOW);
        const uint32_t frame = ((uint32_t)spi->transfer16(0x0000) << 16) | spi->transfer16(0x0000);
        if (nCS >= 0)
            digitalWrite(nCS, HIGH);
        spi->endTransaction();

        m_reads++;
        const uint32_t data18 = (frame >> 13) & 0x3FFFF; // angle<<4 | status
        const uint8_t crc = (frame >> 7) & 0x3F;
        // All-zero passes a CRC of zero, so treat a dead data line as bad too.
        if (frame == 0x00000000 || frame == 0xFFFFFFFF || crc6(data18) != crc)
        {
            m_badFrames++;
            m_lastReadOk = false;
            return -1.0f;
        }
        m_lastStatus = (uint8_t)(data18 & 0x0F);
        if (m_lastStatus)
            m_statusFrames++;
        m_lastReadOk = true;
        return (float)(data18 >> 4) * (_2PI / MT6701_CPR);
    }

    /** True when the most recent read produced a valid frame. */
    bool lastReadOk() const { return m_lastReadOk; }
    uint8_t lastStatus() const { return m_lastStatus; }
    uint32_t reads() const { return m_reads; }
    uint32_t badFrames() const { return m_badFrames; }
    uint32_t statusFrames() const { return m_statusFrames; }

    /** CRC-6, polynomial x^6 + x + 1, init 0, over the 18 data bits MSB first. */
    static uint8_t crc6(uint32_t data18)
    {
        uint8_t crc = 0;
        for (int i = 17; i >= 0; i--)
        {
            const uint8_t bit = (data18 >> i) & 1;
            const uint8_t msb = (crc >> 5) & 1;
            crc = (crc << 1) & 0x3F;
            if (bit ^ msb)
                crc ^= 0x03;
        }
        return crc;
    }

private:
    bool m_lastReadOk = false;
    uint8_t m_lastStatus = 0;
    uint32_t m_reads = 0;
    uint32_t m_badFrames = 0;
    uint32_t m_statusFrames = 0;
};
