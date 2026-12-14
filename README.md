# Secure Door IoT

![ESP32](https://img.shields.io/badge/ESP32-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![C](https://img.shields.io/badge/C-A8B9CC?style=for-the-badge&logo=c&logoColor=white)
![Go](https://img.shields.io/badge/Go-00ADD8?style=for-the-badge&logo=go&logoColor=white)
![Terraform](https://img.shields.io/badge/Terraform-844FBA?style=for-the-badge&logo=terraform&logoColor=white)
![Flutter](https://img.shields.io/badge/Flutter-02569B?style=for-the-badge&logo=flutter&logoColor=white)
![AWS](https://img.shields.io/badge/AWS-FF9900?style=for-the-badge)

```mermaid
flowchart LR
    ESP["ESP32 with local RFID cache"]
    APP["Flutter App"]
    IOT["IoT Core"]
    LAMBDA["Lambda (Backend)"]
    DB["DynamoDB (Storage)"]

    ESP <-->|MQTT over TLS| IOT
    IOT <--> LAMBDA
    LAMBDA <--> DB
    APP -->|HTTPS / Function URL| LAMBDA
```

## AWS services

| Service | Purpose | Provisioning |
| --- | --- | --- |
| AWS IoT Core | Authenticated ESP32 MQTT, topics, RFID and door sync rules | Terraform creates the Thing, certificate, policy, and topic rules in `terraform/aws_iot.tf` and `terraform/aws_lambda.tf` |
| AWS Lambda | One Go backend for HTTPS, IoT events, and timeout sweeps | `terraform/aws_lambda.tf` |
| Lambda Function URL | HTTPS entry point for Flutter | `terraform/aws_lambda.tf` |
| DynamoDB | Cards, pairing windows, owners, and access attempts | `terraform/aws_dynamodb.tf`, `terraform/aws_door_sync.tf`, `terraform/aws_access_attempts.tf` |
| IAM | Limits Lambda and ESP32 permissions; allows IoT to invoke Lambda | Terraform defines roles, policies, and invocation permissions in `terraform/aws_lambda.tf` and `terraform/aws_iot.tf` |

## Door sync

```mermaid
sequenceDiagram
    participant ESP as ESP32
    participant App as Flutter App
    participant Backend
    Note over ESP: One click starts sync
    ESP->>Backend: Register code over MQTT
    ESP-->>App: User types the displayed code
    App->>Backend: HTTPS code + public key
    Note over Backend: Validate code and save owner
    Backend-->>ESP: MQTT confirmation
    Backend-->>App: HTTP 200
```

## Debug button

| Clicks | Action |
| --- | --- |
| 1 | Start sync when unsynced; cancel sync when syncing |
| 2 | Open the servo locally for debugging; no backend approval |
| 3 | Clear local sync status and local RFID cache |
| Hold | No action |

## MQTT topics

| Topic | Sender → receiver | Purpose |
| --- | --- | --- |
| `doors/<door>/card-read` | ESP32 → Lambda | RFID access request |
| `doors/<door>/decision` | Lambda → ESP32 | `grant`, `deny`, or `next` |
| `doors/<door>/sync` | ESP32 → Lambda | `start` or `cancel` with `code`, `issued_at`, and `expires_at` |
| `doors/<door>/sync-status` | Lambda → ESP32 | `accepted` with matching `code`, or `reset` |
| `doors/<door>/totp-setup` | Lambda → ESP32 | Setup secret or enrollment status |
| `doors/<door>/totp-confirm` | ESP32 → Lambda | First TOTP code during enrollment |
| `doors/<door>/access-response` | ESP32 → Lambda | Submit TOTP or cancel attempt |
| `doors/<door>/servo-opening` | ESP32 → Lambda | Servo open command accepted |

IoT rules add `event_type: "mqtt-iot"` and derive `mqtt_route` from each topic.

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Card UIDs with `status`: `active` or `revoked`; only `active` grants access |
| `secure-door-01-door-sync` | `door` | `code`, `status` (`pending`, `cancelled`, `accepted`), `issued_at`, `expires_at` (TTL) |
| `secure-door-01-owners` | `door` | Owner public key, TOTP enrollment, and access policy |
| `secure-door-01-access-attempts` | `door`, `request_id` | Policy snapshot, result, and opening timestamp; seven-day TTL |

Current test cards:

- `21 B2 D6 06` — active
- `89 9A 8B 06` — revoked

Names use the configured `<thing_name>` prefix. After deploying, add the initial card:

```bash
aws dynamodb put-item --region us-east-1 \
  --table-name secure-door-01-allowed-cards \
  --item '{"RFID_UID":{"S":"21 B2 D6 06"},"status":{"S":"active"}}'
```

## HTTP routes

Function URL: `terraform -chdir=terraform output -raw pairing_url`

All routes use `POST`. Requests require owner-signed `issued_at` and `signature` except `/sync/accept`, `/totp/confirm`, and `/totp/verify`.

| Route | Extra fields | Purpose |
| --- | --- | --- |
| `/sync/accept` | `code`, `public_key` | Pair with the OLED code and a Base64 P-256 SPKI key |
| `/sync/delete` | — | Remove cloud pairing and notify the door |
| `/totp/setup` | — | Show enrollment secret on the door |
| `/totp/ready` | — | Switch the door to IR code entry |
| `/totp/status` | — | Check enrollment state |
| `/totp/confirm` | `code` | Confirm enrollment through the API |
| `/totp/verify` | `code` | Check a code without opening the door |
| `/totp/revoke` | — | Remove TOTP and restore RFID-only policy |
| `/access/settings/read` | — | Read access policy |
| `/access/settings/save` | `methods` | Save RFID-only or RFID + TOTP policy |
| `/access/activity` | — | Read recent attempts |

## TOTP enrollment

1. Request TOTP in Flutter. Scan the OLED QR on Android or use IR Left for manual entry.
2. Flutter calls `/totp/ready`. Enter its six-digit code on the IR remote.
3. The sixth digit submits over MQTT. Lambda confirms enrollment.

## Firmware

From `core/`, build with `idf.py build`, then flash and open the serial monitor:

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

| Command at `door>` | Action |
| --- | --- |
| `help` | List commands |
| `sync` | Start or cancel pairing |
| `reset_door_sync` | Clear local pairing and RFID cache |
| `clear_cache` | Clear only the local RFID cache |
| `wifi_set "SSID" "password"` | Save 2.4 GHz Wi-Fi credentials and restart; omit password for an open network |
| `wifi_offline` | Disconnect Wi-Fi for 30 seconds |

Serial Wi-Fi credentials override `core/main/secrets.h` and survive a normal
reflash or pairing reset. The monitor echoes commands. Exit with **Ctrl+]**.

| OLED icon | Meaning |
| --- | --- |
| `P` | Paired |
| `A` | AWS MQTT ready |
| `C` | At least one card saved after an online RFID-only grant |

Offline access checks cached UIDs only when Wi-Fi is disconnected. It cannot
check TOTP or later cloud revocations.

| IR input | Enrollment and access |
| --- | --- |
| Sixth digit | Auto-submit |
| `*` | Clear digits |
| `#` | Cancel code entry or access attempt |

## Flutter app

Run from `app/`. Add `-d linux` for Linux desktop.

| Mode | Command |
| --- | --- |
| In-memory demo | `flutter run` |
| Live backend | Set `PAIRING_URL=<function-url>` in `app/.env`, then `flutter run --release --dart-define-from-file=.env` |
| Custom backend | `flutter run --release --dart-define=PAIRING_URL=<function-url>` |

`app/.env` is git-ignored. Flutter embeds `PAIRING_URL` in the built app; do not put secrets in it.

| Screen | Purpose |
| --- | --- |
| Pair Device | Enter the OLED code |
| TOTP | Set up and view rotating codes |
| Activity | View recent attempts and servo command timestamps |
| Settings | Configure access policy or delete pairing |
| Restart demo | Reset in-memory demo data |

## Access protocol

An online attempt starts with RFID. The backend reads the policy once and
returns `grant`, `deny`, or `next`. Example `decision` payload:

```json
{"uid":"21 B2 D6 06","request_id":"0123456789abcdef","decision":"next","method":"totp","step":2,"total":2,"timeout_seconds":30,"expires_at":1800000000}
```

| Event | Behavior |
| --- | --- |
| `access-response` | Same request ID, step, and method; `action: submit` includes `code`, `action: cancel` does not |
| Incorrect code or unsupported method | Denies access |
| Duplicate request | Replays the saved result without restarting its deadline |
| Timeout | Up to 30 seconds per step and two minutes per attempt; Lambda sweeps unattended attempts every minute |
| Matching final `grant` | ESP32 requests a servo opening |
| `servo-opening` | Records `opening_commanded_at` once; indicates a servo command, not physical door position |

Activity returns the latest 20 attempts, newest first. Attempt records contain no
entered codes or secrets. DynamoDB TTL handles retention only.

## Backend deployment and reset

Build with `go build ./...` from `backend/`. From the repository root:

```bash
bash backend/build.sh
terraform -chdir=terraform plan
terraform -chdir=terraform apply
```

Use matching firmware; legacy `yes`/`no` decisions are incompatible with
`grant`/`deny`/`next`.

```bash
bash terraform/scripts/reset_door_sync.sh
```

The reset script asks for confirmation, clears cloud pairing and activity, keeps
saved RFID UIDs, and sends a reset to the door. If the door was offline, use
`reset_door_sync` or triple-click to clear its local state.
