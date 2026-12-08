![ESP32](https://img.shields.io/badge/ESP32-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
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
    Note over ESP: Double-click shows a one-time code for two minutes
    ESP->>Backend: Announce code over authenticated AWS IoT
    Note over App: Enter code and generate key pair
    App->>Backend: POST /sync/accept with code and public key
    Note over Backend: Accept the pending sync and save the owner key atomically
    Backend-->>App: 200 Accepted with door ID
```

**Current client:** `curl` or another HTTP client. Flutter code entry and the signed challenge are pending.

## TOTP secret sync flow (legacy)

Go no longer serves these routes.

```mermaid
sequenceDiagram
    participant App as Flutter App
    participant Backend
    App->>Backend: POST / (device_id)
    Note over Backend: Save pending key and send to ESP32
    Backend-->>App: 202 Request sent
    Note over App: Enter code shown on ESP32
    App->>Backend: POST /confirm (device_id, code)
    Note over Backend: Verify key, save it and notify ESP32
    Backend-->>App: 200 Synced
```

## Debug button

| Clicks | Action |
| --- | --- |
| 1 | Request door open |
| 2 | Show a large door sync code and blink cyan for two minutes; double-click again to cancel |
| Hold | No action |

## MQTT topics

| Topic | Sender → receiver | Purpose |
| --- | --- | --- |
| `doors/<door>/card-read` | ESP32 → Lambda | Request RFID decision with a `request_id` |
| `doors/<door>/decision` | Lambda → ESP32 | Return `yes` for an allowed UID or `no` for an unknown UID; a lookup error sends no decision |
| `doors/<door>/sync` | ESP32 → Lambda | `start` or `cancel` with `code`, `issued_at`, and `expires_at` |
| `doors/<door>/pairing` | IoT Core → ESP32 | Legacy TOTP display subscription; Go no longer publishes |
| `doors/<door>/pairing-status` | IoT Core → ESP32 | Legacy TOTP confirmation subscription; Go no longer publishes |

The IoT rules add `event_type: "mqtt-iot"` and derive `mqtt_route`
(`"card-read"` or `"sync"`) from the MQTT topic before invoking Lambda.

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Allowed card UIDs |
| `secure-door-01-door-sync` | `door` | `code`, `status` (`pending`, `cancelled`, `accepted`), `issued_at`, `expires_at` (TTL) |
| `secure-door-01-owners` | `door` | First accepted owner public key; no TTL |
| `secure-door-01-pairings` | `device_id` | Legacy TOTP table; unused by the current Go backend |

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
| `POST /sync/accept` | `code`: eight-character OLED code; `public_key`: P-256 SPKI DER in standard padded Base64, no PEM headers | `200`: `{"status":"accepted","door_id":"secure-door-01"}`; `400`: malformed input; `409`: wrong code, unavailable window, or existing owner |
