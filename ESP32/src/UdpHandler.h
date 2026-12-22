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
#include <AsyncUDP.h>
#include <ArduinoJson.h>
#include "SettingsHandler.h"
#include "logging/LogHandler.h"
#include "TagHandler.h"
#include "TCodeInterface.h"
#include "TCodeArrivalMonitor.h"


class Udphandler : public TCodeInterface
{
  public:
    bool setup(int localPort) 
    {
		LogHandler::info(_TAG, "Starting UDP on port: %ld", localPort);
		if(!m_server.listen(localPort)) 
		{
        	LogHandler::error(_TAG, "UDP Error Listening");
			return false;
		}
        LogHandler::info(_TAG, "UDP Listening");
    	SettingsFactory* m_settingsFactory = SettingsFactory::getInstance();
		m_tcodeVersion = m_settingsFactory->getTcodeVersion();
		m_server.onPacket(udpCallback, static_cast<void*>(this));
		//m_server.onPacket(udpCallback2);
        m_TCodeQueue = xQueueCreate(10, sizeof(char[MAX_COMMAND]));
		// if(xTaskCreatePinnedToCore(
		// 	handlerTask,/* Function to implement the task */
		// 	"UDPTask", /* Name of the task */
		// 	configMINIMAL_STACK_SIZE*4,  /* Stack size in words */
		// 	static_cast<void*>(this),  /* Task input parameter */
		// 	tskIDLE_PRIORITY,  /* Priority of the task */
		// 	&m_task,  /* Task handle. */
		// 	WIFI_TASK_CORE_ID) == pdFALSE) /* Core where the task should run */
		// 	return; 
		initialized = true;
		return true;
    }
	
	static void udpCallback(void * arg, AsyncUDPPacket& packet) 
	{
		Udphandler* udp = static_cast<Udphandler*>(arg);
		//LogHandler::verbose(udp->_TAG, "UDP recieve: %s", packet.data());
		udp->_lastConnectedPort = packet.remotePort();
		udp->_lastConnectedIP = packet.remoteIP();
		udp->packetBuffer[0] = {0};
		
		size_t packetLen = packet.length();
		if(packetLen == 0 || packetLen >= sizeof(udp->packetBuffer)) {
			LogHandler::error(udp->_TAG, "Ignoring UDP packet, invalid length: %u (max: %u)", packetLen, sizeof(udp->packetBuffer) - 1);
			return;
		}
		memcpy(udp->packetBuffer, packet.data(), packetLen);
		//size_t len = packet.readBytes(udp->packetBuffer, sizeof(packetBuffer));
		udp->packetBuffer[packetLen] = '\0';
		// Arrival timing + stall diagnostics are owned by the shared
		// TCodeArrivalMonitor (see TCodeArrivalMonitor.h): it tracks the
		// inter-packet gap, parses the frame's I<interval> action period, warns
		// (WARNING) when the gap exceeds 3x that period (sender stall /
		// dropout), and logs the per-packet detail at VERBOSE. Queue depth here
		// is the depth this packet represents (current + 1), matching the
		// pre-refactor behavior of logging before the enqueue below.
		udp->m_arrivalMonitor.onFrame((const char*)udp->packetBuffer, (uint32_t)(uxQueueMessagesWaiting(udp->m_TCodeQueue) + 1));
		if(xQueueSend(udp->m_TCodeQueue, udp->packetBuffer, 0) != pdTRUE)
			LogHandler::error(udp->_TAG, "UDP queue full");
	}

    size_t available() override
    {
        return m_TCodeQueue && uxQueueMessagesWaiting(m_TCodeQueue);
    }

	void send(const char* in) override
	{ //This overwrites the callback for message return
		if(initialized && _lastConnectedPort > 0) {
			LogHandler::debug(_TAG, "Sending udp to client: %s", in);
			int i = 0;
			AsyncUDPMessage message;
			while (in[i] != 0)
				message.write((uint8_t)in[i++]);
			m_server.sendTo(message, _lastConnectedIP, _lastConnectedPort);
			//m_server.endPacket();
		}
	}

    size_t read(char* buf) override
    {
        if(!initialized || !xQueueReceive(m_TCodeQueue, buf, 0)) 
		{
            //LogHandler::error(_TAG, "Failed to read from queue");
            buf[0] = {0};
			return 0;
        }
        //LogHandler::verbose(_TAG, "Recieve tcode: %s", buf);
        return strnlen(buf, MAX_COMMAND);
    }

    /// Silence watchdog: delegates to the shared TCodeArrivalMonitor (see
    /// TCodeArrivalMonitor.h). Sampled during a TCode silence so a heap crisis
    /// that caused the stall is caught in the act. Only ticks while the
    /// previous frame declared an action period, so real pauses (DSTOP / setup
    /// frames) never trigger it.
    void checkTCodeSilence()
    {
        uint32_t q = m_TCodeQueue ? (uint32_t)uxQueueMessagesWaiting(m_TCodeQueue) : 0;
        m_arrivalMonitor.checkSilence(q);
    }
    
  private: 
    const char* _TAG = TagHandler::UdpHandler;
	TCodeVersion m_tcodeVersion;
    TaskHandle_t m_task;
    QueueHandle_t m_TCodeQueue;
	
    AsyncUDP m_server;
	IPAddress _lastConnectedIP;
	int _lastConnectedPort = 0;
    bool initialized = false;
    char packetBuffer[MAX_COMMAND] = {0}; //buffer to hold incoming packet
    char jsonIdentifier[2] = "{";

    /// Shared TCode arrival/stall diagnostics (see TCodeArrivalMonitor.h and
    /// udpCallback / checkTCodeSilence). Constructed with this transport's tag
    /// so its logs filter under "udp-handler".
    TCodeArrivalMonitor m_arrivalMonitor{_TAG, "udp"};
};


