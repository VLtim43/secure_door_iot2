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
    API["API Gateway"]

    ESP -->|Cache| ESP
    ESP -->|MQTTS| IOT
    IOT <--> LAMBDA
    LAMBDA <--> DB
    APP -->|HTTPS| API
    API --> LAMBDA
```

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

## BLE door pairing flow

```mermaid
sequenceDiagram
    participant App as Flutter App
    participant ESP as ESP32
    participant Backend
    Note over ESP: Double-click starts two-minute BLE pairing mode
    ESP-->>App: Advertise SecureDoor
    Note over App: Generate key pair and keep private key
    App->>ESP: Connect and send public key over BLE
    ESP->>Backend: Forward public key over authenticated IoT
    Note over Backend: Save pending app-to-door link
    Backend-->>App: Send one-time challenge over HTTPS
    App->>Backend: Sign challenge and return signature
    Note over Backend: Verify signature and confirm link
    Backend-->>App: Door added
```

Only BLE advertising and the blinking LED are implemented. BLE data exchange
and backend door claiming are not implemented yet. Existing `core/sdkconfig`
files with Bluetooth disabled must enable Bluetooth and NimBLE in ESP-IDF
menuconfig; `core/sdkconfig.defaults` applies to fresh configurations.

## Debug button

| Clicks | Action |
| --- | --- |
| 1 | Request door open |
| 2 | Blink blue and advertise BLE for two minutes |
| Hold | |

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Allowed card UIDs |
| `secure-door-01-pairings` | `device_id` | Pending or confirmed device, door, shared key; pending entries expire after 2 minutes |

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
