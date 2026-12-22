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
#define MAIN_LOOP_DIAGNOSTICS 0
#include "LogHandler.h"
#include "esp_idf_version.h"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#define ESP_ARDUINO3
#endif
#include <Arduino.h>
#include <EEPROM.h>

#if PICO_BUILD
// #include <FreeRTOS.h>
#endif

#if ESP8266 == 1
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#endif
#include <LittleFS.h>
#include "constants.h"
#include "enum.h"
#include "utils.h"
#include "InstanceHandler.h"
#include "InitHandler.h"
#include "BenchHandler.hpp"

InitHandler* initHandler;
BenchHandler* benchHandler;
// unsigned long pxPreviousWakeTime = millis();
// This has issues running with the webserver.
// OTAHandler otaHandler;
bool errorLogged = false;
bool restarting = false;

char tcodeData[MAX_COMMAND];
size_t tcodeData_len;
// char serialData[MAX_COMMAND];
// size_t serialData_len;
// char commandTCodeData[MAX_COMMAND];
// size_t commandTCodeData_len;
// char udpData[MAX_COMMAND];
// size_t udpData_len;
// char webSocketData[MAX_COMMAND];
// size_t webSocketData_len;
// #if BLE_TCODE
// // char bleData[MAX_COMMAND];
// size_t bleData_len;
// #endif
// #if BLUETOOTH_TCODE
// char bluetoothData[MAX_COMMAND];
// size_t bluetoothData_len;
// #endif
// char movement[MAX_COMMAND];
// size_t movement_len;

// #pragma region pot
// char pot[MAX_COMMAND];
// size_t pot_len;
// #pragma endregion
ButtonModel *buttonCommand = 0;
bool dStopped = false;
bool bluetoothEnabled = BLUETOOTH_ENABLED_DEFAULT;
bool bleEnabled = BLE_ENABLED_DEFAULT;

void setup()
{
	benchHandler = BenchHandler::getInstance();
	// benchHandler->init();
	// benchHandler->enable();
	initHandler = InitHandler::getInstance();
	SettingsHandler::setupSucceeded = initHandler->init();
	// Mark setup as finished (success or failure) so the web endpoints stop
	// reporting "restarting" and the client can never cache a stale
	// setupSucceeded from the mid-init window.
	SettingsHandler::setupFinished = true;
}

void readTCode(char *tcode, size_t& len)
{
	if(!SettingsHandler::SettingsHandler::setupSucceeded)
		LogHandler::error(TagHandler::MainLoop, "TCode received, but the system had an error during setup: %s, len: %u", tcode, len);
	else if (motorHandler)
		motorHandler->read(tcode, len);
	tcode[0] = {0};
	//memset(tcode, 0, len);
	len = 0;
}

void processButton()
{
	if (buttonHandler)
	{
		buttonHandler->read(buttonCommand);
		if (buttonCommand)
		{
			char command[MAX_COMMAND];
			systemCommandHandler->process(buttonCommand, command);
			size_t commandLen = strnlen(command, MAX_COMMAND);
			if (commandLen > 0)
			{
				readTCode(command, commandLen);
			}
		}
	}
}

void getTCodeInput()
{
	if(tcodeData_len > 0)
	{
		LogHandler::verbose(TagHandler::MainLoop, "tcode received but already in use");
		return;
	}
	const char* interface = 0;
	if (serialHandler && serialHandler->available())
	{
		tcodeData_len = serialHandler->read(tcodeData);
	}
	else if (systemCommandHandler && systemCommandHandler->available())
	{
		tcodeData_len = systemCommandHandler->read(tcodeData);
		interface = "System command";
	}
#if BLUETOOTH_TCODE
	else if (bluetoothHandler && bluetoothHandler->available())
	{
		bluetoothData_len = bluetoothHandler->read(bluetoothData);
		interface = "Bluetooth";
	}
#endif
#if WIFI_TCODE
	else if (webSocketHandler && webSocketHandler->available())
	{
		benchHandler->benchStart(1);
		tcodeData_len = webSocketHandler->read(tcodeData);
		benchHandler->benchFinish("Websocket get", 1);
		interface = "Websocket";
	}
	else if (udpHandler && udpHandler->available())
	{
		benchHandler->benchStart(2);
		tcodeData_len = udpHandler->read(tcodeData);
		benchHandler->benchFinish("Udp get", 2);
		interface = "UDP";
	}
#endif
#if BLE_TCODE
	else if (bleHandler && bleHandler->available())
	{
		tcodeData_len = bleHandler->read(tcodeData);
		interface = "BLE";
	}
#endif
	if(interface)
		LogHandler::verbose(TagHandler::MainLoop, "%s tcode received. Writing: %s, len: %u", interface, tcodeData, tcodeData_len);
}

void processCommand()
{
// 	char* commandTCode = 0;
// 	size_t* len = 0;
// 	// Read and process tcode $ and # commands
// 	if (serialData_len > 0)
// 	{
// 		if (systemCommandHandler && systemCommandHandler->isCommand(serialData))
// 		{
// 			commandTCode = serialData;
// 			len = &serialData_len;
// 		}
// 	}
// #if BLUETOOTH_TCODE
// 	if (bluetoothData_len > 0)
// 	{
// 		if (systemCommandHandler && systemCommandHandler->isCommand(bluetoothData))
// 		{
// 			commandTCode = bluetoothData;
// 			len = &bluetoothData_len;
// 		}
// 	}
// #endif
// #if WIFI_TCODE
// 	else if (udpData_len > 0 && systemCommandHandler && systemCommandHandler->isCommand(udpData))
// 	{
// 		commandTCode = udpData;
// 		len = &udpData_len;
// 	}
// 	else if (webSocketData_len > 0 && systemCommandHandler && systemCommandHandler->isCommand(webSocketData))
// 	{
// 		commandTCode = webSocketData;
// 		len = &webSocketData_len;
// 	}
// #endif
// 	if(len) 
// 	{
// 		if (motorHandler)
// 			motorHandler->read(commandTCode, *len);
// 		commandTCode[0] = {0};
// 		*len = 0;
// 	}
	if(tcodeData_len) 
	{
		if (motorHandler)
			motorHandler->read(tcodeData, tcodeData_len);
		tcodeData[0] = {0};
		tcodeData_len = 0;
	}
}

void processMotionHandlerMovement()
{
	tcodeData_len = motionHandler->getMovement(tcodeData, MAX_COMMAND);
	if (tcodeData_len > 0)
	{
		LogHandler::verbose(TagHandler::MainLoop, "motion handler writing: %s", tcodeData);
		readTCode(tcodeData, tcodeData_len);
	}
}

void stop()
{
	// TODO: should empty all buffers on while stopped?
	// movement[0] = {0};
	// udpData[0] = {0};
	// webSocketData[0] = {0};
	// serialData[0] = {0};
	// commandTCodeData[0] = {0};// empty command data?
#if BLE_TCODE
	// bleData[0] = {0};
#endif
#if BLUETOOTH_TCODE
	// bluetoothData[0] = {0};
#endif
	if (dStopped)// Only execute stop once
		return;
	size_t len = 7;
	char stop[7] = {0};
	strncpy(stop, "DSTOP\n", len);
	readTCode(stop, len);
	dStopped = true;
}

// === STALL / HEALTH DIAGNOSTICS ===
// The motion pipeline needs a steady loop. When a single iteration takes
// unusually long (log/UART backpressure under the LogHandler mutex, flash
// writes, WiFi events, a wedged task), TCode frames pile up in the shallow
// queue and the machine stalls. Log the gap so hard-to-reproduce stalls
// leave a trace. Gated to normal operation so the intentional delays in
// the restart / setup-failure paths don't false-positive.
//
// Runs only at DEBUG level and above: below that this is a single enum
// compare and returns - no millis(), no heap queries, no log output at
// INFO (the level this device normally runs at).
void checkLoopDiagnostics()
{
	if (LogHandler::getLogLevel() < LogLevel::DEBUG)
		return;

	static uint32_t lastLoopMs = 0;
	uint32_t nowMs = millis();
	bool normalOps = SettingsHandler::setupSucceeded && SettingsHandler::restartInSecs == -1 && !restarting;
	if (lastLoopMs && normalOps && nowMs - lastLoopMs > 250)
		LogHandler::debug(TagHandler::MainLoop, "Main loop stall: %ums between iterations - TCode frames may be dropping", (unsigned)(nowMs - lastLoopMs));
	lastLoopMs = nowMs;

	// Periodic health line: heap free/minimum catches fragmentation-driven
	// crashes (the TCode parser and the ws library allocate per frame), and
	// the drop counter correlates motion stalls with queue overflow.
	// wsClients/wsEvents distinguish a wedged network task from a wedged
	// system: if this line keeps printing while wsEvents is frozen with
	// clients connected, the AsyncTCP task is stuck (board alive, network
	// dead until reboot). logLevel shows whether verbose/DEBUG logging
	// (UART backpressure) was active when a stall occurred.
	static uint32_t lastHealthMs = 0;
	if (normalOps && nowMs - lastHealthMs >= 30000)
	{
		lastHealthMs = nowMs;
		LogHandler::debug(TagHandler::MainLoop, "Health: heap free=%u min=%u drops=%u wsClients=%u wsEvents=%u logLevel=%d",
			(unsigned)ESP.getFreeHeap(), (unsigned)esp_get_minimum_free_heap_size(),
			(unsigned)(webSocketHandler ? webSocketHandler->tcodeDrops() : 0),
			(unsigned)(webSocketHandler ? webSocketHandler->clientCount() : 0),
			(unsigned)(webSocketHandler ? webSocketHandler->wsEvents() : 0),
			(int)LogHandler::getLogLevel());
	}
}

void loop()
{
	// if(SettingsHandler::setupSucceeded && SettingsHandler::getSaving()) {
	// 	motorHandler->execute();
	// 	vTaskDelay(250/portTICK_PERIOD_MS);
	// 	return;
	// }
	// LogHandler::verbose(TagHandler::MainLoop, "Enter loop ############################################");
	benchHandler->benchStart(0);
	// TCode silence watchdog: sample heap/queue during a mid-playback gap so a
	// heap crisis that caused the stall is caught in the act. Runs regardless
	// of log level (it is warning-gated and self-throttled to 500ms).
	if (webSocketHandler) webSocketHandler->checkTCodeSilence();
	if (udpHandler) udpHandler->checkTCodeSilence();
	checkLoopDiagnostics();
	if (SettingsHandler::restartInSecs > -1 || restarting)
	{ // check the flag here to determine if a restart is required
		if (SettingsHandler::restartInSecs <= 0 && !restarting)
		{
			LogHandler::info(TagHandler::Main, "Restarting ESP");
			ESP.restart();
			restarting = true;
		}
		else
		{
			LogHandler::info(TagHandler::Main, "Restarting ESP in: %ld", SettingsHandler::restartInSecs);
		}
		vTaskDelay(1000 / portTICK_PERIOD_MS);
		SettingsHandler::restartInSecs--;
	}
#if BUILD_TEMP
	else if (temperatureHandler && temperatureHandler->isMaxTempTriggered())
	{
		stop();
		LogHandler::error(TagHandler::Main, "Internal temp has reached maximum user set. Main loop disabled! Restart system to enable the loop.");
		temperatureHandler->setFanState();
		vTaskDelay(5000 / portTICK_PERIOD_MS);
	}
#endif
	else
	{
		// otaHandler.handle();
		// Set true when getTCodeInput()/motion produced a frame this iteration;
		// drives the cooperative idle yield at the end of loop().
		bool inputRead = false;
 		#if MAIN_LOOP_DIAGNOSTICS == 1
		// === LOOP SECTION TIMING DIAGNOSTIC (disabled - re-enable for perf analysis) ===
		static uint32_t t_input=0, t_button=0, t_cmd=0, t_motion=0, t_motor=0, t_total=0;
		static uint32_t diagLast=0;
		uint32_t _t0 = micros();
		#endif

		getTCodeInput(); // Must be executed first!
		if (tcodeData_len > 0)
			inputRead = true;

 		#if MAIN_LOOP_DIAGNOSTICS == 1
		uint32_t _t1 = micros(); t_input += _t1 - _t0;
		#endif

		processButton();

 		#if MAIN_LOOP_DIAGNOSTICS == 1
		uint32_t _t2 = micros(); t_button += _t2 - _t1;
		#endif

		processCommand();

 		#if MAIN_LOOP_DIAGNOSTICS == 1
		uint32_t _t3 = micros(); t_cmd += _t3 - _t2;
		#endif

		// if (SettingsHandler::setupSucceeded)
		// {
			if (!SettingsHandler::getMotionPaused())
			{
				dStopped = false;
				benchHandler->benchStart(3);
				if (SettingsHandler::setupSucceeded && SettingsHandler::getMotionEnabled())
				{ // Motion overrides all other input
					processMotionHandlerMovement();
					if (tcodeData_len > 0)
						inputRead = true;
				}
				else if(tcodeData_len > 0)
				{
					// Args were swapped (%s got the length, %u got the pointer):
					// garbage output or a fault whenever motion was disabled and
					// TCode arrived. String must come first for "%s ... %u".
					LogHandler::verbose(TagHandler::MainLoop, "TCode received. Writing: %s, len: %u", tcodeData, tcodeData_len);
					readTCode(tcodeData, tcodeData_len);
				}
// 				else if (commandTCodeData_len > 0)
// 				{
// 					LogHandler::verbose(TagHandler::MainLoop, "System command tcode received. Writing: %s, len: %u", commandTCodeData, commandTCodeData_len);
// 					readTCode(commandTCodeData, commandTCodeData_len);
// 				}
// 				else if (serialData_len > 0)
// 				{
// 					LogHandler::verbose(TagHandler::MainLoop, "Serial tcode received. Writing: %s, len: %u", serialData, serialData_len);
// 					readTCode(serialData, serialData_len);
// #if WIFI_TCODE == 1
// 				}
// 				else if (webSocketData_len > 0)
// 				{
// 					LogHandler::verbose(TagHandler::MainLoop, "WebSocket tcode received. Writing: %s, len: %u", webSocketData, webSocketData_len);
// 					readTCode(webSocketData, webSocketData_len);
// 				}
// 				else if (!SettingsHandler::apMode && udpData_len > 0)
// 				{
// 					benchHandler->benchStart(6);
// 					LogHandler::verbose(TagHandler::MainLoop, "Udp tcode received. Writing: %s, len: %u", udpData, udpData_len);
// 					readTCode(udpData, udpData_len);
// 					benchHandler->benchFinish("Udp write", 6);
// #endif
// #if BLE_TCODE
// 				}
// 				else if (bleData_len > 0)
// 				{
// 					LogHandler::verbose(TagHandler::MainLoop, "BLE tcode received. Writing: %s, len: %u", bleData, bleData_len);
// 					readTCode(bleData, bleData_len);
// #endif
// #if BLUETOOTH_TCODE
// 				}
// 				else if (bluetoothData_len > 0)
// 				{
// 					LogHandler::verbose(TagHandler::MainLoop, "Bluetooth tcode received. Writing: %s, len: %u", bluetoothData, bluetoothData_len);
// 					readTCode(bluetoothData, bluetoothData_len);
// #endif
// 				}
				benchHandler->benchFinish("Input check", 3);
// #warning DO NOT RELEASE pot code
// This is a personal project I was toying with testing PWM with a 10k pot. 
// I dont see a need for it to be released user facing at this time so
// its just a simple hard coded blurb here in main. 
// It could be user facing configurable someday.
// #pragma region 
// 				// Temp pot. 
// 				uint16_t analogValue = analogRead(34);
// 				// if(analogValue > 0)
// 				// {
// 					LogHandler::info(TagHandler::MainLoop, "Pot value: %u", analogValue);
// 					// deadzone
// 					if(analogValue <= 2100 && analogValue >= 1950 || analogValue == 4095 || analogValue == 0)
// 					{
// 						pot_len = sprintf(pot, "R05000\n");
// 					} 
// 					else 
// 					{
// 						int tcode = map(analogValue, 1, 4094, TCODE_MAX, TCODE_MIN);
// 						pot_len = sprintf(pot, "R0%u\n", tcode);
// 					}

// 					LogHandler::info(TagHandler::MainLoop, "Pit Tcode value: %s", pot);
// 					readTCode(pot, pot_len);
// 				// }
// 			}
// 			else
// 			{ 
// 				// All motion is paused execute stop.
// 				stop();
// 			}
// #pragma endregion


		}
// 		else {
// 			if (commandTCodeData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "System command tcode received. But the system had an error during setup: %s, len: %u", commandTCodeData, commandTCodeData_len);
// 				readTCode(commandTCodeData, commandTCodeData_len);
// 			} else if (serialData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "Serial tcode received. But the system had an error during setup: %s, len: %u", serialData, serialData_len);
// 				readTCode(serialData, serialData_len);
// #if WIFI_TCODE == 1
// 			} else if (webSocketData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "WebSocket tcode received. But the system had an error during setup: %s, len: %u", webSocketData, webSocketData_len);
// 				readTCode(webSocketData, webSocketData_len);
// 			} else if (!SettingsHandler::apMode && udpData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "Udp tcode received. But the system had an error during setup: %s, len: %u", udpData, udpData_len);
// 				readTCode(udpData, udpData_len);
// #endif
// #if BLE_TCODE
// 			} else if (bleData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "BLE tcode received. But the system had an error during setup: %s, len: %u", bleData, bleData_len);
// 				readTCode(bleData, bleData_len);
// #endif
// #if BLUETOOTH_TCODE
// 			} else if (bluetoothData_len > 0) {
// 				LogHandler::error(TagHandler::MainLoop, "Bluetooth tcode received. But the system had an error during setup: %s, len: %u", bluetoothData, bluetoothData_len);
// 				readTCode(bluetoothData, bluetoothData_len);
// 			}
// #endif
// 		}

 		#if MAIN_LOOP_DIAGNOSTICS == 1
		#ifdef ESP_ARDUINO3
		uint32_t _t4 = micros();
		#endif
		#endif
		benchHandler->benchStart(4);
		if (motorHandler)
			motorHandler->execute();
		benchHandler->benchFinish("Motor handler Execute", 4);
 		#if MAIN_LOOP_DIAGNOSTICS == 1
		#ifdef ESP_ARDUINO3
		uint32_t _t5 = micros(); t_motor += _t5 - _t4;
		uint32_t _tTotal = _t5 - _t0; t_total += _tTotal;
		// Print summary every second
		uint32_t _now = millis();
		static uint32_t _loopCount = 0;
		 _loopCount++;
		if (_now - diagLast >= 1000) {
			uint32_t _elapsed = _now - diagLast;
			LogHandler::info("LoopDiag", "rate=%lu Hz total=%luus input=%luus btn=%luus cmd=%luus motor=%luus",
				(uint32_t)((uint64_t)_loopCount * 1000 / _elapsed),
				t_total / _loopCount, t_input / _loopCount, t_button / _loopCount, t_cmd / _loopCount, t_motor / _loopCount);
			t_input = t_button = t_cmd = t_motor = t_total = 0;
			_loopCount = 0;
			diagLast = _now;
		}
		#endif
		#endif

#if BUILD_TEMP
		benchHandler->benchStart(5);
		if (temperatureHandler && temperatureHandler->isRunning())
		{
			temperatureHandler->setHeaterState();
			temperatureHandler->setFanState();
		}
		benchHandler->benchFinish("Temp check", 5);
#endif

		// Cooperative yield: only when there is nothing to do. The loop has no
		// other blocking call (the xTaskDelayUntil in the tail of loop() stays
		// commented out), so without this it is a tight spin at priority 1 on
		// the same core as DisplayTask/TempTask/BatteryTask/VoiceTask - they
		// only get CPU when the loop blocks on WiFi/UART. A 1-tick yield here
		// hands the core to them without adding any latency while TCode is
		// flowing: inputRead tracks whether getTCodeInput()/motion produced a
		// frame this iteration, and a frame still in flight clears it.
		static bool motionIdle = true;
		if (inputRead || tcodeData_len > 0)
		{
			motionIdle = false;
		}
		else if (SettingsHandler::getMotionEnabled() && !SettingsHandler::getMotionPaused())
		{
			motionIdle = true;
		}
		else
		{
			motionIdle = false;
		}
		if (motionIdle)
			vTaskDelay(1 / portTICK_PERIOD_MS);
	}
	if (!SettingsHandler::setupSucceeded && SettingsHandler::restartInSecs == -1 && !restarting)
	{
		if(!errorLogged)
		{
			LogHandler::error(TagHandler::Main, "There was an issue in setup");
			if(SettingsHandler::errorInfoIndex)
			{
				for(size_t i=0;i<SettingsHandler::errorInfoIndex; i++)
					LogHandler::error(TagHandler::Main, "\t%s",SettingsHandler::errorInfo[i]);
			}
			errorLogged = true;
		}
		vTaskDelay(5000 / portTICK_PERIOD_MS);
	} else {
        //xTaskDelayUntil(&pxPreviousWakeTime, 10/portTICK_PERIOD_MS);
	}

	benchHandler->benchFinish("Main loop", 0);
}
