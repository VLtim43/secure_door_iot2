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
| AWS Lambda | One Go backend for RFID events and app HTTP requests | Build ZIP with `backend/build.sh`; Terraform deploys it in `terraform/aws_lambda.tf` |
| Lambda Function URL | Public HTTPS endpoint for the Flutter app | Terraform attaches it to the Lambda in `terraform/aws_lambda.tf` |
| DynamoDB | Allowed RFID cards, TOTP pairings, door sync windows, and door owners | Terraform creates on-demand tables in `terraform/aws_dynamodb.tf`, `terraform/aws_pairings.tf`, and `terraform/aws_door_sync.tf` |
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

The ESP32 displays the code and sends it over AWS IoT. MQTT queueing does not
guarantee backend delivery. Lambda stores a pending two-minute sync window for
the configured door. Cancellation or expiry ends the window.

`POST /sync/accept` takes a JSON body with `code` (the eight-character OLED code)
and `public_key` (a P-256 public key in standard padded Base64 of SPKI DER, with
no PEM headers). Success returns `{"status":"accepted","door_id":"secure-door-01"}`.
A malformed code or key returns `400`. An incorrect code, an expired, cancelled,
or accepted sync window, or an already owned door returns `409`.

Only the first successful request can register an owner. The endpoint is ready
for an HTTP client; Flutter code entry and the signed challenge are still
pending. Until the challenge is added, acceptance records the submitted key
without verifying possession of its private key. Door sync remains separate
from TOTP secret sync.

## TOTP secret sync flow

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
| Hold | |

## MQTT topics

| Topic | Sender → receiver | Purpose |
| --- | --- | --- |
| `doors/<door>/card-read` | ESP32 → Lambda | Request RFID decision with a `request_id` |
| `doors/<door>/decision` | Lambda → ESP32 | Return `yes` or `no` for the matching `request_id` |
| `doors/<door>/pairing` | Lambda → ESP32 | Display the TOTP-sync secret |
| `doors/<door>/pairing-status` | Lambda → ESP32 | Confirm TOTP sync on the OLED |
| `doors/<door>/sync` | ESP32 → Lambda | Announce or cancel the temporary door sync code |

The IoT rules add `event_type: "mqtt-iot"` and derive `mqtt_route`
(`"card-read"` or `"sync"`) from the MQTT topic before invoking Lambda.

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Allowed card UIDs |
| `secure-door-01-pairings` | `device_id` | Pending or confirmed device, door, shared key; pending entries expire after 2 minutes |
| `secure-door-01-door-sync` | `door` | Temporary sync code, pending/cancelled/accepted status, and expiry |
| `secure-door-01-owners` | `door` | First accepted owner public key; no TTL |

Names use the configured `<thing_name>` prefix. After deploying, add the initial card:

```bash
aws dynamodb put-item --region us-east-1 \
  --table-name secure-door-01-allowed-cards \
  --item '{"RFID_UID":{"S":"21 B2 D6 06"}}'
```

The Lambda returns `yes` when a UID exists and `no` otherwise. A DynamoDB
lookup error does not grant access.

## Pairing HTTP trigger

Build the Lambda with `backend/build.sh`, apply Terraform, then get its
public URL with `terraform -chdir=terraform output -raw pairing_url`.
Send a request without AWS credentials:

```bash
DEVICE_ID="$(openssl rand -hex 16)"
curl -X POST "$(terraform -chdir=terraform output -raw pairing_url)" \
  -H 'Content-Type: application/json' \
  -d "{\"device_id\":\"$DEVICE_ID\"}"
```

After reading the code on the door, confirm with `POST /confirm` and
`{"device_id":"...","code":"..."}`. To void a pending code, send
`POST /cancel` with `{"device_id":"..."}`. Anyone with the URL can trigger a pairing
QR; this needs access control before using shared keys for door access.
To replace a confirmed key, `POST /unpair` with its `device_id` and saved `code`,
then start pairing again.
The response confirms publication to AWS IoT, not delivery to ESP32. After
flashing the updated firmware, ESP32 subscribes to the `pairing` topic and
shows the received code as a QR for 30 seconds. IR RIGHT shows the text code;
IR LEFT returns to QR. The current 10-character key is for demonstration only,
not a strong long-term shared secret. After confirmation, Lambda publishes a
pairing status message; ESP32 shows "Device synced" when its code matches.
