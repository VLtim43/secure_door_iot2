# Firmware serial commands

After building and flashing the firmware, open the USB serial monitor from this
directory (replace the port with your device):

```bash
idf.py -p /dev/ttyUSB0 monitor
```

Type commands at the `door>` prompt and press Enter:

- `help`: list available commands.
- `sync`: start/cancel pairing, like a single button click.
- `reset_door_sync`: clear local pairing and RFID cache, like triple-clicking.
- `clear_cache`: clear only the local RFID cache; keep pairing and cloud records.
- `wifi_set "SSID" "password"`: save a 2.4 GHz network in NVS and restart.
  Omit the password for an open network. The USB terminal echoes the command.
- `wifi_offline`: disconnect Wi-Fi for 30 seconds, then reconnect.

| OLED icon | Meaning |
| --- | --- |
| `P` | Paired |
| `A` | AWS MQTT ready |
| `C` | At least one RFID-only online grant saved locally |

Offline access matches cached UIDs only while Wi-Fi is disconnected. It cannot
check TOTP or later cloud revocations.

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

| IR input | Enrollment and access |
| --- | --- |
| Sixth digit | Auto-submit |
| `*` | Clear input |
| `#` | Cancel code entry or access attempt |

Online access starts with RFID. Only a matching final grant opens the servo.
Each interactive step has up to 30 seconds; the whole attempt has up to two minutes.

Deploy the matching backend and Terraform configuration and flash this firmware
together: older firmware expects the legacy `yes`/`no` decisions and is not
compatible with the new `grant`/`deny`/`next` protocol.
