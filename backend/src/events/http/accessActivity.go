package http

import (
	"context"
	"encoding/json"
	"log"
	"strconv"
	"time"

	"github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb/attempts"
)

// Verify the paired owner's request before reading the door's activity.
func handleAccessActivity(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore, activity *attempts.Queries) events.LambdaFunctionURLResponse {
	var input struct {
		IssuedAt  int64  `json:"issued_at"`
		Signature string `json:"signature"`
	}
	if err := decodeBody(request, &input); err != nil {
		return response(400, `{"error":"invalid activity request"}`)
	}
	now := time.Now().UnixMilli()
	if input.IssuedAt < now-60000 || input.IssuedAt > now+5000 {
		return response(401, `{"error":"expired activity request"}`)
	}
	publicKey, _, err := store.ReadAccessPolicy(ctx, door)
	if err != nil {
		log.Printf("read activity owner: %v", err)
		return response(500, `{"error":"could not read door owner"}`)
	}
	message := request.RawPath + "\n" + door + "\n" + strconv.FormatInt(input.IssuedAt, 10)
	if publicKey == "" || !validOwnerSignature(publicKey, input.Signature, message) {
		return response(401, `{"error":"invalid owner signature"}`)
	}
	entries, err := activity.RecentActivity(ctx, door)
	if err != nil {
		log.Printf("read access activity: %v", err)
		return response(500, `{"error":"could not load access activity"}`)
	}
	body, err := json.Marshal(map[string][]attempts.ActivityEntry{"entries": entries})
	if err != nil {
		return response(500, `{"error":"could not encode access activity"}`)
	}
	return response(200, string(body))
}
