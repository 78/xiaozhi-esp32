#ifndef CANDIS_USB_CONSOLE_H
#define CANDIS_USB_CONSOLE_H

#include <esp_err.h>
#include <stdint.h>

// Install the board-lifetime OTG CDC application console and ROM-download
// handover. Called during board construction, before starting other peripherals.
esp_err_t InitializeUsbConsole();

// Changes when a host terminal asserts DTR and can receive logs.
uint32_t CandisUsbConsoleOpenCount();

#endif  // CANDIS_USB_CONSOLE_H
