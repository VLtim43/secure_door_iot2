# Firmware serial commands

After building and flashing the firmware, open the USB serial monitor from this
directory (replace the port with your device):

```bash
idf.py -p /dev/ttyUSB0 monitor
```

Type commands at the `door>` prompt and press Enter:

- `help`: list available commands.
- `sync`: start/cancel pairing, like a single button click.
- `reset_door_sync`: clear the local synced flag and RFID cache, like triple-clicking the button.
- `clear_cache`: clear only the local RFID cache; keep pairing and cloud records.
  This does not delete the backend owner, TOTP setup, or access settings.
- `wifi_set "SSID" "password"`: save a 2.4 GHz network in NVS and restart.
  Omit the password for an open network. The USB terminal echoes the command.
- `wifi_offline`: disconnect Wi-Fi for 30 seconds, then reconnect.

Pairing alone does not create an RFID cache. Each card approved online by a
single-step RFID grant is saved in flash; the `C` icon appears after the first
successful save. Paired doors check these saved UIDs if Wi-Fi is unavailable.
Denied cards and multi-step/TOTP grants are not cached. Triple-click clears it.
Previously stored backend snapshots are ignored by this firmware.

USB-configured credentials take precedence over `main/secrets.h` and survive a
normal reflash or pairing reset. Exit the monitor with Ctrl+].

To also clear cloud ownership, run the separate script from the repository root:

```bash
bash terraform/scripts/reset_door_sync.sh
```

The script asks for confirmation, deletes cloud sync, owner, and access attempts,
preserves RFID UID records, and sends a local reset to a connected ESP32. If the
door was offline, use `reset_door_sync` on USB or triple-click to clear it.

## Multi-step access

RFID always starts an attempt. The backend snapshots the saved access policy and
returns `grant`, `deny`, or `next` on the existing `decision` topic. TOTP prompts
show the current method number and total. Enter six digits with the IR remote,
press **OK** to submit, **Star** to erase a digit, or **Hash** to cancel.

Each interactive step expires after at most 30 seconds, and the entire attempt
is capped at two minutes. Losing Wi-Fi/MQTT ends the local attempt. Duplicate
prompts cannot extend deadlines. Only a correlated final grant opens the servo.
PIN and other unknown methods fail closed until implemented.

Deploy the matching backend and Terraform configuration and flash this firmware
together: older firmware expects the legacy `yes`/`no` decisions and is not
compatible with the new `grant`/`deny`/`next` protocol.
