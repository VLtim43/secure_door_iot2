package http

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/x509"
	"encoding/base64"
	"encoding/json"
	"errors"
	"log"

	"github.com/aws/aws-lambda-go/events"

	storedb "secure_door_iot2/backend/src/dynamodb"
	"secure_door_iot2/backend/src/events/helpers"
)

// acceptSync registers the first submitted key that matches an open sync window.
func acceptSync(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, dynamoDBStore RequestStore) events.LambdaFunctionURLResponse {
	if thingName == "" {
		return response(500, `{"error":"door not configured"}`)
	}

	var input struct {
		Code      string `json:"code"`
		PublicKey string `json:"public_key"`
	}

	if err := decodeBody(request, &input); err != nil || !helpers.ValidSyncCode(input.Code) {
		return response(400, `{"error":"invalid sync code"}`)
	}

	if !validSyncPublicKey(input.PublicKey) {

		return response(400, `{"error":"invalid public key"}`)
	}
	if err := dynamoDBStore.AcceptSync(ctx, thingName, input.Code, input.PublicKey); err != nil {
		if errors.Is(err, storedb.ErrSyncUnavailable) {
			return response(409, `{"error":"sync unavailable"}`)
		}
		log.Printf("accept sync: %v", err)
		return response(500, `{"error":"could not accept sync"}`)
	}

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
