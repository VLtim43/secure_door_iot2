# Secure Door IoT

University demo. `core/` is ESP-IDF firmware, `backend/` is Go Lambda, `terraform/` provisions AWS, and `app/` is Flutter (Android and Linux). ESP32 talks to AWS IoT over MQTT; Flutter talks to the Lambda Function URL over HTTPS.

## Where to look

| Area | Entry point |
| --- | --- |
| Firmware | `core/main/main.c` starts hardware and networking. `core/main/controller/controller.c` handles queued events, deadlines, and display feedback. Hardware drivers live under `core/main/components/`. |
| Backend | `backend/src/events/eventHandler.go` dispatches HTTP and AWS IoT events. HTTP handlers are under `backend/src/events/http/`, MQTT handlers under `backend/src/events/iot/`, and storage under `backend/src/dynamodb/`. |
| Flutter | `app/lib/app_shell.dart` switches between pairing and paired screens. `app/lib/door_api.dart` handles HTTPS requests and owner signatures. Screens live under `app/lib/pages/`. |
| AWS | `terraform/aws_iot.tf` defines device permissions; `terraform/aws_lambda.tf` wires Lambda, the Function URL, and IoT rules. |

## Current flows

- **Door pairing:** The button shows a text code; Flutter or curl submits it with a P-256 public key to `/sync/accept`. Lambda stores the owner in DynamoDB and confirms over MQTT. ESP32 saves its synced flag in NVS. Triple-click clears that local flag; `scripts/reset_door_sync.sh` separately clears the backend sync window and owner.
- **TOTP:** The paired app signs the setup request. Lambda sends an eight-character Base32 secret to ESP32. OLED shows QR first; IR Left shows large text, Right returns to QR. Android scans or accepts manual entry; Linux uses manual entry. The app sends its first six-digit code to `/totp/confirm`; Lambda records confirmation and tells ESP32 to clear the display. Later codes run offline on a 30-second HMAC-SHA1 timer.
- **RFID:** When synced, ESP32 sends UID and request ID. Lambda returns `yes` only for `active` cards; revoked or missing cards return `no`. A matching approval currently opens the servo.
- **Access settings:** Flutter saves an owner-signed, ordered policy on the DynamoDB owner record. RFID is always first; TOTP and numeric PIN are optional. The saved policy is not enforced yet.

MQTT topics are scoped as `doors/<door>/…`. ESP32 publishes `sync` and `card-read`; Lambda publishes `sync-status`, `decision`, and `totp-setup`. Correlate replies with the active sync window or RFID request. The `door-sync` table stores temporary windows; `owners` stores the public key, TOTP setup state, and access policy; `allowed-cards` stores UID status. The legacy `pairings` table is unused.

## Next work

1. **Multi-step access:** Use the RFID request ID for the whole attempt. Read the saved policy once at the start. Backend returns a denial, final grant, or next step with a deadline. ESP32 collects IR digits and submits them with the same ID; timeout ends the attempt and returns to `Ready`. Start with optional TOTP, then add PIN setup and verification.
2. **Activity:** Keep one record per attempt with its timestamp and final outcome. Report servo opening separately over MQTT under the same ID. A servo command records that opening was commanded; actual door position would need a sensor. Fetch recent attempts from an owner-authenticated endpoint for Flutter Activity.

## Working conventions

- Keep changes small. Follow existing folders, use names that describe the action, and add one-line comments for major functions or flow steps.
- Keep OLED/LED state in the controller task. Hardware and MQTT callbacks hand off events; avoid blocking the controller while waiting for replies.
- Do not add tests unless requested. Run `idf.py build` from `core/`, `go build ./...` from `backend/`, or `flutter analyze` from `app/` as relevant.
- From the repo root, deploy with `bash backend/build.sh` then `terraform -chdir=terraform apply`. Get the current URL with `terraform -chdir=terraform output -raw pairing_url`; override the app default with `flutter run --dart-define=PAIRING_URL=<url>`.
- For a fresh pairing demo, triple-click resets ESP32 NVS only. Use the reset script separately for the cloud records; deleting the owner also removes its TOTP and access settings.
