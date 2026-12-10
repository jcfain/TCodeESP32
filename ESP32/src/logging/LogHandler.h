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
#include <atomic>
#include <mutex>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>
#include <string>
#include "logging/TagHandler.h"
#include "enum.h"

#define LOG_LEVEL_HELP "Sets system log level.\nValid values are: NONE=0, ERROR=1, WARNING=2, INFO=3, DEBUG=4, VERBOSE=5"

using LOG_FUNCTION_PTR_T = void (*)(const char *input, size_t length,
    LogLevel level);
// Persists one motor status line (name, line), or clears them all (line == nullptr).
using STATUS_SINK_T = void (*)(const char *name, const char *line);

/*
 * Output is decoupled from the caller. Once startDrainTask() has run, log
 * calls only format the message and copy it into a FreeRTOS ring buffer
 * without waiting; a low-priority task pinned to another core prints it to
 * Serial and hands it to the web UI callback. This matters on the ESP32-S3's
 * native USB serial (HWCDC), where Serial.print waits up to 100 ms whenever
 * the host is not draining the port: logged from the motor task, that froze
 * the control loop for 100 ms per line. When the ring is full the message is
 * dropped and counted; the drain task reports the count.
 *
 * Before startDrainTask() (early boot) output is written synchronously.
 *
 * The same queue carries motor status lines for the web UI (postStatus),
 * so their filesystem writes also happen on the drain task.
 */
class LogHandler
{
public:
    static const int internal_buffer_length = 1024;
    static const size_t ring_buffer_bytes = 12 * 1024;

    /**
     * Start the output task. Call once, early in setup(), right after
     * Serial.begin(). core: the core that does not run motor control.
     */
    static bool startDrainTask(BaseType_t core, UBaseType_t priority = 2)
    {
        LogHandler &log = getInstance();
        if (log.m_ring)
            return true;
        RingbufHandle_t ring = xRingbufferCreate(ring_buffer_bytes, RINGBUF_TYPE_NOSPLIT);
        if (!ring)
            return false;
        log.m_ring = ring;
        // 8 KB: the status sink runs ArduinoJson and a LittleFS write here.
        if (xTaskCreatePinnedToCore(drainTask, "logDrain", 8192, nullptr, priority, &log.m_drainTask, core) != pdPASS)
        {
            log.m_ring = nullptr;
            vRingbufferDelete(ring);
            return false;
        }
        return true;
    }

    /** Where postStatus()/clearStatus() lines end up (the debug info file). */
    static void setStatusSink(STATUS_SINK_T sink) { getInstance().m_statusSink = sink; }

    /**
     * Queue one motor status line for the web UI. Persisted by the drain
     * task, never by the caller. name must have static storage duration.
     */
    static void postStatus(const char *name, const char *line)
    {
        emit(ItemKind::Status, LogLevel::NONE, name, nullptr, line, strlen(line));
    }

    /** Queue clearing all motor status lines (ordered with postStatus). */
    static void clearStatus()
    {
        emit(ItemKind::StatusClear, LogLevel::NONE, nullptr, nullptr, "", 0);
    }

    /** Messages dropped because the ring buffer was full, since boot. */
    static uint32_t droppedTotal() { return getInstance().m_droppedTotal.load(); }

    static void setLogLevel(LogLevel logLevel)
    {
        if (logLevel != getInstance().m_currentLogLevel)
        {
            Serial.printf("Log level changed to: %d\n", (uint8_t)logLevel);
            getInstance().m_currentLogLevel = logLevel;
        }
    }

    static void setFilterDuplicates(bool enabled)
    {
        getInstance().m_filterDuplicates = enabled;
    }

    static LogLevel getLogLevel() { return getInstance().m_currentLogLevel; }

    // --- Bitmask-based include/exclude API ---
    static void addInclude(Tags::tag_t tag)
    {
        Tags::set_tags(getInstance().m_includedTags, tag);
        Serial.printf("LogHandler: add include: %s\n", Tags::TAG_STRINGS[tag]);
    }

    static void addIncludes(uint32_t tag_masks)
    {
        getInstance().m_includedTags |= tag_masks;
    }

    static void removeInclude(Tags::tag_t tag)
    {
        Tags::unset_tags(getInstance().m_includedTags, tag);
        Serial.printf("LogHandler: remove include: %s\n", Tags::TAG_STRINGS[tag]);
    }

    static void removeIncludes(uint32_t tag_masks)
    {
        getInstance().m_includedTags &= ~tag_masks;
    }

    static void setIncludes(uint32_t tag_masks)
    {
        getInstance().m_includedTags = tag_masks;
    }

    static uint32_t getIncludes()
    {
        return getInstance().m_includedTags;
    }

    static void clearIncludes() { getInstance().m_includedTags = 0; }

    static void addExclude(Tags::tag_t tag)
    {
        Tags::set_tags(getInstance().m_excludedTags, tag);
        Serial.printf("LogHandler: add exclude: %s\n", Tags::TAG_STRINGS[tag]);
    }

    static void addExcludes(uint32_t tag_masks)
    {
        getInstance().m_excludedTags |= tag_masks;
    }

    static void removeExclude(Tags::tag_t tag)
    {
        Tags::unset_tags(getInstance().m_excludedTags, tag);
        Serial.printf("LogHandler: remove exclude: %s\n", Tags::TAG_STRINGS[tag]);
    }

    static void removeExcludes(uint32_t tag_masks)
    {
        getInstance().m_excludedTags &= ~tag_masks;
    }

    static void setExcludes(uint32_t tag_masks)
    {
        getInstance().m_excludedTags = tag_masks;
    }

    static uint32_t getExcludes()
    {
        return getInstance().m_excludedTags;
    }

    static void clearExcludes() { getInstance().m_excludedTags = 0; }

    // String conversions for serialization
    static std::string getIncludesAsString()
    {
        return Tags::as_str(getInstance().m_includedTags);
    }

    static std::string getExcludesAsString()
    {
        return Tags::as_str(getInstance().m_excludedTags);
    }

    // --- Logging methods (tag_t only) ---
    static void info(Tags::tag_t tag, const char *format, ...)
    {
        va_list vArgs;
        va_start(vArgs, format);
        vlog(LogLevel::INFO, "[INFO]", tag, format, vArgs);
        va_end(vArgs);
    }

    static void warning(Tags::tag_t tag, const char *format, ...)
    {
        va_list vArgs;
        va_start(vArgs, format);
        vlog(LogLevel::WARNING, "[WARNING]", tag, format, vArgs);
        va_end(vArgs);
    }

    static void error(Tags::tag_t tag, const char *format, ...)
    {
        va_list vArgs;
        va_start(vArgs, format);
        vlog(LogLevel::ERROR, "[ERROR]", tag, format, vArgs);
        va_end(vArgs);
    }

    static void debug(Tags::tag_t tag, const char *format, ...)
    {
        va_list vArgs;
        va_start(vArgs, format);
        vlog(LogLevel::DEBUG, "[DEBUG]", tag, format, vArgs);
        va_end(vArgs);
    }

    static void verbose(Tags::tag_t tag, const char *format, ...)
    {
        va_list vArgs;
        va_start(vArgs, format);
        vlog(LogLevel::VERBOSE, "[VERBOSE]", tag, format, vArgs);
        va_end(vArgs);
    }

    /// @brief Logs a message as-is: no level/tag prefix and not subject to the
    /// log level or tag filters. Used for command output meant for the user
    /// (serial monitor and web UI terminal).
    static void raw(const char *format, ...)
    {
        LogHandler &log = getInstance();
        char temp[internal_buffer_length] = {'\0'};
        va_list vArgs;
        va_start(vArgs, format);
        int len = vsnprintf(temp, internal_buffer_length, format, vArgs);
        va_end(vArgs);
        if (len < 0)
            return;
        if (len >= internal_buffer_length)
            len = internal_buffer_length - 1;
        xSemaphoreTake(log.m_xMutex, portMAX_DELAY);
        emit(ItemKind::Raw, LogLevel::NONE, nullptr, nullptr, temp, (size_t)len);
        xSemaphoreGive(log.m_xMutex);
    }

    static const char *getLastError() { return getInstance().m_lastError; }

    static void setMessageCallback(LOG_FUNCTION_PTR_T f)
    {
        getInstance().m_message_callback = f == nullptr ? 0 : f;
    }

    // Returns false if the heap integrity check failed.
    static bool checkHeapIntegrity(Tags::tag_t tag, const char *event)
    {
        debug(tag, "Checking integrity for: %s", event);
        if (!heap_caps_check_integrity_all(false))
        {
            // heap_caps_check_integrity_addr(0x3ffd763c, true);
            error(tag, "heap_caps_check_integrity_all failed %s", event);
            return false;
        }
        return true;
    }
private:
    LogHandler() {}

    LogHandler(const LogHandler &) = delete;
    LogHandler &operator=(const LogHandler &) = delete;

    static LogHandler *logger_instance;
    static LogHandler &getInstance()
    {
        static LogHandler logger_instance;
        return logger_instance;
    }

    LOG_FUNCTION_PTR_T m_message_callback = 0;
    STATUS_SINK_T m_statusSink = 0;
    RingbufHandle_t m_ring = nullptr;
    TaskHandle_t m_drainTask = nullptr;
    std::atomic<uint32_t> m_dropped{0};
    std::atomic<uint32_t> m_droppedTotal{0};
    LogLevel m_currentLogLevel = LogLevel::INFO;
    SemaphoreHandle_t m_xMutex = xSemaphoreCreateMutex();
    uint32_t m_includedTags = 0; // 0 means include all
    uint32_t m_excludedTags = 0;
    char m_lastVerbose[internal_buffer_length];
    char m_lastDebug[internal_buffer_length];
    char m_lastError[internal_buffer_length];
    bool m_filterDuplicates = false;

    static void parseMessage(const char *valueFormat, const char *level,
                             const char *tag, LogLevel logLevel, va_list vArgs)
    {
        LogHandler &log = getInstance();
        if (strlen(valueFormat) > internal_buffer_length)
        {
            Serial.println("Log value too big for buffer");
            return;
        }
        char temp[internal_buffer_length] = {'\0'};
        int len = vsnprintf(temp, internal_buffer_length - 1, valueFormat, vArgs);

        if (len < 0)
        {
            Serial.println("Error printing vargs");
            return;
        }

        // Trim trailing whitespace. (The old size_t loop never ended on an
        // all-whitespace message and wrote below the buffer.)
        size_t n = strnlen(temp, internal_buffer_length);
        while (n > 0 && (temp[n - 1] == '\n' || temp[n - 1] == '\r' || temp[n - 1] == ' '))
            temp[--n] = '\0';

        if (log.m_filterDuplicates)
        {
            switch (logLevel)
            {
            case LogLevel::NONE:
            case LogLevel::INFO:
            case LogLevel::WARNING:
                break;
            case LogLevel::ERROR:
                if (strcmp(log.m_lastError, temp) == 0)
                    return;
                break;
            case LogLevel::VERBOSE:
                if (strcmp(log.m_lastVerbose, temp) == 0)
                    return;
                break;
            case LogLevel::DEBUG:
                if (strcmp(log.m_lastDebug, temp) == 0)
                    return;
                break;
            }
        }

        switch (logLevel)
        {
        case LogLevel::NONE:
        case LogLevel::INFO:
        case LogLevel::WARNING:
            break;
        case LogLevel::ERROR:
            strncpy(log.m_lastError, temp, internal_buffer_length);
            break;
        case LogLevel::VERBOSE:
            strncpy(log.m_lastVerbose, temp, internal_buffer_length);
            break;
        case LogLevel::DEBUG:
            strncpy(log.m_lastDebug, temp, internal_buffer_length);
            break;
        }

        emit(ItemKind::Log, logLevel, level, tag, temp, n);
    }

    enum class ItemKind : uint8_t
    {
        Log,         // "<level> <tag>: <text>\n" to Serial, text to the web UI
        Raw,         // text as-is to Serial, minus trailing newlines to the web UI
        Status,      // motor status line for the status sink (prefix = name)
        StatusClear, // clear the motor status lines
    };

    // Ring item: this header, then the text and its terminating NUL. The
    // prefix strings are literals or TAG_STRINGS entries, so storing the
    // pointers is safe.
    struct ItemHeader
    {
        ItemKind kind;
        LogLevel level;
        const char *prefix; // level string, or status name
        const char *tag;
    };

    // Hand one message to the output. Never blocks once the drain task runs.
    static void emit(ItemKind kind, LogLevel level, const char *prefix, const char *tag, const char *text, size_t len)
    {
        LogHandler &log = getInstance();
        if (!log.m_ring)
        {
            // Early boot: no drain task yet, write synchronously.
            char copy[internal_buffer_length];
            if (len >= sizeof(copy))
                len = sizeof(copy) - 1;
            memcpy(copy, text, len);
            copy[len] = '\0';
            output(ItemHeader{kind, level, prefix, tag}, copy, len);
            return;
        }
        void *slot = nullptr;
        const size_t size = sizeof(ItemHeader) + len + 1;
        if (xRingbufferSendAcquire(log.m_ring, &slot, size, 0) != pdTRUE || !slot)
        {
            log.m_dropped++;
            log.m_droppedTotal++;
            return;
        }
        const ItemHeader header{kind, level, prefix, tag};
        memcpy(slot, &header, sizeof(header));
        char *dst = static_cast<char *>(slot) + sizeof(header);
        memcpy(dst, text, len);
        dst[len] = '\0';
        xRingbufferSendComplete(log.m_ring, slot);
    }

    // Runs on the drain task (or synchronously before it starts). text is
    // writable and NUL-terminated.
    static void output(const ItemHeader &item, char *text, size_t len)
    {
        LogHandler &log = getInstance();
        switch (item.kind)
        {
        case ItemKind::Log:
            Serial.printf("%s %s: %s\n", item.prefix, item.tag, text);
            if (log.m_message_callback)
                log.m_message_callback(text, len, item.level);
            break;
        case ItemKind::Raw:
            Serial.print(text);
            // The web UI adds its own line breaks, so drop the trailing one.
            while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
                text[--len] = '\0';
            if (len > 0 && log.m_message_callback)
                log.m_message_callback(text, len, LogLevel::NONE);
            break;
        case ItemKind::Status:
            if (log.m_statusSink)
                log.m_statusSink(item.prefix, text);
            break;
        case ItemKind::StatusClear:
            if (log.m_statusSink)
                log.m_statusSink(nullptr, nullptr);
            break;
        }
    }

    static void drainTask(void *)
    {
        LogHandler &log = getInstance();
        for (;;)
        {
            size_t size = 0;
            char *item = static_cast<char *>(xRingbufferReceive(log.m_ring, &size, pdMS_TO_TICKS(500)));
            const uint32_t dropped = log.m_dropped.exchange(0);
            if (dropped)
            {
                char note[96];
                int n = snprintf(note, sizeof(note), "%u log message(s) dropped: log buffer full", (unsigned)dropped);
                output(ItemHeader{ItemKind::Log, LogLevel::WARNING, "[WARNING]", "Log"}, note, n > 0 ? (size_t)n : 0);
            }
            if (!item)
                continue;
            if (size >= sizeof(ItemHeader) + 1)
            {
                ItemHeader header;
                memcpy(&header, item, sizeof(header));
                char *text = item + sizeof(header);
                output(header, text, strnlen(text, size - sizeof(header)));
            }
            vRingbufferReturnItem(log.m_ring, item);
        }
    }

    static bool isLogged(Tags::tag_t tag)
    {
        LogHandler &log = getInstance();
        // If no includes set, include all; otherwise check if tag is included
        bool included = (log.m_includedTags == 0) || Tags::is_set(log.m_includedTags, tag);
        bool excluded = Tags::is_set(log.m_excludedTags, tag);
        return included && !excluded;
    }

    static void vlog(LogLevel level, const char *levelStr, Tags::tag_t tag, const char *format, va_list vArgs)
    {
        LogHandler &log = getInstance();
        if (log.m_currentLogLevel >= level)
        {
            xSemaphoreTake(log.m_xMutex, portMAX_DELAY);
            if (isLogged(tag))
            {
                const char *tagStr = (tag < Tags::LAST) ? Tags::TAG_STRINGS[tag] : "unknown";
                parseMessage(format, levelStr, tagStr, level, vArgs);
            }
            xSemaphoreGive(log.m_xMutex);
        }
    }
};
