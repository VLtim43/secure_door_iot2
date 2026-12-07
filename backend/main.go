package main

import (
	"context"
	"encoding/json"
	"log"
	"os"

	"github.com/aws/aws-lambda-go/events"
	"github.com/aws/aws-lambda-go/lambda"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/config"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	httphandler "secure_door_iot2/backend/src/http"
	"secure_door_iot2/backend/src/iot"
)

// main creates AWS clients once, then starts the shared Lambda handler.
func main() {
	cfg, err := config.LoadDefaultConfig(context.Background())
	if err != nil {
		log.Fatal(err)
	}

	iotClient := iotdataplane.NewFromConfig(cfg, func(o *iotdataplane.Options) {
		o.BaseEndpoint = aws.String("https://" + os.Getenv("IOT_ENDPOINT"))
	})
	cardsClient := dynamodb.NewFromConfig(cfg)
	tableName := os.Getenv("CARDS_TABLE")
	pairingStore := &httphandler.DynamoStore{
		Client:    cardsClient,
		TableName: os.Getenv("PAIRINGS_TABLE"),
	}
	claimStore := &iot.ClaimStore{
		Client:    cardsClient,
		TableName: os.Getenv("CLAIMS_TABLE"),
	}

	// checks whether a card UID exists in the DynamoDB table.
	checkCard := func(ctx context.Context, uid string) (bool, error) {
		result, err := cardsClient.GetItem(ctx, &dynamodb.GetItemInput{
			TableName:      aws.String(tableName),
			Key:            map[string]types.AttributeValue{"RFID_UID": &types.AttributeValueMemberS{Value: uid}},
			ConsistentRead: aws.Bool(true),
		})
		if err != nil {
			return false, err
		}
		return len(result.Item) > 0, nil
	}

	// sends messages to the ESP32 through AWS IoT.
	publish := func(ctx context.Context, topic string, payload []byte) error {
		_, err := iotClient.Publish(ctx, &iotdataplane.PublishInput{
			Topic:   aws.String(topic),
			Payload: payload,
			Qos:     1,
		})
		return err
	}

	// Both IoT rules and HTTP URLs invoke this Lambda with different event shapes.
	lambda.Start(func(ctx context.Context, event json.RawMessage) (any, error) {
		return handleEvent(ctx, event, checkCard, pairingStore, claimStore, publish)
	})
}

// handleEvent routes HTTP, IoT claim, and IoT card-read events to their handlers.
func handleEvent(ctx context.Context, event json.RawMessage, checkCard func(context.Context, string) (bool, error), store httphandler.PairingStore, claims *iot.ClaimStore, publish iotPublisher) (any, error) {
	var envelope struct {
		RequestContext json.RawMessage `json:"requestContext"`
		EventType      string          `json:"event_type"`
	}
	if err := json.Unmarshal(event, &envelope); err != nil {
		return nil, err
	}

	if len(envelope.RequestContext) > 0 {
		var request events.LambdaFunctionURLRequest
		if err := json.Unmarshal(event, &request); err != nil {
			return nil, err
		}
		return httphandler.HandleRequest(ctx, request, os.Getenv("THING_NAME"), store, publish), nil
	}

	if envelope.EventType == "claim" {
		var claim iot.ClaimEvent
		if err := json.Unmarshal(event, &claim); err != nil {
			return nil, err
		}
		return nil, iot.HandleClaim(ctx, claim, os.Getenv("THING_NAME"), claims)
	}
	if envelope.EventType != "card-read" {
		return nil, os.ErrInvalid
	}

	var card iot.CardRead
	if err := json.Unmarshal(event, &card); err != nil {
		return nil, err
	}
	return nil, iot.HandleCardRead(ctx, card, checkCard, publish)
}

type iotPublisher func(context.Context, string, []byte) error
