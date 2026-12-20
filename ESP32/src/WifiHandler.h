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

#if ESP8266 == 1
	#include <ESP8266WiFi.h>
#else
	#include <WiFi.h>
	#include <esp_wifi.h>
#endif
// // #include "LogHandler.h"
#include "SettingsHandler.h"
#include "TagHandler.h"

enum class WiFiStatus
{
	CONNECTED,
	DISCONNECTED,
	IP
};
enum class WiFiReason
{
	UNKNOWN,
	AUTH,
	NO_AP,
	AP_MODE
};
using WIFI_STATUS_FUNCTION_PTR_T = void (*)(WiFiStatus status, WiFiReason reason);
class WifiHandler
{
public:
	~WifiHandler()
	{
		if (onApEventID != 0)
			WiFi.removeEvent(onApEventID);
	}
	static bool isConnected()
	{
		return WiFi.isConnected();
	}

	IPAddress ip()
	{
		return WiFi.localIP();
	}
	int8_t RSSI()
	{
		return WiFi.RSSI();
	}
	static int8_t getRSSI()
	{
		return WiFi.RSSI();
	}
	static bool apMode()
	{
		return _apMode;
	}
	bool connect(const char* hostname, const char* ssid, const char* pass)
	{
		LogHandler::info(_TAG, "[connect] wifi host: %s", hostname);
		m_settingsFactory = SettingsFactory::getInstance();
		_apMode = false;
		// Serial.println("Setting mode");
		// if (onApEventID != 0)
		// 	WiFi.removeEvent(onApEventID);
		onApEventID = WiFi.onEvent([this](arduino_event_id_t event, arduino_event_info_t info)
								   { this->WiFiEvent(event, info); });
		WiFi.mode(WIFI_STA);
		WifiBand band = (WifiBand)WIFI_BAND_SETTING_DEFAULT;
		m_settingsFactory->getValue(WIFI_BAND_SETTING, band);
		WiFi.setBandMode(toWiFiBandMode(band));
		WiFi.setSleep(false);
		WiFi.setHostname(hostname);
		bool isStatic = STATICIP_DEFAULT;
		m_settingsFactory->getValue(STATICIP, isStatic);
		if (isStatic)
		{
			const char *ipAddressString = m_settingsFactory->getValue(LOCALIP);
			LogHandler::info(_TAG, "Setting static IP settings: %s", ipAddressString);
			IPAddress ipAddress;
			if (!ipAddress.fromString(ipAddressString))
			{
				LogHandler::error(_TAG, "Invalid static IP address: %s", ipAddressString);
				return false;
			}
			IPAddress gateway;
			const char *gatewayString = m_settingsFactory->getValue(GATEWAY);
			if (!gateway.fromString(gatewayString))
			{
				LogHandler::error(_TAG, "Invalid static gateway address: %s", gatewayString);
				return false;
			}
			IPAddress subnet;
			const char *subnetString = m_settingsFactory->getValue(SUBNET);
			if (!subnet.fromString(subnetString))
			{
				LogHandler::error(_TAG, "Invalid static subnet address: %s", subnetString);
				return false;
			}
			IPAddress dns1 = (uint32_t)0;
			const char *dns1String = m_settingsFactory->getValue(DNS1);
			if (strlen(dns1String) > 0 && !dns1.fromString(dns1String))
			{
				LogHandler::error(_TAG, "Invalid static dns1 address: %s", dns1String);
				return false;
			}
			IPAddress dns2 = (uint32_t)0;
			const char *dns2String = m_settingsFactory->getValue(DNS2);
			if (strlen(dns2String) > 0 && !dns2.fromString(dns2String))
			{
				LogHandler::error(_TAG, "Invalid static dns2 address: %s", dns2String);
				return false;
			}

			WiFi.config(ipAddress, gateway, subnet, dns1, dns2);
		}
		printMac();
		LogHandler::info(_TAG, "Establishing connection to %s", ssid);
		if (pass[0] == '\0')
			WiFi.begin(ssid);
		else
			WiFi.begin(ssid, pass);
		int connectStartTimeout = millis() + connectTimeOut;
		while (!isConnected() && millis() < connectStartTimeout)
		{
			vTaskDelay(1000/portTICK_PERIOD_MS);
		}
		if (millis() >= connectStartTimeout)
		{
			LogHandler::error(_TAG, "Wifi timed out connection to AP");
			WiFi.disconnect(true, true);
			return false;
		}

		WiFi.setSleep(false);
		_apMode = false;
		return true;
	}

	void dispose()
	{
		// WiFi.disconnect(true, true);
		// esp_http_client_cleanup( WiFi ); // dismiss the TCP stack
		// esp_wifi_disconnect();            // break connection to AP
		WiFi.disconnect(true, true);
		WiFi.mode(WIFI_OFF);

		// esp_wifi_stop();              // shut down the wifi radio
		// esp_wifi_deinit();              // release wifi resources
	}

	void WiFiEvent(arduino_event_id_t event, arduino_event_info_t info)
	{
		switch (event)
		{
		case ARDUINO_EVENT_WIFI_STA_START:
			LogHandler::info(_TAG, "Station Mode Started");
			break;
		case ARDUINO_EVENT_WIFI_STA_GOT_IP:
			strncpy(SettingsHandler::currentIP, WiFi.localIP().toString().c_str(), IP4ADDR_STRLEN_MAX);
			strncpy(SettingsHandler::currentGateway, WiFi.gatewayIP().toString().c_str(), IP4ADDR_STRLEN_MAX);
			strncpy(SettingsHandler::currentSubnet, WiFi.subnetMask().toString().c_str(), IP4ADDR_STRLEN_MAX);
			strncpy(SettingsHandler::currentDns1, WiFi.dnsIP().toString().c_str(), IP4ADDR_STRLEN_MAX);
			LogHandler::info(_TAG, "Connected to: %s", WiFi.SSID().c_str());
			LogHandler::info(_TAG, "IP Address: %s", SettingsHandler::currentIP);
			if (wifiStatus_callback)
				wifiStatus_callback(WiFiStatus::IP, WiFiReason::UNKNOWN);
			//SettingsHandler::printWebAddress(SettingsHandler::currentIP);
			break;
		case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
		{
			// Read the reason FIRST and always record it: previously the log
			// printed a stale lastReason (set by an earlier event) and the
			// BEACON/HANDSHAKE/AUTH_EXPIRE branches never updated it, so the
			// actual cause of a WiFi drop - the prime suspect for "network
			// dead until power-cycle" - was silently wrong or missing.
			// Diagnostic only: reconnection behavior below is unchanged.
			uint8_t reason = info.wifi_sta_disconnected.reason;
			lastReason = reason;
			LogHandler::warning(_TAG, "Disconnected from station (reason %u), attempting reconnection", reason);
			if (reason == WIFI_REASON_NO_AP_FOUND)
			{
				LogHandler::info(_TAG, "WIFI_REASON_NO_AP_FOUND");
			}
			else if (reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_CONNECTION_FAIL)
			{
				LogHandler::info(_TAG, "WIFI_REASON_AUTH_FAIL or WIFI_REASON_CONNECTION_FAIL");
			}
			else if (reason == WIFI_REASON_BEACON_TIMEOUT || reason == WIFI_REASON_HANDSHAKE_TIMEOUT)
			{
				LogHandler::info(_TAG, "WIFI_REASON_BEACON_TIMEOUT or WIFI_REASON_HANDSHAKE_TIMEOUT");
			}
			else if (reason == WIFI_REASON_AUTH_EXPIRE)
			{
				LogHandler::info(_TAG, "WIFI_REASON_AUTH_EXPIRE");
			}
			else
			{
				LogHandler::info(_TAG, "Other disconnect reason %u", reason);
			}
			WiFi.reconnect();
			break;
		}
		case ARDUINO_EVENT_WIFI_STA_STOP:
			LogHandler::error(_TAG, "Station Mode Stopped: %u", info.wifi_sta_disconnected.reason);
			if (lastReason == WIFI_REASON_NO_AP_FOUND)
			{
				LogHandler::info(_TAG, "WIFI_REASON_NO_AP_FOUND");
				if (wifiStatus_callback)
					wifiStatus_callback(WiFiStatus::DISCONNECTED, WiFiReason::NO_AP);
			}
			else if (lastReason == WIFI_REASON_AUTH_FAIL || lastReason == WIFI_REASON_CONNECTION_FAIL)
			{
				if (wifiStatus_callback)
					wifiStatus_callback(WiFiStatus::DISCONNECTED, WiFiReason::AUTH);
			}
			else
			{
				if (wifiStatus_callback)
					wifiStatus_callback(WiFiStatus::DISCONNECTED, WiFiReason::UNKNOWN);
			}
			lastReason = 0;
			break;
		case ARDUINO_EVENT_WPS_ER_SUCCESS:
			LogHandler::info(_TAG, "WPS Successfull, stopping WPS and connecting to: %s", WiFi.SSID().c_str());
			WiFi.begin();
			break;
		case ARDUINO_EVENT_WPS_ER_FAILED:
			LogHandler::error(_TAG, "WPS Failed, retrying");
			WiFi.reconnect();
			break;
		case ARDUINO_EVENT_WPS_ER_TIMEOUT:
			LogHandler::error(_TAG, "WPS Timedout, retrying");
			WiFi.reconnect();
			break;
		case ARDUINO_EVENT_WPS_ER_PIN:
			LogHandler::debug(_TAG, "ARDUINO_EVENT_WPS_ER_PIN");
			break;
		case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
			LogHandler::debug(_TAG, "ARDUINO_EVENT_WIFI_AP_STACONNECTED");
			if (wifiStatus_callback)
				wifiStatus_callback(WiFiStatus::CONNECTED, WiFiReason::AP_MODE);
			// if(_apMode)
			// {
			//   if(_bleHandler)
			//     _bleHandler->stop(); // If a client connects to the ap stop the BLE to save memory.
			//   if(_btHandler)
			//     _btHandler->stop();
			// }
			break;
		case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
			LogHandler::debug(_TAG, "ARDUINO_EVENT_WIFI_AP_STADISCONNECTED");
			if (wifiStatus_callback)
				wifiStatus_callback(WiFiStatus::DISCONNECTED, WiFiReason::AP_MODE);
			if (_apMode)
			{
				// _bleHandler->setup(); //Didnt get called for some reason. No time to debug. Just restart the esp.
			}
			break;
		default:
			break;
		}
	}

	bool startAp(const char* hostname, const char* ssid, const char* pass, const uint8_t& channel, const bool& hidden, const char* ip, const char* subnet, const char* gateway)
	{
		// WiFi.disconnect(true, true);
		LogHandler::info(TagHandler::WifiHandler, "Starting in APMode: SSID: %s, Hidden: %u, Channel: %u, IP: %s, Subnet: %s, Gateway: %s", ssid, hidden, channel, ip, subnet, gateway);
		// LogHandler::info(TagHandler::WifiHandler, "Password: %s", pass);
		WiFi.mode(WIFI_AP);
		WiFi.setHostname(hostname);

		WiFi.softAP(ssid, pass, channel, hidden, 1);
		printMac();
		delay(100);
		if (onApEventID != 0)
			WiFi.removeEvent(onApEventID);
		onApEventID = WiFi.onEvent([this](arduino_event_id_t event, arduino_event_info_t info)
								   { this->WiFiEvent(event, info); });
		IPAddress ip_;
		ip_.fromString(ip);
		IPAddress subnet_;
		subnet_.fromString(subnet);
		IPAddress gateway_;
		gateway_.fromString(ip);
		if (!WiFi.softAPConfig(ip_, gateway_, subnet_))
		{
			LogHandler::error(_TAG, "AP Mode Failed to configure");
			return false;
		}
		_apMode = true;
		LogHandler::info(TagHandler::WifiHandler, "APMode started");
		return true;
	}
	void setWiFiStatusCallback(std::function<void(WiFiStatus, WiFiReason)> f)
	{
		wifiStatus_callback = f == nullptr ? 0 : f;
	}
	static void disable()
	{
		LogHandler::info(TagHandler::WifiHandler, "Disable WiFi");
		WiFi.disconnect(true, true);
		WiFi.mode(WIFI_OFF);
		esp_err_t disable = esp_wifi_deinit();
		if (disable != ESP_OK)
		{
			LogHandler::error(TagHandler::WifiHandler, "Disable fail: %s", esp_err_to_name(disable));
		}
	};

private:
	std::function<void(WiFiStatus, WiFiReason)> wifiStatus_callback;
	const char *_TAG = TagHandler::WifiHandler;
	SettingsFactory *m_settingsFactory;
	int connectTimeOut = 10000;
	int onApEventID = 0;
	static int8_t _rssi;
	static bool _apMode;
	uint8_t lastReason;
	//  String translateEncryptionType(wifi_auth_mode_t encryptionType) {
	//    switch (encryptionType) {
	//      case (WIFI_AUTH_OPEN):
	//        return "Open";
	//      case (WIFI_AUTH_WEP):
	//        return "WEP";
	//      case (WIFI_AUTH_WPA_PSK):
	//        return "WPA_PSK";
	//      case (WIFI_AUTH_WPA2_PSK):
	//        return "WPA2_PSK";
	//      case (WIFI_AUTH_WPA_WPA2_PSK):
	//        return "WPA_WPA2_PSK";
	//      case (WIFI_AUTH_WPA2_ENTERPRISE):
	//        return "WPA2_ENTERPRISE";
	//    }
	//  }
	void printMac()
	{
    	//char macAddress[18] = {0};
		#ifdef ESP_ARDUINO3
        //strlcpy(macAddress, Network.macAddress().c_str(), sizeof(macAddress));
		LogHandler::info(_TAG, "Mac: %s", Network.macAddress().c_str());
		#else
        //strlcpy(macTemp, WiFi.macAddress().c_str(), sizeof(macTemp));
		LogHandler::info(_TAG, "Mac: %s", WiFi.macAddress().c_str());
		#endif
	}
	wifi_band_mode_t toWiFiBandMode(WifiBand band)
	{
		switch(band)
		{
			case WifiBand::AUTO:
				return wifi_band_mode_t::WIFI_BAND_MODE_AUTO;
			case WifiBand::MODE24ghz:
				return wifi_band_mode_t::WIFI_BAND_MODE_2G_ONLY;
#if SOC_WIFI_SUPPORT_5G
			case WifiBand::MODE5ghz:
				return wifi_band_mode_t::WIFI_BAND_MODE_5G_ONLY;
#endif
#if SOC_WIFI_SUPPORT_6G
			case WifiMode::MODE6ghz:
				return wifi_band_mode_t::WIFI_BAND_MODE_6G_ONLY;
#endif
		}
		return wifi_band_mode_t::WIFI_BAND_MODE_AUTO;
	}
};
bool WifiHandler::_apMode = false;