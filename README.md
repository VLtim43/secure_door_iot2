![ESP32](https://img.shields.io/badge/ESP32-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![C](https://img.shields.io/badge/C-A8B9CC?style=for-the-badge&logo=c&logoColor=white)
![Go](https://img.shields.io/badge/Go-00ADD8?style=for-the-badge&logo=go&logoColor=white)
![Terraform](https://img.shields.io/badge/Terraform-844FBA?style=for-the-badge&logo=terraform&logoColor=white)
![Flutter](https://img.shields.io/badge/Flutter-02569B?style=for-the-badge&logo=flutter&logoColor=white)
![AWS](https://img.shields.io/badge/AWS-FF9900?style=for-the-badge)

```mermaid
flowchart LR
    ESP["ESP32"]
    APP["Flutter App"]
    IOT["IoT Core"]
    LAMBDA["Lambda (Backend)"]
    DB["DynamoDB (Storage)"]
    URL["Lambda Function URL"]

    ESP -->|Cache| ESP
    ESP -->|MQTTS| IOT
    IOT <--> LAMBDA
    LAMBDA <--> DB
    APP -->|HTTPS| URL
    URL --> LAMBDA
```

## AWS services

| Service | Purpose | Provisioning |
| --- | --- | --- |
| AWS IoT Core | Authenticated ESP32 MQTT, topics, RFID and door sync rules | Terraform creates the Thing, certificate, policy, and topic rules in `terraform/aws_iot.tf` and `terraform/aws_lambda.tf` |
| AWS Lambda | One Go backend for RFID decisions and door sync | `backend/build.sh`, `terraform/aws_lambda.tf` |
| Lambda Function URL | Public HTTPS endpoint for door sync | `terraform/aws_lambda.tf` |
| DynamoDB | RFID allowlist, door sync windows, and owner keys | `terraform/aws_dynamodb.tf`, `terraform/aws_door_sync.tf` |
| IAM | Limits Lambda and ESP32 permissions; allows IoT to invoke Lambda | Terraform defines roles, policies, and invocation permissions in `terraform/aws_lambda.tf` and `terraform/aws_iot.tf` |

## Door sync over Wi-Fi and AWS IoT

```mermaid
sequenceDiagram
    participant ESP as ESP32
    participant App as Flutter App
    participant Backend
    Note over ESP: Unsynced until double-click shows a one-time code for two minutes
    ESP->>Backend: Announce code over authenticated AWS IoT
    Note over App: Enter code and generate key pair
    App->>Backend: POST /sync/accept with code and public key
    Note over Backend: Accept the pending sync and save the owner key atomically
    Backend->>ESP: MQTT sync-status: accepted with matching code
    Backend-->>App: 200 Accepted with door ID
```

**Clients:** Flutter's **Pair Device** screen or `curl`. Flutter saves the owner key locally and uses it to sign TOTP setup requests.

ESP32 saves accepted state in NVS after the matching MQTT confirmation.
Current firmware builds only the sync flow; RFID and servo component sources
remain, but card scanning and debug door opening are not started. The door
sync code is shown as text.

## Debug button

| Clicks | Action |
| --- | --- |
| 1 | Start sync when unsynced; cancel sync when syncing |
| 2 | Open the servo locally for debugging; no backend approval |
| 3 | Clear local sync status; manually remove backend owner before resync |
| Hold | No action |

## MQTT topics

| Topic | Sender → receiver | Purpose |
| --- | --- | --- |
| `doors/<door>/card-read` | ESP32 → Lambda | Existing backend RFID route; not used by current sync-only firmware build |
| `doors/<door>/decision` | Lambda → ESP32 | Existing backend RFID decision route; not subscribed by current firmware build |
| `doors/<door>/sync` | ESP32 → Lambda | `start` or `cancel` with `code`, `issued_at`, and `expires_at` |
| `doors/<door>/sync-status` | Lambda → ESP32 | `accepted` with matching `code` after owner saved |
| `doors/<door>/totp-setup` | Lambda → ESP32 | Eight-character Base32 `secret` and Unix `expires_at` for the setup display |

The IoT rules add `event_type: "mqtt-iot"` and derive `mqtt_route`
(`"card-read"` or `"sync"`) from the MQTT topic before invoking Lambda.

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Card UIDs with `status`: `active` or `revoked`; only `active` grants access |
| `secure-door-01-door-sync` | `door` | `code`, `status` (`pending`, `cancelled`, `accepted`), `issued_at`, `expires_at` (TTL) |
| `secure-door-01-owners` | `door` | Owner public key and optional TOTP secret; no TTL |
| `secure-door-01-pairings` | `device_id` | Legacy unused table; retained to avoid destroying existing data |

Current test cards:

- `21 B2 D6 06` — active
- `89 9A 8B 06` — revoked

Names use the configured `<thing_name>` prefix. After deploying, add the initial card:

```bash
aws dynamodb put-item --region us-east-1 \
  --table-name secure-door-01-allowed-cards \
  --item '{"RFID_UID":{"S":"21 B2 D6 06"}}'
```

## HTTP routes

Function URL: `terraform -chdir=terraform output -raw pairing_url`

| Route | JSON body | Responses |
| --- | --- | --- |
| `POST /sync/accept` | `code`: one-character OLED code; `public_key`: P-256 SPKI DER in standard padded Base64, no PEM headers | `200`: `{"status":"accepted","door_id":"secure-door-01"}`; `400`: malformed input; `409`: wrong code, unavailable window, or existing owner; `502`: owner saved but MQTT notification failed |

## TOTP setup

1. `POST /totp/setup` with `issued_at` (Unix seconds) and `signature` (Base64 ASN.1 ECDSA signature). Sign the SHA-256 digest of `totp/setup\n<door ID>\n<issued_at>` with the paired private key, using LF separators and no trailing newline.
2. On `202`, the backend has queued the secret for the ESP32. Scan the QR or press IR Left to show the eight characters for manual entry. IR Right returns to QR.
3. Flutter Base32-decodes the secret and sends its first six-digit code to `POST /totp/confirm` with `{"code":"123456"}`. A valid code marks the owner record `totp_confirmed` and tells the ESP32 to clear the setup screen. Later codes are generated offline with HMAC-SHA1 and a 30-second step.
4. `POST /totp/verify` checks a code without confirming enrollment or opening the door.

## TODO

- Complete app/curl ↔ backend ↔ ESP32 sync flow, including private-key challenge proof.
- Restore RFID access flow after sync.
- Define device lifecycle: heartbeat/offline status, reset, inactivity expiry, and resync behavior.
