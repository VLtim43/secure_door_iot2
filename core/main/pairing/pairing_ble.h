#pragma once

// Initialize the BLE host without advertising until pairing mode starts.
void pairing_ble_init(void);

// Start or extend a two-minute discoverable BLE window.
void pairing_ble_start(void);

// Update the pairing LED and stop advertising when the window expires.
void pairing_ble_tick(void);
