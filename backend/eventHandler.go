package main

import (
	"context"
	"encoding/json"
	"os"

	"github.com/aws/aws-lambda-go/events"

	storedb "secure_door_iot2/backend/src/dynamodb"
	httphandler "secure_door_iot2/backend/src/http"
	mqtthandler "secure_door_iot2/backend/src/mqtt"
)

type iotPublisher func(context.Context, string, []byte) error

// eventHandler routes the shared Lambda's HTTP and IoT event shapes.
func eventHandler(ctx context.Context, event json.RawMessage, dynamoDBStore *storedb.Store, publishMQTTTopic iotPublisher) (any, error) {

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
		var request events.LambdaFunctionURLRequest
		if err := json.Unmarshal(event, &request); err != nil {
			return nil, err
		}
		return httphandler.HandleRequest(ctx, request, os.Getenv("THING_NAME"), dynamoDBStore, publishMQTTTopic), nil
	}

	// mqtt iot events
	if eventJSON.EventType != "mqtt-iot" {
		return nil, os.ErrInvalid
	}

	switch eventJSON.MQTTRoute {
	// door claim event
	case "claim":
		var claimEvent mqtthandler.ClaimEvent
		if err := json.Unmarshal(event, &claimEvent); err != nil {
			return nil, err
		}
		return nil, mqtthandler.HandleClaim(ctx, claimEvent, os.Getenv("THING_NAME"), dynamoDBStore)
	// card read event
	case "card-read":
		var cardReadEvent mqtthandler.CardReadEvent
		if err := json.Unmarshal(event, &cardReadEvent); err != nil {
			return nil, err
		}
		return nil, mqtthandler.HandleCardRead(ctx, cardReadEvent, dynamoDBStore.CardAllowed, publishMQTTTopic)
	default:
		return nil, os.ErrInvalid
	}
}
