package http

import (
	"context"
	"crypto/ecdsa"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha1"
	"crypto/sha256"
	"crypto/x509"
	"encoding/base32"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"strings"
	"time"

	"github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb/doorSync"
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

	// Check the current 30-second step and its neighbors for clock skew.
	step := time.Now().Unix() / 30
	for offset := int64(-1); offset <= 1; offset++ {
		var counter [8]byte
		binary.BigEndian.PutUint64(counter[:], uint64(step+offset))
		mac := hmac.New(sha1.New, key)
		mac.Write(counter[:])
		sum := mac.Sum(nil)
		index := sum[len(sum)-1] & 0x0f
		value := binary.BigEndian.Uint32(sum[index:index+4]) & 0x7fffffff
		expected := fmt.Sprintf("%06d", value%1000000)
		if hmac.Equal([]byte(input.Code), []byte(expected)) {
			if publishConfirmation != nil {
				return confirmTOTPSetup(ctx, door, publicKey, secret, store, publishConfirmation)
			}
			return response(200, `{"valid":true}`)
		}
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
