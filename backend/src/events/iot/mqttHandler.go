package iot

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	"secure_door_iot2/backend/src/dynamodb/attempts"
	"secure_door_iot2/backend/src/events/helpers"
)

var errInvalidSync = errors.New("invalid or expired sync announcement")

const (
	syncLifetimeSeconds = 120
	clockSkewSeconds    = 5
	microsPerSecond     = 1_000_000
	stepSeconds         = 30
	attemptSeconds      = 120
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

type AccessResponseEvent struct {
	RequestID string `json:"request_id"`
	Code      string `json:"code"`
	Method    string `json:"method"`
	Step      int    `json:"step"`
	Action    string `json:"action"`
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	MQTTRoute string `json:"mqtt_route"`
}

type TOTPConfirmEvent struct {
	Code      string `json:"code"`
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	MQTTRoute string `json:"mqtt_route"`
}

type CardCacheRequestEvent struct {
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	MQTTRoute string `json:"mqtt_route"`
}

type AccessDecision struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	Decision  string `json:"decision"`
	Method    string `json:"method,omitempty"`
	Step      int    `json:"step"`
	Total     int    `json:"total"`
	Timeout   int    `json:"timeout_seconds,omitempty"`
	ExpiresAt int64  `json:"expires_at"`
	Reason    string `json:"reason,omitempty"`
}

type ServoOpeningEvent struct {
	RequestID   string `json:"request_id"`
	CommandedAt int64  `json:"opening_commanded_at"`
	ThingName   string `json:"thing_name"`
	EventType   string `json:"event_type"`
	MQTTRoute   string `json:"mqtt_route"`
}

type SyncWindowWriter interface {
	SaveSyncWindowFromMQTT(context.Context, string, string, string, int64, int64) error
}

type AccessPolicyReader interface {
	ReadAccessPolicy(context.Context, string) (string, []string, error)
	ReadConfirmedTOTP(context.Context, string) (string, string, error)
}

type TOTPSetupStore interface {
	ReadOwnerCredentials(context.Context, string) (string, string, error)
	ReadConfirmedTOTP(context.Context, string) (string, string, error)
	ConfirmTOTPSecret(context.Context, string, string, string) error
}

// Return all active cards when a door requests an offline cache refresh.
func HandleCardCacheRequest(ctx context.Context, event CardCacheRequestEvent, expectedDoor string, owner TOTPSetupStore, activeCards func(context.Context) ([]string, error), publish func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "card-cache-request" ||
		event.ThingName != expectedDoor {
		return fmt.Errorf("invalid card cache request")
	}
	publicKey, _, err := owner.ReadOwnerCredentials(ctx, expectedDoor)
	if err != nil {
		return err
	}
	if publicKey == "" {
		return publish(ctx, fmt.Sprintf("doors/%s/sync-status", expectedDoor), []byte(`{"status":"reset"}`))
	}
	cards, err := activeCards(ctx)
	if err != nil {
		return err
	}
	payload, err := json.Marshal(struct {
		Version int64    `json:"version"`
		Cards   []string `json:"cards"`
	}{Version: time.Now().Unix(), Cards: cards})
	if err != nil {
		return err
	}
	return publish(ctx, fmt.Sprintf("doors/%s/card-cache", expectedDoor), payload)
}

// Confirm the first TOTP code entered on the door.
func HandleTOTPConfirm(ctx context.Context, event TOTPConfirmEvent, expectedDoor string, store TOTPSetupStore, publish func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "totp-confirm" ||
		event.ThingName != expectedDoor || len(event.Code) != 6 {
		return fmt.Errorf("invalid TOTP confirmation")
	}
	owner, secret, err := store.ReadOwnerCredentials(ctx, expectedDoor)
	if err != nil {
		return err
	}
	status := `{"status":"invalid"}`
	if owner != "" && secret != "" && helpers.ValidTOTP(secret, event.Code) {
		if err := store.ConfirmTOTPSecret(ctx, expectedDoor, owner, secret); err != nil {
			return err
		}
		status = `{"status":"confirmed"}`
	}
	return publish(ctx, fmt.Sprintf("doors/%s/totp-setup", expectedDoor), []byte(status))
}

type AttemptStore interface {
	Create(context.Context, attempts.Attempt) error
	Read(context.Context, string, string) (attempts.Attempt, error)
	Advance(context.Context, attempts.Attempt, attempts.Attempt) error
}

// Reject stale, future, expired, or incorrectly timed sync announcements.
func validSyncWindow(issuedAt, expiresAt, now int64) bool {
	if issuedAt <= 0 {
		return false
	}
	issuedAtSeconds := issuedAt / microsPerSecond
	if issuedAtSeconds > now+clockSkewSeconds || issuedAtSeconds < now-syncLifetimeSeconds {
		return false
	}
	if expiresAt != issuedAtSeconds+syncLifetimeSeconds {
		return false
	}
	return expiresAt > now
}

// Validate short-lived announcements from the configured IoT rule.
func HandleSyncDoor(ctx context.Context, event SyncDoorEvent, expectedDoor string, store SyncWindowWriter) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "sync" {
		return errInvalidSync
	}
	if event.ThingName == "" || event.ThingName != expectedDoor {
		return errInvalidSync
	}
	if !helpers.ValidSyncCode(event.Code) || !validSyncWindow(event.IssuedAt, event.ExpiresAt, time.Now().Unix()) {
		return errInvalidSync
	}
	if event.Action != "start" && event.Action != "cancel" {
		return fmt.Errorf("invalid sync action")
	}
	return store.SaveSyncWindowFromMQTT(ctx, event.ThingName, event.Code, event.Action, event.IssuedAt, event.ExpiresAt)
}

// Publish a correlated result on the door's existing decision topic.
func publishDecision(ctx context.Context, a attempts.Attempt, publish func(context.Context, string, []byte) error) error {
	decision := AccessDecision{UID: a.UID, RequestID: a.RequestID, Decision: a.Result, Step: a.Step, Total: len(a.Methods), ExpiresAt: a.Deadline, Reason: a.Reason}
	// A delayed MQTT/Lambda retry must never reissue an expired grant.
	if a.Deadline <= time.Now().Unix() {
		decision.Decision, decision.Reason = "deny", "timeout"
	}
	if decision.Decision == "next" && a.Step > 0 && a.Step <= len(a.Methods) {
		decision.Method = a.Methods[a.Step-1]
		decision.Timeout = int(a.Deadline - time.Now().Unix())
	}
	payload, err := json.Marshal(decision)
	if err != nil {
		return err
	}
	return publish(ctx, fmt.Sprintf("doors/%s/decision", a.Door), payload)
}

// Close timed-out attempts lazily too, without waiting for the scheduled cleanup.
func readAttempt(ctx context.Context, door, id string, store AttemptStore) (attempts.Attempt, error) {
	a, err := store.Read(ctx, door, id)
	if err != nil || a.Result != "next" || a.Deadline > time.Now().Unix() {
		return a, err
	}
	next := a
	next.Result, next.Reason = "deny", "timeout"
	if err := store.Advance(ctx, a, next); err != nil {
		if errors.Is(err, attempts.ErrClosed) {
			return store.Read(ctx, door, id)
		}
		return a, err
	}
	return next, nil
}

func validRequestID(id string) bool {
	if len(id) != 16 {
		return false
	}
	for _, char := range id {
		if (char < '0' || char > '9') && (char < 'a' || char > 'f') {
			return false
		}
	}
	return true
}

// Check RFID first and snapshot the ordered policy for this attempt.
func HandleCardRead(ctx context.Context, event CardReadEvent, expectedDoor string, cardAllowed func(context.Context, string) (bool, error), policy AccessPolicyReader, store AttemptStore, publish func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "card-read" || event.UID == "" || len(event.UID) > 63 || !validRequestID(event.RequestID) || expectedDoor == "" || event.ThingName != expectedDoor {
		return fmt.Errorf("invalid card-read event")
	}
	// Duplicate QoS 1 deliveries replay the same decision without extending the timer.
	old, err := readAttempt(ctx, expectedDoor, event.RequestID, store)
	if err == nil {
		if old.Door != expectedDoor || old.UID != event.UID {
			return fmt.Errorf("request ID already used")
		}
		return publishDecision(ctx, old, publish)
	}
	if !errors.Is(err, attempts.ErrNotFound) {
		return err
	}
	allowed, err := cardAllowed(ctx, event.UID)
	if err != nil {
		return err
	}
	now := time.Now().Unix()
	a := attempts.Attempt{Door: expectedDoor, UID: event.UID, RequestID: event.RequestID, Methods: []string{"rfid"}, Step: 1, Deadline: now + stepSeconds, ExpiresAt: now + attemptSeconds, Result: "deny", Reason: "card_denied"}
	if allowed {
		owner, methods, err := policy.ReadAccessPolicy(ctx, expectedDoor)
		if err != nil {
			return err
		}
		a.Owner = owner
		a.Reason = "unsupported_policy"
		if owner != "" && helpers.SupportedAccessMethods(methods) {
			a.Methods = methods
			a.Reason = ""
			if len(methods) == 1 {
				a.Result = "grant"
			} else {
				currentOwner, secret, err := policy.ReadConfirmedTOTP(ctx, expectedDoor)
				if err != nil {
					return err
				}
				if currentOwner == owner && secret != "" {
					a.Result = "next"
					a.Step = 2
				} else {
					a.Reason = "method_not_configured"
				}
			}
		}
	}
	if err := store.Create(ctx, a); err != nil {
		if !errors.Is(err, attempts.ErrClosed) {
			return err
		}
		a, err = readAttempt(ctx, expectedDoor, event.RequestID, store)
		if err != nil || a.UID != event.UID || a.Door != expectedDoor {
			return fmt.Errorf("request ID already used")
		}
	}
	return publishDecision(ctx, a, publish)
}

// Verify exactly the requested step; a bad code ends the entire attempt.
func HandleAccessResponse(ctx context.Context, event AccessResponseEvent, expectedDoor string, policy AccessPolicyReader, store AttemptStore, publish func(context.Context, string, []byte) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "access-response" || !validRequestID(event.RequestID) || expectedDoor == "" || event.ThingName != expectedDoor {
		return fmt.Errorf("invalid access response")
	}
	a, err := readAttempt(ctx, expectedDoor, event.RequestID, store)
	if errors.Is(err, attempts.ErrNotFound) {
		return nil
	}
	if err != nil {
		return err
	}
	if a.Door != expectedDoor {
		return fmt.Errorf("wrong door")
	}
	if a.Result != "next" {
		return publishDecision(ctx, a, publish)
	}
	if event.Action == "cancel" {
		next := a
		next.Result, next.Reason = "deny", "cancelled"
		if err := store.Advance(ctx, a, next); err != nil && !errors.Is(err, attempts.ErrClosed) {
			return err
		}
		return nil
	}
	if event.Action != "" && event.Action != "submit" {
		return fmt.Errorf("invalid access action")
	}
	if a.Step != event.Step || a.Step <= 1 || a.Step > len(a.Methods) || a.Methods[a.Step-1] != event.Method {
		return publishDecision(ctx, a, publish)
	}
	valid := false
	if event.Method == "totp" {
		owner, secret, err := policy.ReadConfirmedTOTP(ctx, expectedDoor)
		if err != nil {
			return err
		}
		valid = owner == a.Owner && secret != "" && helpers.ValidTOTP(secret, event.Code)
	}
	next := a
	next.Result, next.Reason = "deny", "invalid_code"
	if valid {
		if a.Step == len(a.Methods) {
			next.Result, next.Reason = "grant", ""
		} else {
			next.Result, next.Reason = "next", ""
			next.Step++
			next.Deadline = min(time.Now().Unix()+stepSeconds, a.ExpiresAt)
		}
	}
	if err := store.Advance(ctx, a, next); err != nil {
		if !errors.Is(err, attempts.ErrClosed) {
			return err
		}
		current, err := readAttempt(ctx, expectedDoor, event.RequestID, store)
		if err != nil {
			return err
		}
		return publishDecision(ctx, current, publish)
	}
	return publishDecision(ctx, next, publish)
}

// Record a door's opening report against the request that granted access.
func HandleServoOpening(ctx context.Context, event ServoOpeningEvent, expectedDoor string, record func(context.Context, string, string, int64, int64) error) error {
	if event.EventType != "mqtt-iot" || event.MQTTRoute != "servo-opening" ||
		expectedDoor == "" || event.ThingName != expectedDoor ||
		!validRequestID(event.RequestID) || event.CommandedAt <= 0 ||
		event.CommandedAt > time.Now().Unix()+clockSkewSeconds {
		return fmt.Errorf("invalid servo opening event")
	}
	return record(ctx, expectedDoor, event.RequestID, event.CommandedAt, clockSkewSeconds)
}

// Bind the AWS IoT client to QoS 1 publishing.
func NewTopicPublisher(client *iotdataplane.Client) func(context.Context, string, []byte) error {
	return func(ctx context.Context, topic string, payload []byte) error {
		_, err := client.Publish(ctx, &iotdataplane.PublishInput{Topic: aws.String(topic), Payload: payload, Qos: 1})
		return err
	}
}
