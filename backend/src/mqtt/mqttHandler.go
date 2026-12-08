package mqtt

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"regexp"
	"time"
)

var claimCodePattern = regexp.MustCompile(`^[A-HJ-NP-Z2-9]{8}$`)
var errInvalidClaim = errors.New("invalid or expired claim announcement")

const (
	claimLifetimeSeconds = 120
	clockSkewSeconds     = 5
	microsPerSecond      = 1_000_000
)

type ClaimEvent struct {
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

type ClaimStore interface {
	SaveClaim(context.Context, string, string, string, int64, int64) error
}

// validClaimWindow rejects stale, future, expired, or incorrectly timed claims.
func validClaimWindow(issuedAt, expiresAt, now int64) bool {
	if issuedAt <= 0 {
		return false
	}

	issuedAtSeconds := issuedAt / microsPerSecond
	if issuedAtSeconds > now+clockSkewSeconds ||
		issuedAtSeconds < now-claimLifetimeSeconds {
		return false
	}
	if expiresAt != issuedAtSeconds+claimLifetimeSeconds {
		return false
	}
	return expiresAt > now
}

// HandleClaim validates short-lived announcements from the configured IoT rule.
func HandleClaim(ctx context.Context, event ClaimEvent, expectedDoor string, dynamoDBStore ClaimStore) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "claim" {
		return errInvalidClaim
	}
	if event.ThingName == "" || event.ThingName != expectedDoor {
		return errInvalidClaim
	}
	if !claimCodePattern.MatchString(event.Code) {
		return errInvalidClaim
	}
	if !validClaimWindow(event.IssuedAt, event.ExpiresAt, time.Now().Unix()) {
		return errInvalidClaim
	}
	if event.Action != "start" && event.Action != "cancel" {
		return fmt.Errorf("invalid claim action")
	}
	return dynamoDBStore.SaveClaim(ctx, event.ThingName, event.Code, event.Action, event.IssuedAt, event.ExpiresAt)
}

// HandleCardRead checks the card and publishes a yes/no decision to the door.
func HandleCardRead(ctx context.Context, event CardReadEvent, cardAllowed func(context.Context, string) (bool, error), publishMQTTTopic func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "card-read" ||
		event.UID == "" || event.RequestID == "" || event.ThingName == "" {
		return fmt.Errorf("invalid card-read event")
	}

	// check on our dynamo if this card UID exists as a valid code
	found, err := cardAllowed(ctx, event.UID)

	if err != nil {
		return fmt.Errorf("look up card: %w", err)
	}

	decision := "no"
	if found {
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
	return publishMQTTTopic(ctx, topic, payload)
}
