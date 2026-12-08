package iot

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	"secure_door_iot2/backend/src/events/helpers"
)

var errInvalidSync = errors.New("invalid or expired sync announcement")

const (
	syncLifetimeSeconds = 120
	clockSkewSeconds    = 5
	microsPerSecond     = 1_000_000
)

type SyncDoorEvent struct {
	Action    string `json:"action"`
	Code      string `json:"code"`
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	MQTTRoute string `json:"mqtt_route"`
	IssuedAt  int64  `json:"issued_at"`
	ExpiresAt int64  `json:"expires_at"`
}

type CardReadEvent struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	MQTTRoute string `json:"mqtt_route"`
}

type CardDecision struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	Decision  string `json:"decision"`
}

type SyncWindowWriter interface {
	SaveSyncWindowFromMQTT(context.Context, string, string, string, int64, int64) error
}

// validSyncWindow rejects stale, future, expired, or incorrectly timed announcements.
func validSyncWindow(issuedAt, expiresAt, now int64) bool {
	if issuedAt <= 0 {
		return false
	}

	issuedAtSeconds := issuedAt / microsPerSecond
	if issuedAtSeconds > now+clockSkewSeconds ||
		issuedAtSeconds < now-syncLifetimeSeconds {
		return false
	}
	if expiresAt != issuedAtSeconds+syncLifetimeSeconds {
		return false
	}
	return expiresAt > now
}

// HandleSyncDoor validates short-lived announcements from the configured IoT rule.
func HandleSyncDoor(ctx context.Context, event SyncDoorEvent, expectedDoor string, doorSyncQueries SyncWindowWriter) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "sync" {
		return errInvalidSync
	}
	if event.ThingName == "" || event.ThingName != expectedDoor {
		return errInvalidSync
	}
	if !helpers.ValidSyncCode(event.Code) {
		return errInvalidSync
	}
	if !validSyncWindow(event.IssuedAt, event.ExpiresAt, time.Now().Unix()) {
		return errInvalidSync
	}
	if event.Action != "start" && event.Action != "cancel" {
		return fmt.Errorf("invalid sync action")
	}
	return doorSyncQueries.SaveSyncWindowFromMQTT(ctx, event.ThingName, event.Code, event.Action, event.IssuedAt, event.ExpiresAt)
}

// HandleCardRead checks the card and publishes a yes/no decision to the door.
func HandleCardRead(ctx context.Context, event CardReadEvent, cardAllowed func(context.Context, string) (bool, error), publishMQTTTopic func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "card-read" ||
		event.UID == "" || event.RequestID == "" || event.ThingName == "" {
		return fmt.Errorf("invalid card-read event")
	}

	// check on our dynamo if this card UID exists as a valid code
	cardUIDFound, err := cardAllowed(ctx, event.UID)

	if err != nil {
		return fmt.Errorf("look up card: %w", err)
	}

	decision := "no"

	if cardUIDFound {
		decision = "yes"
	}

	payload, err := json.Marshal(CardDecision{
		UID:       event.UID,
		RequestID: event.RequestID,
		Decision:  decision,
	})

	if err != nil {
		return err
	}

	topic := fmt.Sprintf("doors/%s/decision", event.ThingName)

	// publishes back response yes or no
	return publishMQTTTopic(ctx, topic, payload)
}

// NewTopicPublisher binds the AWS IoT client to a function that publishes at QoS 1.
func NewTopicPublisher(iotClient *iotdataplane.Client) func(context.Context, string, []byte) error {
	return func(ctx context.Context, topic string, payload []byte) error {
		_, err := iotClient.Publish(ctx, &iotdataplane.PublishInput{
			Topic:   aws.String(topic),
			Payload: payload,
			Qos:     1,
		})
		return err
	}
}
