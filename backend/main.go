package main

import (
	"context"
	"crypto/rand"
	"encoding/base32"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"log"
	"os"

	"github.com/aws/aws-lambda-go/lambda"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/config"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"
)

type CardRead struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	ThingName string `json:"thing_name"`
}

type Decision struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	Decision  string `json:"decision"`
}

type Event struct {
	CardRead
	Version        string `json:"version"`
	RawPath        string `json:"rawPath"`
	RequestContext struct {
		HTTP struct {
			Method string `json:"method"`
		} `json:"http"`
	} `json:"requestContext"`
}

type HTTPResponse struct {
	StatusCode int    `json:"statusCode"`
	Body       string `json:"body"`
}

type QRRequest struct {
	RequestID  string `json:"request_id"`
	Text       string `json:"text"`
	TTLSeconds int    `json:"ttl_seconds"`
}

type publishFunc func(context.Context, string, []byte) error

func respond(status int, body string) HTTPResponse {
	return HTTPResponse{StatusCode: status, Body: body}
}

func handleQRRequest(ctx context.Context, event Event, publish publishFunc) HTTPResponse {
	if event.RequestContext.HTTP.Method != "POST" || event.RawPath != "/qr" {
		return respond(404, `{"error":"Use POST /qr"}`)
	}

	thingName := os.Getenv("THING_NAME")
	if thingName == "" {
		return respond(500, `{"error":"Door not configured"}`)
	}

	randomBytes := make([]byte, 18)
	if _, err := rand.Read(randomBytes); err != nil {
		log.Printf("QR generation failed: %v", err)
		return respond(500, `{"error":"Could not generate QR"}`)
	}

	request := QRRequest{
		RequestID:  hex.EncodeToString(randomBytes[:8]),
		Text:       base32.StdEncoding.WithPadding(base32.NoPadding).EncodeToString(randomBytes[8:]),
		TTLSeconds: 30,
	}
	payload, err := json.Marshal(request)
	if err != nil {
		return respond(500, `{"error":"Could not encode QR"}`)
	}

	topic := fmt.Sprintf("doors/%s/qr/show", thingName)
	if err := publish(ctx, topic, payload); err != nil {
		log.Printf("QR publish failed: %v", err)
		return respond(502, `{"error":"Could not send QR to door"}`)
	}

	return respond(202, fmt.Sprintf(`{"request_id":"%s","ttl_seconds":30}`, request.RequestID))
}

func handleCardRead(ctx context.Context, card CardRead, publish publishFunc) error {
	if card.UID == "" || card.RequestID == "" || card.ThingName == "" {
		return fmt.Errorf("missing UID, request ID, or thing name")
	}

	decision := "no"
	// Hardcoded accepted UID; later to be replaced by DynamoDB.
	if card.UID == "21 B2 D6 06" {
		decision = "yes"
	}

	payload, err := json.Marshal(Decision{
		UID:       card.UID,
		RequestID: card.RequestID,
		Decision:  decision,
	})
	if err != nil {
		return err
	}

	topic := fmt.Sprintf("doors/%s/decision", card.ThingName)
	return publish(ctx, topic, payload)
}

func main() {
	cfg, err := config.LoadDefaultConfig(context.Background())
	if err != nil {
		log.Fatal(err)
	}

	iot := iotdataplane.NewFromConfig(cfg, func(o *iotdataplane.Options) {
		o.BaseEndpoint = aws.String("https://" + os.Getenv("IOT_ENDPOINT"))
	})

	publish := func(ctx context.Context, topic string, payload []byte) error {
		_, err := iot.Publish(ctx, &iotdataplane.PublishInput{
			Topic:   aws.String(topic),
			Payload: payload,
			Qos:     1,
		})
		return err
	}

	lambda.Start(func(ctx context.Context, event Event) (any, error) {
		if event.Version == "2.0" {
			return handleQRRequest(ctx, event, publish), nil
		}
		return nil, handleCardRead(ctx, event.CardRead, publish)
	})
}
