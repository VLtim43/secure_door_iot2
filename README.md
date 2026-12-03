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

## Allowed RFID cards

Terraform creates a DynamoDB table named `secure-door-01-allowed-cards` (or
`<thing_name>-allowed-cards` if configured differently). Its `RFID_UID` string
key lists cards allowed to open the door. After deploying the table and Lambda,
add the initial card:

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
curl -X POST "$(terraform -chdir=terraform output -raw pairing_url)"
```

Anyone with the URL can trigger a pairing QR. This needs access control before
using the generated key as a long-lived shared secret.
The response confirms publication to AWS IoT, not delivery to ESP32. After
flashing the updated firmware, ESP32 subscribes to the `pairing` topic and
shows the received code as a QR for 30 seconds.
