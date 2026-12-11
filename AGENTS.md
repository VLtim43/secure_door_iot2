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

- **Door pairing:** The button shows a text code; Flutter or curl submits it with a P-256 public key to `/sync/accept`. Lambda stores the owner in DynamoDB and confirms over MQTT. ESP32 saves its synced flag in NVS. Triple-click or the serial `reset_door_sync` command clears that local flag; `terraform/scripts/reset_door_sync.sh` separately clears the backend sync window and owner. Serial `sync` starts/cancels pairing like single-click; `help` lists commands.
- **TOTP:** The paired app signs the setup request. Lambda sends an eight-character Base32 secret to ESP32. OLED shows QR first; IR Left shows large text, Right returns to QR. Android scans or accepts manual entry; Linux uses manual entry. The app sends its first six-digit code to `/totp/confirm`; Lambda records confirmation and tells ESP32 to clear the display. Later codes run offline on a 30-second HMAC-SHA1 timer.
- **Access:** When synced, ESP32 sends UID and request ID. Lambda checks the active card and snapshots the saved policy. It replies `grant`, `deny`, or `next` with method, step/total, and absolute expiry. RFID is always first; optional confirmed TOTP is supported. ESP32 submits six IR digits with OK, erases with Star, and cancels with Hash. Each step has up to 30 seconds; the whole attempt has a two-minute limit. Duplicate prompts never restart timers. Only a matching final grant opens the servo.
- **Access settings:** Flutter saves an owner-signed, ordered policy on the DynamoDB owner record. Unsupported methods (including PIN until enrollment and verification exist) cannot be newly saved; existing unsupported policies fail closed. Debug app builds use in-memory demo data rather than the backend.

MQTT topics are scoped as `doors/<door>/…`. ESP32 publishes `sync`, `card-read`, and `access-response`; Lambda publishes `sync-status`, `decision`, and `totp-setup`. Correlate replies with the active sync window or access request. The `door-sync` table stores temporary windows; `owners` stores the public key, TOTP setup state, and access policy; `allowed-cards` stores UID status; `access-attempts` stores one record per door/request ID with final outcomes and seven-day TTL retention. A scheduled Lambda invocation finalizes unattended timeouts every minute; authorization checks expiry immediately, not via TTL.

## Next work

1. **More methods:** Add owner-authenticated PIN setup with secure storage and guess limiting, then a backend verifier and ESP32 input handler. The step sequence and attempt storage are already generic; unsupported methods must never be skipped.
2. **Activity:** Attempts already record timestamps and final authentication outcomes. Report servo opening separately over MQTT under the same ID; a grant is not proof that the servo opened. Actual door position would need a sensor. Fetch recent attempts from an owner-authenticated endpoint for Flutter Activity.

## Working conventions

- Keep changes small. Follow existing folders, use names that describe the action, and add one-line comments for major functions or flow steps.
- Keep OLED/LED state in the controller task. Hardware and MQTT callbacks hand off events; avoid blocking the controller while waiting for replies.
- Do not add tests unless requested. Run `idf.py build` from `core/`, `go build ./...` from `backend/`, or `flutter analyze` from `app/` as relevant.
- From the repo root, deploy with `bash backend/build.sh` then `terraform -chdir=terraform apply`. Get the current URL with `terraform -chdir=terraform output -raw pairing_url`; override the app default with `flutter run --dart-define=PAIRING_URL=<url>`.
- For a fresh pairing demo, triple-click resets ESP32 NVS only. Use the reset script separately for the cloud records; deleting the owner also removes its TOTP and access settings.
