package http

import (
	"context"
	"encoding/json"
	"errors"
	"log"
	"strconv"
	"strings"
	"time"

	"github.com/aws/aws-lambda-go/events"

	"secure_door_iot2/backend/src/dynamodb/doorSync"
)

// Read or save the ordered policy after checking the paired owner's signature.
func handleAccessSettings(ctx context.Context, request events.LambdaFunctionURLRequest, door string, store DoorSyncStore) events.LambdaFunctionURLResponse {
	var input struct {
		IssuedAt  int64    `json:"issued_at"`
		Signature string   `json:"signature"`
		Methods   []string `json:"methods"`
	}
	if err := decodeBody(request, &input); err != nil {
		return response(400, `{"error":"invalid settings request"}`)
	}
	now := time.Now().UnixMilli()
	if input.IssuedAt < now-60000 || input.IssuedAt > now+5000 {
		return response(401, `{"error":"expired settings request"}`)
	}

	publicKey, methods, err := store.ReadAccessPolicy(ctx, door)
	if err != nil {
		log.Printf("read access settings: %v", err)
		return response(500, `{"error":"could not read access settings"}`)
	}
	if publicKey == "" {
		return response(409, `{"error":"door not paired"}`)
	}

	message := request.RawPath + "\n" + door + "\n" + strconv.FormatInt(input.IssuedAt, 10)
	saving := request.RawPath == "/access/settings/save"
	if saving {
		message += "\n" + strings.Join(input.Methods, ",")
	}
	if !validOwnerSignature(publicKey, input.Signature, message) {
		return response(401, `{"error":"invalid owner signature"}`)
	}
	if saving {
		switch strings.Join(input.Methods, ",") {
		case "rfid", "rfid,totp", "rfid,pin", "rfid,totp,pin":
		default:
			return response(400, `{"error":"methods must be RFID first, then optional TOTP and PIN"}`)
		}
		// Reject array elements that smuggle multiple methods through the signed format.
		for _, method := range input.Methods {
			if strings.Contains(method, ",") {
				return response(400, `{"error":"invalid access method"}`)
			}
		}
		if err := store.SaveAccessPolicy(ctx, door, publicKey, input.Methods, input.IssuedAt); err != nil {
			if errors.Is(err, doorsync.ErrSyncUnavailable) {
				return response(409, `{"error":"settings changed; try again"}`)
			}
			log.Printf("save access settings: %v", err)
			return response(500, `{"error":"could not save access settings"}`)
		}
		methods = input.Methods
	}
	body, err := json.Marshal(map[string][]string{"methods": methods})
	if err != nil {
		return response(500, `{"error":"could not encode access settings"}`)
	}
	return response(200, string(body))
}
