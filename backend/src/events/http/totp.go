package http

import (
	"context"
	"crypto/ecdsa"
	"crypto/rand"
	"crypto/sha256"
	"crypto/x509"
	"encoding/base32"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"strings"
	"time"

	"github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb/doorSync"
	"secure_door_iot2/backend/src/events/helpers"
)

// Verify the owner signature, save or reuse the secret, then send it to the door.
func handleTOTPSetup(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	var input struct {
		IssuedAt  int64  `json:"issued_at"`
		Signature string `json:"signature"`
	}
	if err := decodeBody(request, &input); err != nil {
		return response(400, `{"error":"invalid request"}`)
	}
	now := time.Now().Unix()
	if input.IssuedAt < now-60 || input.IssuedAt > now+5 {
		return response(401, `{"error":"expired setup request"}`)
	}

	publicKey, secret, err := store.ReadOwnerCredentials(ctx, door)
	if err != nil {
		log.Printf("read TOTP owner: %v", err)
		return response(500, `{"error":"could not read door owner"}`)
	}
	if publicKey == "" {
		return response(409, `{"error":"door not synced"}`)
	}
	messageToSign := fmt.Sprintf("totp/setup\n%s\n%d", door, input.IssuedAt)
	if !validOwnerSignature(publicKey, input.Signature, messageToSign) {
		return response(401, `{"error":"invalid owner signature"}`)
	}

	if secret == "" {
		var key [5]byte // Five bytes encode to exactly eight Base32 characters.
		if _, err := rand.Read(key[:]); err != nil {
			return response(500, `{"error":"could not generate TOTP secret"}`)
		}
		secret, err = store.SaveTOTPSecret(ctx, door, publicKey, base32.StdEncoding.EncodeToString(key[:]))
		if errors.Is(err, doorsync.ErrSyncUnavailable) {
			return response(409, `{"error":"door owner changed"}`)
		}
		if err != nil {
			log.Printf("save TOTP secret: %v", err)
			return response(500, `{"error":"could not save TOTP secret"}`)
		}
	}

	message, err := json.Marshal(struct {
		Secret    string `json:"secret"`
		ExpiresAt int64  `json:"expires_at"`
	}{Secret: secret, ExpiresAt: time.Now().Add(2 * time.Minute).Unix()})
	if err != nil {
		return response(500, `{"error":"could not encode TOTP setup"}`)
	}
	if err := publish(ctx, fmt.Sprintf("doors/%s/totp-setup", door), message); err != nil {
		log.Printf("publish TOTP setup: %v", err)
		return response(502, `{"error":"could not notify door"}`)
	}
	return response(202, `{"status":"queued"}`)
}

// Tell the door that the app scanned the secret and the first code is ready.
func handleTOTPReady(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	publicKey, _, failure := readSignedTOTPRequest(ctx, request, door, store, "totp/ready")
	if failure != nil {
		return *failure
	}
	_ = publicKey
	if err := publish(ctx, fmt.Sprintf("doors/%s/totp-setup", door), []byte(`{"status":"code_required"}`)); err != nil {
		return response(502, `{"error":"could not notify door"}`)
	}
	return response(200, `{"status":"code_required"}`)
}

// Report whether the backend has confirmed the first code.
func handleTOTPStatus(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore) events.LambdaFunctionURLResponse {
	publicKey, secret, failure := readSignedTOTPRequest(ctx, request, door, store, "totp/status")
	if failure != nil {
		return *failure
	}
	owner, confirmedSecret, err := store.ReadConfirmedTOTP(ctx, door)
	if err != nil {
		return response(500, `{"error":"could not read TOTP status"}`)
	}
	confirmed := owner == publicKey && secret != "" && confirmedSecret == secret
	if owner == "" {
		confirmed = false
	}
	if confirmed {
		return response(200, `{"confirmed":true}`)
	}
	return response(200, `{"confirmed":false}`)
}

// Validate owner signature for a TOTP control request.
func readSignedTOTPRequest(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, action string) (string, string, *events.LambdaFunctionURLResponse) {
	var input struct {
		IssuedAt  int64  `json:"issued_at"`
		Signature string `json:"signature"`
	}
	if err := decodeBody(request, &input); err != nil {
		result := response(400, `{"error":"invalid request"}`)
		return "", "", &result
	}
	now := time.Now().UnixMilli()
	if input.IssuedAt < now-60000 || input.IssuedAt > now+5000 {
		result := response(401, `{"error":"expired TOTP request"}`)
		return "", "", &result
	}
	publicKey, secret, err := store.ReadOwnerCredentials(ctx, door)
	if err != nil {
		result := response(500, `{"error":"could not read door owner"}`)
		return "", "", &result
	}
	if publicKey == "" {
		result := response(409, `{"error":"door not synced"}`)
		return "", "", &result
	}
	message := fmt.Sprintf("%s\n%s\n%d", action, door, input.IssuedAt)
	if !validOwnerSignature(publicKey, input.Signature, message) {
		result := response(401, `{"error":"invalid owner signature"}`)
		return "", "", &result
	}
	return publicKey, secret, nil
}

// Remove the TOTP secret and return access policy to RFID-only access.
func handleTOTPRevoke(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	var input struct {
		IssuedAt  int64  `json:"issued_at"`
		Signature string `json:"signature"`
	}
	if err := decodeBody(request, &input); err != nil {
		return response(400, `{"error":"invalid request"}`)
	}
	now := time.Now().UnixMilli()
	if input.IssuedAt < now-60000 || input.IssuedAt > now+5000 {
		return response(401, `{"error":"expired revoke request"}`)
	}

	publicKey, _, err := store.ReadOwnerCredentials(ctx, door)
	if err != nil {
		log.Printf("read TOTP owner for revoke: %v", err)
		return response(500, `{"error":"could not read door owner"}`)
	}
	if publicKey == "" {
		return response(409, `{"error":"door not synced"}`)
	}
	message := fmt.Sprintf("totp/revoke\n%s\n%d", door, input.IssuedAt)
	if !validOwnerSignature(publicKey, input.Signature, message) {
		return response(401, `{"error":"invalid owner signature"}`)
	}
	if err := store.RevokeTOTP(ctx, door, publicKey, input.IssuedAt); err != nil {
		if errors.Is(err, doorsync.ErrSyncUnavailable) {
			return response(409, `{"error":"door owner changed"}`)
		}
		log.Printf("revoke TOTP: %v", err)
		return response(500, `{"error":"could not revoke TOTP"}`)
	}
	if err := publish(ctx, fmt.Sprintf("doors/%s/totp-setup", door), []byte(`{"status":"revoked"}`)); err != nil {
		log.Printf("publish TOTP revoke: %v", err)
		return response(502, `{"error":"TOTP revoked but door was not notified"}`)
	}
	return response(200, `{"status":"revoked"}`)
}

// Check an ASN.1 ECDSA signature against the paired owner's public key.
func validOwnerSignature(publicKey, signature, message string) bool {
	keyDER, err := base64.StdEncoding.DecodeString(publicKey)
	if err != nil {
		return false
	}
	key, err := x509.ParsePKIXPublicKey(keyDER)
	if err != nil {
		return false
	}
	ownerKey, ok := key.(*ecdsa.PublicKey)
	if !ok {
		return false
	}
	sig, err := base64.StdEncoding.DecodeString(signature)
	if err != nil {
		return false
	}
	digest := sha256.Sum256([]byte(message))
	return ecdsa.VerifyASN1(ownerKey, digest[:], sig)
}

// Verify a six-digit TOTP; publish completion only for the enrollment route.
func handleTOTPCode(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, publishConfirmation func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	var input struct {
		Code string `json:"code"`
	}
	if err := decodeBody(request, &input); err != nil || len(input.Code) != 6 ||
		strings.Trim(input.Code, "0123456789") != "" {
		return response(400, `{"error":"expected six digits"}`)
	}
	publicKey, secret, err := store.ReadOwnerCredentials(ctx, door)
	if err != nil {
		log.Printf("read TOTP secret: %v", err)
		return response(500, `{"error":"could not read TOTP setup"}`)
	}
	if secret == "" {
		return response(409, `{"error":"TOTP not set up"}`)
	}
	key, err := base32.StdEncoding.DecodeString(secret)
	if err != nil || len(key) != 5 {
		return response(500, `{"error":"invalid stored TOTP secret"}`)
	}

	if helpers.ValidTOTP(secret, input.Code) {
		if publishConfirmation != nil {
			return confirmTOTPSetup(ctx, door, publicKey, secret, store, publishConfirmation)
		}
		return response(200, `{"valid":true}`)
	}
	return response(200, `{"valid":false}`)
}

// Record enrollment before asking the ESP32 to clear the secret.
func confirmTOTPSetup(ctx context.Context, door, publicKey, secret string, store DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	if err := store.ConfirmTOTPSecret(ctx, door, publicKey, secret); err != nil {
		if errors.Is(err, doorsync.ErrSyncUnavailable) {
			return response(409, `{"error":"TOTP setup changed"}`)
		}
		log.Printf("confirm TOTP setup: %v", err)
		return response(500, `{"error":"could not confirm TOTP setup"}`)
	}
	if err := publish(ctx, fmt.Sprintf("doors/%s/totp-setup", door), []byte(`{"status":"confirmed"}`)); err != nil {
		log.Printf("publish TOTP confirmation: %v", err)
		return response(502, `{"error":"could not notify door; retry TOTP setup"}`)
	}
	return response(200, `{"valid":true}`)
}
