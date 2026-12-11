package events

import (
	"context"
	"encoding/json"
	"os"

	awsevents "github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb"
	httphandler "secure_door_iot2/backend/src/events/http"
	"secure_door_iot2/backend/src/events/iot"
)

type iotPublisher func(context.Context, string, []byte) error

// EventHandler routes the shared Lambda's HTTP and IoT event shapes.
func EventHandler(ctx context.Context, event json.RawMessage, dynamoDBClient *dynamodb.DynamoDBClient, publishMQTTTopic iotPublisher) (any, error) {

	var eventJSON struct {
		RequestContext json.RawMessage `json:"requestContext"`
		EventType      string          `json:"event_type"`
		MQTTRoute      string          `json:"mqtt_route"`
	}

	if err := json.Unmarshal(event, &eventJSON); err != nil {
		return nil, err
	}

	// if RequestContext exists it's an http event
	if len(eventJSON.RequestContext) > 0 {
		var request awsevents.LambdaFunctionURLRequest
		if err := json.Unmarshal(event, &request); err != nil {
			return nil, err
		}
		return httphandler.HandleRequest(ctx, request, os.Getenv("THING_NAME"), dynamoDBClient.DoorSync, dynamoDBClient.Attempts, publishMQTTTopic), nil
	}

	// Scheduled cleanup records final outcomes even when a door disconnects.
	if eventJSON.EventType == "attempt-expiry" {
		return nil, dynamoDBClient.Attempts.Expire(ctx, os.Getenv("THING_NAME"))
	}

	// mqtt iot events
	if eventJSON.EventType != "mqtt-iot" {
		return nil, os.ErrInvalid
	}

	switch eventJSON.MQTTRoute {
	// Door sync event.
	case "sync":
		var syncEvent iot.SyncDoorEvent
		if err := json.Unmarshal(event, &syncEvent); err != nil {
			return nil, err
		}
		return nil, iot.HandleSyncDoor(ctx, syncEvent, os.Getenv("THING_NAME"), dynamoDBClient.DoorSync)

	// card read event
	case "card-read":
		var cardReadEvent iot.CardReadEvent
		if err := json.Unmarshal(event, &cardReadEvent); err != nil {
			return nil, err
		}
		return nil, iot.HandleCardRead(ctx, cardReadEvent, os.Getenv("THING_NAME"), dynamoDBClient.RFID.CardAllowed, dynamoDBClient.DoorSync, dynamoDBClient.Attempts, publishMQTTTopic)
	case "access-response":
		var response iot.AccessResponseEvent
		if err := json.Unmarshal(event, &response); err != nil {
			return nil, err
		}
		return nil, iot.HandleAccessResponse(ctx, response, os.Getenv("THING_NAME"), dynamoDBClient.DoorSync, dynamoDBClient.Attempts, publishMQTTTopic)
	case "totp-confirm":
		var confirmation iot.TOTPConfirmEvent
		if err := json.Unmarshal(event, &confirmation); err != nil {
			return nil, err
		}
		return nil, iot.HandleTOTPConfirm(ctx, confirmation, os.Getenv("THING_NAME"), dynamoDBClient.DoorSync, publishMQTTTopic)
	case "card-cache-request":
		var cacheRequest iot.CardCacheRequestEvent
		if err := json.Unmarshal(event, &cacheRequest); err != nil {
			return nil, err
		}
		return nil, iot.HandleCardCacheRequest(ctx, cacheRequest, os.Getenv("THING_NAME"), dynamoDBClient.DoorSync, dynamoDBClient.RFID.ActiveCards, publishMQTTTopic)
	case "servo-opening":
		var opening iot.ServoOpeningEvent
		if err := json.Unmarshal(event, &opening); err != nil {
			return nil, err
		}
		return nil, iot.HandleServoOpening(ctx, opening, os.Getenv("THING_NAME"), dynamoDBClient.Attempts.RecordOpeningCommand)
	default:
		return nil, os.ErrInvalid
	}
}
