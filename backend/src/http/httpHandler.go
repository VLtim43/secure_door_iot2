package http

import (
	"context"
	"crypto/rand"
	"encoding/base32"
	"encoding/base64"
	"encoding/json"
	"errors"
	"log"
	"regexp"

	"github.com/aws/aws-lambda-go/events"

	storedb "secure_door_iot2/backend/src/dynamodb"
)

type PairingStore interface {
	StartPairing(context.Context, string, string, string) error
	ConfirmPairing(context.Context, string, string) error
	CancelPairing(context.Context, string) error
	UnpairDevice(context.Context, string, string) error
}

var deviceIDPattern = regexp.MustCompile(`^[0-9a-f]{32}$`)
var codePattern = regexp.MustCompile(`^[A-Z2-7]{10}$`)
var savedKeyPattern = regexp.MustCompile(`^[A-Z2-7]{10}$|^[A-Z2-7]{20}$`)

// HandleRequest routes the two HTTP steps: start pairing and confirm the code.
func HandleRequest(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, dynamoDBStore PairingStore, publishMQTTTopic func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if request.RequestContext.HTTP.Method != "POST" {
		return response(405, `{"error":"method not allowed"}`)
	}
	switch request.RawPath {
	case "/":
		return startPairing(ctx, request, thingName, dynamoDBStore, publishMQTTTopic)
	case "/confirm":
		return confirmPairing(ctx, request, thingName, dynamoDBStore, publishMQTTTopic)
	case "/cancel":
		return cancelPairing(ctx, request, dynamoDBStore)
	case "/unpair":
		return unpair(ctx, request, dynamoDBStore)
	default:
		return response(404, `{"error":"not found"}`)
	}
}

// startPairing saves a temporary key, then publishes it to the door.
func startPairing(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, dynamoDBStore PairingStore, publishMQTTTopic func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if thingName == "" {
		return response(500, `{"error":"door not configured"}`)
	}

	var input struct {
		DeviceID string `json:"device_id"`
	}
	if err := decodeBody(request, &input); err != nil || !deviceIDPattern.MatchString(input.DeviceID) {
		return response(400, `{"error":"invalid device_id"}`)
	}
	key, err := generateKey()
	if err != nil {
		log.Printf("generate pairing key: %v", err)
		return response(500, `{"error":"could not generate key"}`)
	}
	if err := dynamoDBStore.StartPairing(ctx, input.DeviceID, thingName, key); err != nil {
		if errors.Is(err, storedb.ErrPairingExists) {
			return response(409, `{"error":"pairing already active or confirmed"}`)
		}
		log.Printf("save pairing: %v", err)
		return response(500, `{"error":"could not save pairing"}`)
	}
	payload, err := json.Marshal(struct {
		Code string `json:"code"`
	}{Code: key})
	if err != nil {
		log.Printf("encode pairing message: %v", err)
		return response(500, `{"error":"could not encode message"}`)
	}
	if err := publishMQTTTopic(ctx, "doors/"+thingName+"/pairing", payload); err != nil {
		log.Printf("publish pairing message: %v", err)
		return response(502, `{"error":"could not send key to IoT"}`)
	}
	return response(202, `{"status":"sent"}`)
}

// confirmPairing checks the entered code and makes the shared key permanent.
func confirmPairing(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, dynamoDBStore PairingStore, publishMQTTTopic func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	var input struct {
		DeviceID string `json:"device_id"`
		Code     string `json:"code"`
	}
	if err := decodeBody(request, &input); err != nil ||
		!deviceIDPattern.MatchString(input.DeviceID) || !codePattern.MatchString(input.Code) {
		return response(400, `{"error":"invalid device_id or code"}`)
	}
	if err := dynamoDBStore.ConfirmPairing(ctx, input.DeviceID, input.Code); err != nil {
		if errors.Is(err, storedb.ErrInvalidCode) {
			return response(400, `{"error":"invalid or expired code"}`)
		}
		log.Printf("confirm pairing: %v", err)
		return response(500, `{"error":"could not confirm pairing"}`)
	}
	// Display feedback is best-effort; the DynamoDB confirmation is final.
	payload, err := json.Marshal(struct {
		Status string `json:"status"`
		Code   string `json:"code"`
	}{Status: "synced", Code: input.Code})
	if err != nil {
		log.Printf("encode pairing status: %v", err)
		return response(200, `{"status":"synced"}`)
	}
	if err := publishMQTTTopic(ctx, "doors/"+thingName+"/pairing-status", payload); err != nil {
		log.Printf("publish pairing status: %v", err)
	}
	return response(200, `{"status":"synced"}`)
}

// cancelPairing invalidates a pending code without touching confirmed keys.
func cancelPairing(ctx context.Context, request events.LambdaFunctionURLRequest, dynamoDBStore PairingStore) events.LambdaFunctionURLResponse {
	var input struct {
		DeviceID string `json:"device_id"`
	}
	if err := decodeBody(request, &input); err != nil || !deviceIDPattern.MatchString(input.DeviceID) {
		return response(400, `{"error":"invalid device_id"}`)
	}
	if err := dynamoDBStore.CancelPairing(ctx, input.DeviceID); err != nil {
		if errors.Is(err, storedb.ErrPairingNotPending) {
			return response(409, `{"error":"no pending pairing to cancel"}`)
		}
		log.Printf("cancel pairing: %v", err)
		return response(500, `{"error":"could not cancel pairing"}`)
	}
	return response(200, `{"status":"cancelled"}`)
}

// unpair removes a confirmed key so the same device can request a new one.
func unpair(ctx context.Context, request events.LambdaFunctionURLRequest, dynamoDBStore PairingStore) events.LambdaFunctionURLResponse {
	var input struct {
		DeviceID string `json:"device_id"`
		Code     string `json:"code"`
	}
	if err := decodeBody(request, &input); err != nil ||
		!deviceIDPattern.MatchString(input.DeviceID) || !savedKeyPattern.MatchString(input.Code) {
		return response(400, `{"error":"invalid device_id or code"}`)
	}
	if err := dynamoDBStore.UnpairDevice(ctx, input.DeviceID, input.Code); err != nil {
		if errors.Is(err, storedb.ErrPairingNotConfirmed) {
			return response(409, `{"error":"confirmed pairing not found or key does not match"}`)
		}
		log.Printf("unpair device: %v", err)
		return response(500, `{"error":"could not unpair device"}`)
	}
	return response(200, `{"status":"unpaired"}`)
}

// decodeBody parses the JSON body from a Lambda Function URL request.
func decodeBody(request events.LambdaFunctionURLRequest, target any) error {
	body := []byte(request.Body)
	if request.IsBase64Encoded {
		decoded, err := base64.StdEncoding.DecodeString(request.Body)
		if err != nil {
			return err
		}
		body = decoded
	}
	return json.Unmarshal(body, target)
}

// generateKey creates a 10-character uppercase Base32 demo key for the ESP32 QR.
func generateKey() (string, error) {
	var random [7]byte
	if _, err := rand.Read(random[:]); err != nil {
		return "", err
	}
	return base32.StdEncoding.WithPadding(base32.NoPadding).EncodeToString(random[:])[:10], nil
}

// response builds a JSON HTTP response for the Lambda Function URL.
func response(status int, body string) events.LambdaFunctionURLResponse {
	return events.LambdaFunctionURLResponse{
		StatusCode: status,
		Headers:    map[string]string{"content-type": "application/json"},
		Body:       body,
	}
}
