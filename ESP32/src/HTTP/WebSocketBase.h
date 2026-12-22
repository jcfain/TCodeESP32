#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <iomanip>
#include <algorithm>
#include <list>
// #include "LogHandler.h"
#include "BatteryHandler.h"
#include "TCodeInterface.h"
#include "TCodeArrivalMonitor.h"

class WebSocketBase : public TCodeInterface {
    public:
    void init() 
    {
        isBaseInitialized = true;
    }

    virtual void sendCommand(const char* command, size_t commandLen, const char* message = 0, size_t messageLen = MAX_WS_MESSAGE) = 0;

    /// Take the logging/status mutex (logs + temperature/battery broadcasts).
    /// This is m_xMutex, kept as the inner lock of the LogHandler-outer
    /// invariant (see the mutex declarations).
    void lockLogMutex() {
        if(m_xMutex != NULL) xSemaphoreTake(m_xMutex, portMAX_DELAY);
    }
    void unlockLogMutex() {
        if(m_xMutex != NULL) xSemaphoreGive(m_xMutex);
    }

    /// Take the TCode-reply mutex. Guards ws.* for rare command replies so
    /// they never contend with high-rate log/status traffic on m_xMutex.
    void lockTCodeMutex() {
        if(m_xWsMutex != NULL) xSemaphoreTake(m_xWsMutex, portMAX_DELAY);
    }
    void unlockTCodeMutex() {
        if(m_xWsMutex != NULL) xSemaphoreGive(m_xWsMutex);
    }

    /// Status broadcast (temperature, battery, etc.). Routed through the
    /// logging/status mutex (m_xMutex) so it never contends with rare TCode
    /// command replies. Default falls back to sendCommand() for transports
    /// that do not override it.
    virtual void sendStatusCommand(const char* command, size_t commandLen, const char* message = 0, size_t messageLen = MAX_WS_MESSAGE) {
        sendCommand(command, commandLen, message, messageLen);
    }
    virtual void closeAll() = 0;

    /// Sends pre-compiled JSON to a single client. Transport-specific: each
    /// implementation maps this to its own client type (AsyncWebSocketClient,
    /// PsychicWebSocketClient, ...). Used by the shared log routing below, so
    /// per-client log delivery comes for free on every implementation.
    virtual void sendToClient(void* client, const char* json, size_t len) = 0;

    size_t available() override
    {
        return m_TCodeQueue && uxQueueMessagesWaiting(m_TCodeQueue);
    }

    /// Total TCode frames dropped because the queue was full (main loop
    /// behind/stalled). Exposed for the periodic health line in main.cpp.
    size_t tcodeDrops() const { return m_tcodeDrops; }

    /// Diagnostics accessors for the main loop's health line. Overridden by
    /// transports that track their own connection state (WebSocketHandler).
    virtual size_t clientCount() const { return 0; }
    virtual uint32_t wsEvents() const { return 0; }

    /// Silence watchdog: delegates to the shared TCodeArrivalMonitor (see
    /// TCodeArrivalMonitor.h). Sampled during a TCode silence so a heap crisis
    /// that caused the stall is caught in the act. Only ticks while the
    /// previous frame declared an action period, so real pauses (DSTOP / setup
    /// frames) never trigger it. Passes the live client count so the log shows
    /// connection state alongside heap/queue.
    void checkTCodeSilence()
    {
        uint32_t q = m_TCodeQueue ? (uint32_t)uxQueueMessagesWaiting(m_TCodeQueue) : 0;
        m_arrivalMonitor.checkSilence(q, (int)clientCount());
    }

    size_t read(char* buf)  override
    {
        if(!m_TCodeQueue || m_TCodeQueue == NULL)
        {
            if(millis() >= lastMessage + messageLimit) {
                lastMessage = millis();
                LogHandler::error(_TAG, "Websocket TCode queue was null");
            }
            return 0;
        } 
        if(!xQueueReceive(m_TCodeQueue, buf, 0)) 
        {
            buf[0] = {0};
            return 0;
        }
        //tcode->toCharArray(webSocketData, tcode->length() + 1);
        // Serial.print("Top tcode: ");
        // Serial.println(webSocketData);
        return strnlen(buf, MAX_COMMAND);
    }

    void sendRawLog(const char* message, size_t len = MAX_WS_MESSAGE) 
    {
        sendCommand("log", 4, message, len);
    }
    /// Maps a log level to the websocket command name used to deliver it.
    static const char* logCommandName(LogLevel level) {
        switch (level) 
        {
            case LogLevel::NONE:    return "log";
            case LogLevel::INFO:    return "info";
            case LogLevel::WARNING: return "warn";
            case LogLevel::ERROR:   return "error";
            case LogLevel::VERBOSE: return "verbose";
            case LogLevel::DEBUG:   return "debug";
            default:                return nullptr;
        }
    }
    /// Virtual so handlers can route logs to a subset of clients
    /// (WebSocketHandler only sends to clients that subscribed to logs).
    virtual void sendLog(LogLevel level, const char* message, size_t len = MAX_WS_MESSAGE) {
        const char* command = logCommandName(level);
        if(!command)
            return;
        sendCommand(command, strlen(command), message, len);
    }

    /// Per-client log routing (shared by every implementation):
    /// - Clients that never send {"command":"subscribeLogs",...} receive no
    ///   logs at all, and sendLog() costs a single empty-list check.
    /// - The JSON is compiled once and delivered via sendToClient().
    /// - Subscriptions are per connection and do not survive reconnects;
    ///   the web UI re-subscribes on open when the setting is enabled.
    /// NOTE: sendLog() is called from LogHandler callbacks (logCallBack),
    /// which run while the LogHandler mutex is held and re-enter this path.
    /// Delivery below takes m_xMutex - the same mutex direct sendCommand()
    /// sends hold - to serialize against concurrent ws.textAll() on shared
    /// clients and to guard m_logSubscribers against mutation from the
    /// AsyncTCP task (subscribe/disconnect).
    /// LOCK ORDER INVARIANT: LogHandler mutex outer, m_xMutex inner. Never
    /// call LogHandler::* while holding m_xMutex (compileCommand deliberately
    /// uses raw Serial.printf for this reason).
    void sendLogToSubscribers(LogLevel level, const char* message, size_t len = MAX_WS_MESSAGE) {
        const char* command = logCommandName(level);
        if(!command)
            return;
        // LogLevel::NONE is emitted ONLY by LogHandler::raw(), which is used
        // exclusively by user-interactive command replies (printCommandHelp's
        // #help screen, printMemoryInfo's #print-mem). Those are direct answers
        // to a command the user just typed, not streaming backend logs, so they
        // must NOT inherit the subscribeLogs gate - "Enable backend logging"
        // off should silence the log firehose, not the command replies. Route
        // NONE through the direct command channel (the same path D0/D1/D2/DSTOP
        // replies use, on the dedicated TCode-reply mutex) and broadcast to all
        // connected clients. Real log levels (ERROR..VERBOSE) stay gated below.
        if(level == LogLevel::NONE)
        {
            sendCommand(command, strlen(command), message, len);
            return;
        }
        // Non-blocking take: logs are best-effort. If a command send holds
        // m_xMutex (blocking across ws.textAll/client->text), skip this log
        // delivery instead of waiting - keeps the AsyncTCP task and TempTask
        // from ever blocking on the mutex for log delivery, which was
        // stalling the main loop's drain rate and causing TCode queue drops.
        if(xSemaphoreTake(m_xMutex, 0) != pdTRUE)
            return;
        if(m_logSubscribers.empty())
        {
            xSemaphoreGive(m_xMutex);
            return;
        }
        size_t commandLen = strlen(command);
        char commandJson[commandLen + len + COMMAND_PADDING];
        size_t jsonLen = compileCommand(commandJson, command, commandLen, message, len);
        if(!jsonLen)
        {
            xSemaphoreGive(m_xMutex);
            return;
        }
        for (void* subscriber : m_logSubscribers)
            sendToClient(subscriber, commandJson, jsonLen);
        xSemaphoreGive(m_xMutex);
    }

    /// Returns true if the message was a log subscription command (and was
    /// handled here). Implementations call this from their text-message
    /// entry point before anything else, so subscribeLogs never touches the
    /// TCode queue.
    bool handleLogSubscription(void* client, const char* msg) {
        if(strstr(msg, "\"subscribeLogs\"") == nullptr)
            return false;
        JsonDocument doc;
        if(deserializeJson(doc, msg)) {
            LogHandler::error(_TAG, "Error deserializing subscribeLogs message");
            return true;
        }
        JsonObject jsonObj = doc.as<JsonObject>();
        bool subscribe = jsonObj["message"].is<bool>() && jsonObj["message"].as<bool>();
        setLogSubscription(client, subscribe);
        return true;
    }

    void setLogSubscription(void* client, bool subscribe) {
        bool changed = false;
        // Guarded by m_xMutex (same mutex as delivery in sendLogToSubscribers).
        // The LogHandler::debug below MUST stay outside the critical section -
        // lock order invariant: LogHandler mutex outer, m_xMutex inner.
        xSemaphoreTake(m_xMutex, portMAX_DELAY);
        auto subscriber = std::find(m_logSubscribers.begin(), m_logSubscribers.end(), client);
        if(subscribe && subscriber == m_logSubscribers.end()) {
            m_logSubscribers.push_back(client);
            changed = true;
        } else if(!subscribe && subscriber != m_logSubscribers.end()) {
            m_logSubscribers.erase(subscriber);
            changed = true;
        }
        xSemaphoreGive(m_xMutex);
        if(changed)
            LogHandler::debug(_TAG, "ws log subscription %s", subscribe ? "enabled" : "disabled");
    }

    void removeLogSubscription(void* client) {
        xSemaphoreTake(m_xMutex, portMAX_DELAY);
        m_logSubscribers.remove(client);
        xSemaphoreGive(m_xMutex);
    }

    static void startLoggingTask(void *taskStartParameters)
    {
        // Removed due to instability in ESP32 S: the queue-based log task
        // was replaced by direct per-client delivery (sendLogToSubscribers).
        // Kept as a no-op so TaskHandler's (commented-out) references stay valid.
    }
    static void stopLoggingTask(void *taskStartParameters)
    {
    }

protected:
    QueueHandle_t m_TCodeQueue;
    /// Two independent send mutexes so that high-rate status broadcasts
    /// (logs, temperature) cannot starve rare TCode command replies
    /// (D0/D1/D2/DSTOP).
    ///   m_xMutex    = logging/status mutex (logs + temperature/battery).
    ///   m_xWsMutex  = TCode-reply mutex (guards ws.* for command replies).
    /// LOCK ORDER INVARIANT (preserved from before the split): the
    /// LogHandler mutex is outer, m_xMutex is inner, because sendLog() is
    /// invoked from LogHandler callbacks while the LogHandler mutex is held.
    /// The two WS mutexes are NEVER held nested (sendLog takes only m_xMutex;
    /// sendCommand/sendStatusCommand take only one WS mutex), so there is no
    /// WS<->WS nesting and no deadlock is possible.
    SemaphoreHandle_t m_xMutex = xSemaphoreCreateMutex();
    SemaphoreHandle_t m_xWsMutex = xSemaphoreCreateMutex();
    static const int COMMAND_PADDING = 100;

    /// Clients that asked to receive log messages via "subscribeLogs".
    /// Empty by default, so log delivery costs nothing until a client
    /// explicitly subscribes. Guarded by m_xMutex: mutated from the
    /// AsyncTCP task (subscribe/disconnect), iterated from any logging task.
    std::list<void*> m_logSubscribers;

    size_t compileCommand(char* buf, const char* command, size_t commandLen, const char* message = 0, size_t messageLen = 0) {
        if(commandLen > MAX_WS_COMMAND || strlen(command) > MAX_WS_COMMAND) 
        {
            Serial.printf("[WebSocketBase] compileCommand: ERROR Sending WS commands: %s, \nCommand len (%i) it too long! MAX(%i)\n", command, commandLen, MAX_WS_COMMAND);
            return 0;
        }
        if(message && (messageLen > MAX_WS_MESSAGE || strlen(message) > MAX_WS_MESSAGE)) 
        {
            Serial.printf("[WebSocketBase] compileCommand: ERROR Sending WS commands: %s, Message: %s,\nMessage len (%i) it too long! MAX(%i)\n", command, message, messageLen, MAX_WS_MESSAGE);
            return 0;
        }
        if(LogHandler::getLogLevel() > LogLevel::DEBUG && !isLogCommand(command, commandLen)) 
        {
            if(message)
                Serial.printf("[WebSocketBase] compileCommand: Sending WS commands: %s, Message: %s\n", command, message);
            else
                Serial.printf("[WebSocketBase] compileCommand: Sending WS commands: %s\n",command);
        }
        size_t jsonLen = 0;
        size_t len = commandLen + messageLen + COMMAND_PADDING;
        // Serial.printf("WS commands: %s, Message: %s\n", command, message);
        if(!message) 
        {
            char commandEscaped[MAX_WS_COMMAND];
            escape_json(commandEscaped, command, commandLen);
            jsonLen = snprintf(buf, len, "{\"command\":\"%s\"}", commandEscaped);
        } 
        else if(strpbrk(message, "{") != nullptr) 
        {
            jsonLen = snprintf(buf, len, "{\"command\":\"%s\",\"message\":%s}", command, message);
        }
        else 
        {
            char messageEscaped[MAX_WS_MESSAGE];
            escape_json(messageEscaped, message, messageLen);
            jsonLen = snprintf(buf, len, "{\"command\":\"%s\",\"message\":\"%s\"}", command, messageEscaped);
            // Serial.printf("Sanitized WS commands: %s, Message: %s\n", command, messageEscaped);
        }
        return jsonLen;
    }

    // https://stackoverflow.com/questions/7724448/simple-json-string-escape-for-c
    size_t escape_json(char* out, const char* s, const size_t& len) {
        std::ostringstream o;
        for (auto i = 0; i<len; i++) 
        {
            switch (s[i]) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if ('\x00' <= s[i] && s[i] <= '\x1f') {
                    o << "\\u"
                    << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(s[i]);
                } else {
                    o << s[i];
                }
            }
        }
        std::string outStr = o.str();
        size_t newLen = outStr.length();
        strncpy(out, outStr.c_str(), newLen);
        //snprintf(out, newLen, "%s", outStr.c_str());
        out[newLen] = {0};
        return newLen;
    }

    void processWebSocketTextMessage(const char* msg) 
    {
        if(strpbrk(msg, "{") == nullptr)  
        {
            if(!m_TCodeQueue || m_TCodeQueue == NULL)
            {
                LogHandler::error(_TAG, "TCode queue was null");
            } 
            else 
            {
                
                // NO per-frame logging here: this callback runs in the
                // AsyncTCP task (higher priority than loopTask) and
                // LogHandler::verbose does a blocking Serial.printf under
                // the LogHandler mutex. At ~15-20 frames/sec that starves
                // the main loop (same mutex), the depth-10 queue overflows
                // and frames drop -> motion stalls. The UDP handler keeps
                // its equivalent log commented out for the same reason.
                // The main loop already logs every frame as it writes it.
                //LogHandler::verbose(_TAG, "Websocket tcode in: %s", msg);
                // Arrival timing + stall diagnostics are owned by the shared
                // TCodeArrivalMonitor (see TCodeArrivalMonitor.h): it tracks the
                // inter-frame gap, parses the frame's I<interval> action period,
                // warns (WARNING) when the gap exceeds 3x that period (sender
                // stall / dropout), and logs the per-frame detail at VERBOSE.
                // Queue depth here is the depth this frame represents (current +
                // 1), matching the pre-refactor behavior of logging before the
                // enqueue below.
                m_arrivalMonitor.onFrame(msg, (uint32_t)(uxQueueMessagesWaiting(m_TCodeQueue) + 1));
                // The queue is shallow and the send is non-blocking:
                // if the main loop falls behind, frames are silently dropped and
                // the machine stalls. Count the drops and rate-limit a warning so
                // stalls leave a trace on serial instead of vanishing without evidence.
                if(xQueueSend(m_TCodeQueue, msg, 0) != pdTRUE)
                {
                    m_tcodeDrops++;
                    uint32_t now = millis();
                    if(now - m_lastDropLog >= 1000)
                    {
                        m_lastDropLog = now;
                        LogHandler::error(_TAG, "TCode queue full: dropped frame (%u total drops) - main loop behind or stalled", (unsigned)m_tcodeDrops);
                    }
                }
// Serial.print("Time between ws calls: ");
// Serial.println(millis() - lastCall);
// //Serial.println(msg);
// lastCall = millis();
                //executeTCode(msg);
            }
            // if (strcmp(msg, SettingsHandler::HandShakeChannel) == 0) 
            // {
            //     sendCommand(SettingsHandler::TCodeVersionName);
            // }
        }
        else
        {
            LogHandler::debug(_TAG, "Websocket command in: %s", msg);
            JsonDocument doc; //255
            DeserializationError::Code code;
            if (LogHandler::logDeserializationError(_TAG, deserializeJson(doc, msg), "websocket json", code)) 
            {
                return;
            }
            JsonObject jsonObj = doc.as<JsonObject>();

            if(!jsonObj["command"].isNull()) 
            {
                String command = jsonObj["command"].as<String>();
                if(command == "setBatteryFull") {
                    BatteryHandler::setBatteryToFull();
                } else if(command == "setting") {
                    SettingFile file = SettingFile::NONE;
                    JsonObject messageObj = jsonObj["message"].as<JsonObject>();
                    SettingType type = messageObj["type"].as<SettingType>();
                    const char* name = messageObj["name"].as<const char*>();
                    switch(type) {
                        case SettingType::String: {
                            const char* value = messageObj["value"].as<const char*>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::Number: {
                            int value = messageObj["value"].as<int>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::Boolean: {
                            bool value = messageObj["value"].as<bool>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::Float: {
                            float value = messageObj["value"].as<float>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::Double: {
                            double value = messageObj["value"].as<double>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::ArrayInt: {
                            std::vector<int> value = messageObj["value"].as<std::vector<int>>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        case SettingType::ArrayString: {
                            std::vector<const char*> value = messageObj["value"].as<std::vector<const char*>>();
                            file = SettingsFactory::getInstance()->setValue(name, value, true);
                            break;
                        }
                        default: {
                            LogHandler::error(_TAG, "[WebSocketBase] processWebSocketTextMessage: invalid setting type: %i for %s.", type, name);
                            // sendError("Error saving setting!");
                            char returnBuffer[MAX_WS_MESSAGE] = {0};
                            messageObj["status"] = "Invalid setting type";
                            size_t returnlen = serializeJson(messageObj, returnBuffer);
                            sendCommand("saveFail", 9, returnBuffer, returnlen);
                            // TODO figure out how to callback in front end to revert UI
                            // sendCommand("saveFail", returnBuffer, MAX_COMMAND_LENGTH, returnlen);
                            return;
                        }
                        
                    }
                    if(file == SettingFile::NONE) {
                        LogHandler::error(_TAG, "[WebSocketBase] processWebSocketTextMessage: Setting not found: %s.", name);
                        // sendError("Error saving setting!");
                        char returnBuffer[MAX_WS_MESSAGE] = {0};
                        messageObj["status"] = "Setting not found";
                        size_t returnlen = serializeJson(messageObj, returnBuffer);
                        sendCommand("saveFail", 9, returnBuffer, returnlen);
                        // TODO figure out how to callback in front end to revert UI
                        // sendCommand("saveFail", returnBuffer, MAX_COMMAND_LENGTH, returnlen);
                        return;
                    }
                    char returnBuffer[MAX_WS_MESSAGE] = {0};
                    messageObj["status"] = "Success";
                    size_t returnlen = serializeJson(messageObj, returnBuffer);
                    sendCommand("saveSuccess", 12, returnBuffer, returnlen);
                }
                // String* message = jsonObj["message"];
                // Serial.print("Recieved websocket tcode message: ");
                // Serial.println(message->c_str());
                // if(m_TCodeQueue == NULL)return;
                // xQueueSend(m_TCodeQueue, &message, 0);
            } 
            // else 
            // {
            //     LogHandler::verbose(_TAG, "Websocket tcode in JSON: %s", msg);
            //     char tcode[MAX_COMMAND];
            //     SettingsHandler::processTCodeJson(tcode, msg);
            //     // Serial.print("tcode JSON converted:");
            //     // Serial.println(tcode);
            //     xQueueSend(m_TCodeQueue, tcode, 0);
            // }
        }
    }


private:
    const char* _TAG = "webSocket-base";
    bool isBaseInitialized = false;
    int messageLimit = 5000;
    unsigned long lastMessage = millis();

    /// Diagnostics for silent TCode drops (see processWebSocketTextMessage).
    size_t m_tcodeDrops = 0;
    uint32_t m_lastDropLog = 0;

    /// Shared TCode arrival/stall diagnostics (see TCodeArrivalMonitor.h and
    /// processWebSocketTextMessage / checkTCodeSilence). Constructed with this
    /// transport's tag so its logs filter under "webSocket-base".
    TCodeArrivalMonitor m_arrivalMonitor{_TAG, "ws"};

    bool isLogCommand(const char* command, const size_t& len) 
    {
        return strncmp(command, "log", len) == 0 ||
        strncmp(command, "verbose", len) == 0 ||
        strncmp(command, "debug", len) == 0 ||
        strncmp(command, "error", len) == 0 ||
        strncmp(command, "warn", len) == 0 ||
        strncmp(command, "info", len) == 0;
    }

};