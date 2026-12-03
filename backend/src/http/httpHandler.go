package http

import (
	"context"
	"crypto/rand"
	"encoding/base32"
	"encoding/json"
	"log"

	"github.com/aws/aws-lambda-go/events"
)

// HandleRequest generates a key and publishes it to the configured door.
func HandleRequest(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if request.RequestContext.HTTP.Method != "POST" {
		return response(405, `{"error":"method not allowed"}`)
	}
	if thingName == "" {
		return response(500, `{"error":"door not configured"}`)
	}

	key, err := generateKey()
	if err != nil {
		log.Printf("generate pairing key: %v", err)
		return response(500, `{"error":"could not generate key"}`)
	}
	payload, err := json.Marshal(struct {
		Code string `json:"code"`
	}{Code: key})
	if err != nil {
		log.Printf("encode pairing message: %v", err)
		return response(500, `{"error":"could not encode message"}`)
	}
	if err := publish(ctx, "doors/"+thingName+"/pairing", payload); err != nil {
		log.Printf("publish pairing message: %v", err)
		return response(502, `{"error":"could not send key to IoT"}`)
	}
	return response(202, `{"status":"sent"}`)
}

// generateKey creates a 20-character uppercase Base32 key for the ESP32 QR.
func generateKey() (string, error) {
	var random [13]byte
	if _, err := rand.Read(random[:]); err != nil {
		return "", err
	}
	return base32.StdEncoding.WithPadding(base32.NoPadding).EncodeToString(random[:])[:20], nil
}

// response builds a JSON HTTP response for the Lambda Function URL.
func response(status int, body string) events.LambdaFunctionURLResponse {
	return events.LambdaFunctionURLResponse{
		StatusCode: status,
		Headers:    map[string]string{"content-type": "application/json"},
		Body:       body,
	}
}
