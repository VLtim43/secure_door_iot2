package http

import (
	"context"
	"errors"
	"fmt"
	"log"

	"github.com/aws/aws-lambda-go/events"

	doorsync "secure_door_iot2/backend/src/dynamodb/doorSync"
)

// Delete current owner's pairing, TOTP and policy without touching RFID cards.
func handleDeletePairing(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, publish func(context.Context, string, []byte) error) events.LambdaFunctionURLResponse {
	publicKey, _, failure := readSignedTOTPRequest(ctx, request, door, store, "sync/delete")
	if failure != nil {
		return *failure
	}
	if err := store.DeletePairing(ctx, door, publicKey); err != nil {
		if errors.Is(err, doorsync.ErrSyncUnavailable) {
			return response(409, `{"error":"door owner changed"}`)
		}
		log.Printf("delete pairing: %v", err)
		return response(500, `{"error":"could not delete pairing"}`)
	}
	if err := publish(ctx, fmt.Sprintf("doors/%s/sync-status", door), []byte(`{"status":"reset"}`)); err != nil {
		log.Printf("notify door after delete: %v", err)
		return response(200, `{"deleted":true,"door_notified":false}`)
	}
	return response(200, `{"deleted":true,"door_notified":true}`)
}
