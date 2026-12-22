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

#include <Arduino.h>
#include "logging/LogHandler.h"

/// Shared TCode arrival / stall diagnostics, reused by the WebSocket and UDP
/// transports (this logic was previously duplicated between WebSocketBase.h
/// and UdpHandler.h).
///
/// Owns the inter-frame timing state and provides:
///   - onFrame():      record an arrival, parse the frame's I<interval> action
///                     period, and warn (WARNING) when the gap since the last
///                     frame exceeds 3x that period (sender stall / dropout).
///   - checkSilence(): a watchdog that samples heap while TCode frames go
///                     unexpectedly silent, so a heap crisis that caused the
///                     stall is caught in the act (the gap warning alone only
///                     fires at recovery, by which point transient allocations
///                     may already be freed).
///
/// Log levels: the chatty per-frame arrival detail is VERBOSE (opt-in) so a
/// normal INFO/DEBUG run does not pay a blocking Serial.printf per frame in
/// the AsyncTCP/UDP task - at ~15-20 frames/sec that starves the main loop
/// (same LogHandler mutex), overflows the shallow TCode queue and drops
/// frames. The stall and silence warnings stay at WARNING so they survive at
/// any reasonable log level.
///
/// All logs are emitted under the transport's own tag (passed at construction)
/// so they can be filtered per-transport.
class TCodeArrivalMonitor {
public:
    /// \param tag           LogHandler tag to emit under (the parent transport's
    ///                      tag, so the lines filter with it).
    /// \param transportName Short label embedded in the messages ("ws"/"udp").
    TCodeArrivalMonitor(const char* tag, const char* transportName)
        : m_tag(tag), m_transportName(transportName) {}

    /// Record one TCode frame arrival.
    ///   msg        - the raw frame (parsed for I<interval>, echoed in the log).
    ///   queueDepth - queue depth this frame represents (current depth + 1).
    void onFrame(const char* msg, uint32_t queueDepth) {
        // Everything this monitor emits is either a warning() (stall / silence)
        // or a verbose() (per-frame detail), so below WARNING it cannot produce
        // a single line of output. Skip the whole body - including the
        // bookkeeping - rather than paying millis(), the I<interval> scan and
        // the heap reads on every frame at ~15-20 Hz.
        //
        // Threshold is WARNING, NOT VERBOSE: gating at VERBOSE would leave
        // m_lastInterval at its -1 initial value during a normal INFO/DEBUG/
        // WARNING run, and checkSilence() early-returns on m_lastInterval <= 0,
        // silently disabling the stall watchdog at exactly the levels where it
        // matters. At WARNING and above all state is maintained as before.
        if(LogHandler::getLogLevel() < LogLevel::WARNING)
            return;

        uint32_t arrival = millis();
        uint32_t gap = m_hasLastArrival ? arrival - m_lastTCodeArrival : 0;
        m_lastTCodeArrival = arrival;
        m_hasLastArrival = true;
        int interval = parseIntervalMs(msg);
        // Relative stall threshold: warn only when the gap exceeds 3x the
        // PREVIOUS frame's declared action period (and a 300ms floor).
        // Legitimate long action periods (I=1200) and user pauses (frames
        // without I reset the reference) don't fire; real sender stalls /
        // skipped beats do.
        if(m_lastInterval > 0 && gap > 300 && gap > 3 * (uint32_t)m_lastInterval)
            LogHandler::warning(m_tag, "%s tcode arrival gap: %ums vs I=%d - sender stalled or network dropout (heap=%u min=%u)",
                m_transportName, (unsigned)gap, m_lastInterval,
                (unsigned)ESP.getFreeHeap(), (unsigned)esp_get_minimum_free_heap_size());
        m_lastInterval = interval > 0 ? interval : -1;
        // Per-frame detail: VERBOSE only (see class comment on log levels).
        LogHandler::verbose(m_tag, "%s tcode arrival: gap=%ums I=%d q=%u heap=%u frame=%s",
            m_transportName, (unsigned)gap, interval,
            (unsigned)queueDepth, (unsigned)ESP.getFreeHeap(), msg);
    }

    /// Silence watchdog. Only ticks while the previous frame declared an action
    /// period (m_lastInterval > 0), so real pauses (DSTOP / setup frames reset
    /// it to -1) never trigger it. The FIRST crossing of a silence episode logs
    /// immediately - so a marginal stall (only just over the 3x threshold) can
    /// never slip between fixed samples - and later logs are throttled to 500ms
    /// to show the heap trend while the silence continues.
    ///   queueDepth  - current TCode queue depth.
    ///   clientCount - optional connected-client count; >= 0 appends "clients=N"
    ///                 to the log, < 0 (default) omits it for transports that
    ///                 have no client concept (UDP).
    void checkSilence(uint32_t queueDepth, int clientCount = -1) {
        // Mirror of the onFrame() guard: nothing here can be emitted below
        // WARNING. Also protects against a mid-session level drop, where
        // m_lastInterval / m_lastTCodeArrival would be stale from when the
        // level was higher and would produce a bogus (though unprintable) gap.
        if(LogHandler::getLogLevel() < LogLevel::WARNING)
            return;
        if(m_lastInterval <= 0) return;                 // not in active playback
        uint32_t now = millis();
        uint32_t gap = now - m_lastTCodeArrival;
        // Back within a normal inter-frame wait: clear the per-episode latch so
        // the next stall logs its first crossing immediately.
        if(gap <= 300 || gap <= 3 * (uint32_t)m_lastInterval) {
            m_silenceLogged = false;
            return;
        }
        if(m_silenceLogged && (int32_t)(now - m_lastSilenceSample) < 500) return;
        m_silenceLogged = true;
        m_lastSilenceSample = now;
        if(clientCount >= 0)
            LogHandler::warning(m_tag, "%s TCode silence: %ums since last frame (I=%d) heap=%u min=%u q=%u clients=%u",
                m_transportName, (unsigned)gap, m_lastInterval,
                (unsigned)ESP.getFreeHeap(), (unsigned)esp_get_minimum_free_heap_size(),
                (unsigned)queueDepth, (unsigned)clientCount);
        else
            LogHandler::warning(m_tag, "%s TCode silence: %ums since last frame (I=%d) heap=%u min=%u q=%u",
                m_transportName, (unsigned)gap, m_lastInterval,
                (unsigned)ESP.getFreeHeap(), (unsigned)esp_get_minimum_free_heap_size(),
                (unsigned)queueDepth);
    }

    /// Parse the I<interval> parameter (ms until the next command) from a
    /// TCode frame, e.g. "L05986I923G0 " -> 923. Returns -1 if absent.
    static int parseIntervalMs(const char* msg) {
        const char* p = msg;
        while(*p) {
            if(*p == 'I') {
                long val = 0;
                bool any = false;
                p++;
                while(*p >= '0' && *p <= '9') {
                    // Cap the accumulator: a malformed / truncated frame
                    // (e.g. "I99999999999") would otherwise overflow int,
                    // which is UB, and would also poison the 3x stall
                    // threshold in onFrame()/checkSilence(). 60s is far
                    // beyond any real action period.
                    val = val * 10 + (*p - '0');
                    if(val > 60000) {
                        val = 60000;
                        break;
                    }
                    p++;
                    any = true;
                }
                if(any)
                    return (int)val;
            }
            p++;
        }
        return -1;
    }

private:
    const char* m_tag;            // LogHandler tag (parent transport's tag)
    const char* m_transportName;  // short label embedded in messages
    uint32_t m_lastTCodeArrival = 0;
    bool m_hasLastArrival = false;
    /// I<interval> of the previous frame, -1 when absent (resets the
    /// relative stall reference on DSTOP/setup frames).
    int m_lastInterval = -1;
    /// Last time the silence watchdog sampled heap during a gap.
    uint32_t m_lastSilenceSample = 0;
    /// Latch: true once the current silence episode has logged, so the first
    /// threshold crossing is caught immediately and later logs are throttled.
    bool m_silenceLogged = false;
};