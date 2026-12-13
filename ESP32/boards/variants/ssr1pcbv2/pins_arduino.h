#ifndef Pins_Arduino_h
#define Pins_Arduino_h

#include <stdint.h>

#include "soc/soc_caps.h"

// SSR1PCB V2.0 (Millibyte) - ESP32-S3-WROOM-1-N4, native USB CDC, no PSRAM.
// GPIO numbers come from the V2.0 netlist (Netlist_SCore_SR1_2026-09-29).
// The full board pinout table lives with PinMapSSR1PCBV2 in lib/pinMap.h.

#define USB_VID 0x303a
#define USB_PID 0x1001

// UART0 - test pads only, the board has no USB-UART bridge.
static const uint8_t TX = 43;
static const uint8_t RX = 44;

// Display connector (SH1.0 4-pin: GND, 3V3, SDA, SCL), 4k7 pull-ups on board.
static const uint8_t SDA = 4;
static const uint8_t SCL = 5;

// MT6701 SSI encoder on the default SPI bus. The sensor only drives DATA, so
// MOSI is parked on GPIO42, which is not connected to anything on this board.
static const uint8_t SS = 39;    // SSI_CSN
static const uint8_t MOSI = 42;  // not connected
static const uint8_t MISO = 41;  // SSI_DATA
static const uint8_t SCK = 40;   // SSI_CLK

// STAT LED (green, active high through 2k).
static const uint8_t LED_BUILTIN = 1;
#define BUILTIN_LED LED_BUILTIN
#define LED_BUILTIN LED_BUILTIN

static const uint8_t A0 = 1;
static const uint8_t A1 = 2;
static const uint8_t A2 = 3;
static const uint8_t A3 = 4;
static const uint8_t A4 = 5;
static const uint8_t A5 = 6;
static const uint8_t A6 = 7;
static const uint8_t A7 = 8;
static const uint8_t A8 = 9;
static const uint8_t A9 = 10;
static const uint8_t A10 = 11;
static const uint8_t A11 = 12;
static const uint8_t A12 = 13;
static const uint8_t A13 = 14;
static const uint8_t A14 = 15;
static const uint8_t A15 = 16;
static const uint8_t A16 = 17;
static const uint8_t A17 = 18;
static const uint8_t A18 = 19;
static const uint8_t A19 = 20;

static const uint8_t T1 = 1;
static const uint8_t T2 = 2;
static const uint8_t T3 = 3;
static const uint8_t T4 = 4;
static const uint8_t T5 = 5;
static const uint8_t T6 = 6;
static const uint8_t T7 = 7;
static const uint8_t T8 = 8;
static const uint8_t T9 = 9;
static const uint8_t T10 = 10;
static const uint8_t T11 = 11;
static const uint8_t T12 = 12;
static const uint8_t T13 = 13;
static const uint8_t T14 = 14;

#endif /* Pins_Arduino_h */
