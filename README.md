![ESP32](https://img.shields.io/badge/ESP32-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![Flutter](https://img.shields.io/badge/Flutter-02569B?style=for-the-badge&logo=flutter&logoColor=white)
![AWS](https://img.shields.io/badge/AWS-FF9900?style=for-the-badge)

```mermaid
flowchart LR
    ESP["ESP32"]
    APP["Flutter App"]
    CLIENT["HTTP client (curl)"]
    IOT["IoT Core"]
    LAMBDA["Lambda (Backend)"]
    DB["DynamoDB (Storage)"]
    URL["Lambda Function URL"]

    ESP -->|RFID reads and door sync over MQTTS| IOT
    IOT -->|IoT rules| LAMBDA
    LAMBDA -->|Publish RFID decisions| IOT
    IOT -->|RFID decisions over MQTTS| ESP
    LAMBDA -->|Card lookups, sync windows, and owner writes| DB
    CLIENT -->|HTTPS POST /sync/accept| URL
    APP -.->|Door sync UI pending| URL
    URL --> LAMBDA
```

## AWS services

| Service | Purpose | Provisioning |
| --- | --- | --- |
| AWS IoT Core | Authenticated ESP32 MQTT, topics, RFID and door sync rules | Terraform creates the Thing, certificate, policy, and topic rules in `terraform/aws_iot.tf` and `terraform/aws_lambda.tf` |
| AWS Lambda | One Go backend for RFID decisions and door sync | Build ZIP with `backend/build.sh`; Terraform deploys it in `terraform/aws_lambda.tf` |
| Lambda Function URL | Public HTTPS endpoint for door sync, usable with an HTTP client | Terraform attaches it to the Lambda in `terraform/aws_lambda.tf` |
| DynamoDB | Allowed RFID cards, door sync windows, and door owners | Terraform defines these tables in `terraform/aws_dynamodb.tf` and `terraform/aws_door_sync.tf`; the legacy TOTP table remains in `terraform/aws_pairings.tf` |
| IAM | Limits Lambda and ESP32 permissions; allows IoT to invoke Lambda | Terraform defines roles, policies, and invocation permissions in `terraform/aws_lambda.tf` and `terraform/aws_iot.tf` |

## Door sync over Wi-Fi and AWS IoT

```mermaid
sequenceDiagram
    participant ESP as ESP32
    participant Client as HTTP client (curl)
    participant IoT as AWS IoT Core
    participant Backend as Lambda
    participant DB as DynamoDB
    Note over ESP: Double-click shows an eight-character code for two minutes
    ESP->>IoT: Publish start with code and timestamps to doors/{door}/sync
    IoT->>Backend: Invoke Lambda with MQTT route sync
    Backend->>DB: Save pending sync window
    alt Client submits the OLED code
        Note over Client: Enter the OLED code and use a P-256 public key
        Client->>Backend: POST /sync/accept via Lambda Function URL
        Backend->>DB: Check code and expiry, accept window, and save owner key in one transaction
        DB-->>Backend: Transaction result
        Backend-->>Client: 200 with door ID on success, 409 if window or owner condition fails
    else Second double-click or timeout
        Note over ESP: Clear the code from the OLED
        ESP->>IoT: Publish cancel when connected
        IoT->>Backend: Forward cancellation if delivered
        Backend->>DB: Record cancellation while window is unexpired
        Note over DB: Expired windows cannot be accepted even if cancellation was not delivered
    end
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

## TOTP secret sync — firmware support only

Go no longer serves the TOTP sync routes. Flutter still contains the old sync
screen, and the ESP32 can handle the old MQTT messages if they are published
separately. There is no working end-to-end TOTP sync in this version.

```mermaid
sequenceDiagram
    participant IoT as AWS IoT Core
    participant ESP as ESP32
    participant OLED
    IoT->>ESP: Deliver a pairing code if published
    ESP->>OLED: Display QR code for up to 30 seconds
    Note over ESP,OLED: IR RIGHT shows text and IR LEFT returns to the QR
    opt Matching pairing-status message arrives before confirmation expires
        IoT->>ESP: Deliver synced status and code
        ESP->>OLED: Show Device synced
    end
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
| `doors/<door>/pairing` | IoT Core → ESP32 | Legacy TOTP display subscription; Go no longer publishes |
| `doors/<door>/pairing-status` | IoT Core → ESP32 | Legacy TOTP confirmation subscription; Go no longer publishes |
| `doors/<door>/sync` | ESP32 → Lambda | Announce or cancel the temporary door sync code |

The IoT rules add `event_type: "mqtt-iot"` and derive `mqtt_route`
(`"card-read"` or `"sync"`) from the MQTT topic before invoking Lambda.

## DynamoDB tables

| Table | Key | Contents |
| --- | --- | --- |
| `secure-door-01-allowed-cards` | `RFID_UID` | Allowed card UIDs |
| `secure-door-01-pairings` | `device_id` | Legacy TOTP pairing table; unused by the current Go backend |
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

## Try door sync with curl

With the current Lambda, Terraform resources, and ESP32 firmware deployed,
prepare a P-256 key and get the Function URL:

```bash
KEY_DIR=$(mktemp -d)
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 \
  -out "$KEY_DIR/private.pem"
PUBLIC_KEY=$(openssl pkey -in "$KEY_DIR/private.pem" -pubout -outform DER \
  | openssl base64 -A)
URL=$(terraform -chdir=terraform output -raw pairing_url)
```

Double-click the ESP32 button and replace the example code with the code on the
OLED. Send the request before the two-minute window ends:

```bash
CODE=ABCDEFGH
curl -i "${URL%/}/sync/accept" \
  --json "{\"code\":\"$CODE\",\"public_key\":\"$PUBLIC_KEY\"}"
```

A successful request consumes the sync window and registers the owner key. This
is not a dry run. Keep the private key if you plan to use the registered key later.
