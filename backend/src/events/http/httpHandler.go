package http

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/x509"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"strings"

	"github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb/attempts"
	"secure_door_iot2/backend/src/dynamodb/doorSync"
	"secure_door_iot2/backend/src/events/helpers"
)

// DoorSyncStore provides door sync and owner credential storage.
type DoorSyncStore interface {
	// AcceptSyncFromHTTP verifies the pending window and saves the owner key in one transaction.
	AcceptSyncFromHTTP(ctx context.Context, door, code, publicKey string) error
	DeletePairing(ctx context.Context, door, publicKey string) error
	ReadOwnerCredentials(ctx context.Context, door string) (publicKey, secret string, err error)
	SaveTOTPSecret(ctx context.Context, door, publicKey, candidate string) (string, error)
	ConfirmTOTPSecret(ctx context.Context, door, publicKey, secret string) error
	RevokeTOTP(ctx context.Context, door, publicKey string, issuedAt int64) error
	ReadConfirmedTOTP(ctx context.Context, door string) (string, string, error)
	ReadAccessPolicy(ctx context.Context, door string) (publicKey string, methods []string, err error)
	SaveAccessPolicy(ctx context.Context, door, publicKey string, methods []string, issuedAt int64) error
}

// HandleRequest routes door sync, TOTP, and access requests.
func HandleRequest(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, doorSyncQueries DoorSyncStore, activity *attempts.Queries, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if request.RequestContext.HTTP.Method != "POST" {
		return response(405, `{"error":"method not allowed"}`)
	}
	switch request.RawPath {
	case "/sync/accept":
		return handleSync(ctx, request, thingName, doorSyncQueries, publish)
	case "/sync/delete":
		return handleDeletePairing(ctx, request, thingName, doorSyncQueries, publish)
	case "/totp/setup":
		return handleTOTPSetup(ctx, request, thingName, doorSyncQueries, publish)
	case "/totp/ready":
		return handleTOTPReady(ctx, request, thingName, doorSyncQueries, publish)
	case "/totp/status":
		return handleTOTPStatus(ctx, request, thingName, doorSyncQueries)
	case "/totp/verify":
		return handleTOTPCode(ctx, request, thingName, doorSyncQueries, nil)
	case "/totp/confirm":
		return handleTOTPCode(ctx, request, thingName, doorSyncQueries, publish)
	case "/totp/revoke":
		return handleTOTPRevoke(ctx, request, thingName, doorSyncQueries, publish)
	case "/access/settings/read", "/access/settings/save":
		return handleAccessSettings(ctx, request, thingName, doorSyncQueries)
	case "/access/activity":
		return handleAccessActivity(ctx, request, thingName, doorSyncQueries, activity)
	default:
		return response(404, `{"error":"not found"}`)
	}
}

// handleSync validates the submitted code and key, then accepts the sync through DynamoDB.
func handleSync(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, doorSyncQueries DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if thingName == "" {
		return response(500, `{"error":"door not configured"}`)
	}

	var input struct {
		Code      string `json:"code"`
		PublicKey string `json:"public_key"`
	}

	if err := decodeBody(request, &input); err != nil {
		return response(400, `{"error":"invalid sync code"}`)
	}
	// Normalize only after decoding the submitted value.
	input.Code = strings.ToUpper(strings.TrimSpace(input.Code))
	if !helpers.ValidSyncCode(input.Code) {
		return response(400, `{"error":"invalid sync code"}`)
	}

	// Validate the public key's format; proof of private-key ownership comes later.
	if !validSyncPublicKey(input.PublicKey) {
		return response(400, `{"error":"invalid public key"}`)
	}

	// Match the code against the active window, accept it, and save the owner
	if err := doorSyncQueries.AcceptSyncFromHTTP(ctx, thingName, input.Code, input.PublicKey); err != nil {
		// Use the same conflict response for an unusable window or an owned door.
		if errors.Is(err, doorsync.ErrSyncUnavailable) {
			return response(409, `{"error":"sync unavailable"}`)
		}
		// Log unexpected database errors without returning details to the client.
		log.Printf("accept sync: %v", err)
		return response(500, `{"error":"could not accept sync"}`)
	}

	// Notify the ESP over its MQTT subscription, not through the app.
	notice, err := json.Marshal(struct {
		Status string `json:"status"`
		Code   string `json:"code"`
	}{Status: "accepted", Code: input.Code})
	if err != nil {
		return response(500, `{"error":"could not encode sync status"}`)
	}
	if err := publish(ctx, fmt.Sprintf("doors/%s/sync-status", thingName), notice); err != nil {
		log.Printf("publish sync status: %v", err)
		return response(502, `{"error":"sync saved but door notification failed"}`)
	}

	// Return the door ID after the owner record has been saved.
	body, err := json.Marshal(struct {
		Status string `json:"status"`
		DoorID string `json:"door_id"`
	}{Status: "accepted", DoorID: thingName})
	if err != nil {
		return response(500, `{"error":"could not encode sync response"}`)
	}
	return response(200, string(body))
}

// validSyncPublicKey checks for a P-256 key in Base64-encoded SPKI DER.
func validSyncPublicKey(encoded string) bool {
	der, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil || base64.StdEncoding.EncodeToString(der) != encoded {
		return false
	}
	key, err := x509.ParsePKIXPublicKey(der)
	if err != nil {
		return false
	}
	publicKey, ok := key.(*ecdsa.PublicKey)
	return ok && publicKey.Curve == elliptic.P256()
}

// decodeBody unwraps a Base64 body if AWS flagged it, then parses the JSON into target.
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

// response wraps a status code and JSON body for the Lambda Function URL.
func response(status int, body string) events.LambdaFunctionURLResponse {
	return events.LambdaFunctionURLResponse{
		StatusCode: status,
		Headers:    map[string]string{"content-type": "application/json"},
		Body:       body,
	}
}
