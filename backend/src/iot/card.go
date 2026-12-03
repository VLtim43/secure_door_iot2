package iot

import (
	"context"
	"encoding/json"
	"fmt"
)

type CardRead struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	ThingName string `json:"thing_name"`
}

type Decision struct {
	UID       string `json:"uid"`
	RequestID string `json:"request_id"`
	Decision  string `json:"decision"`
}

func HandleCardRead(ctx context.Context, card CardRead, publish func(context.Context, string, []byte) error) error {
	if card.UID == "" || card.RequestID == "" || card.ThingName == "" {
		return fmt.Errorf("missing UID, request ID, or thing name")
	}

	decision := "no"
	// Hardcoded accepted UID; later to be replaced by DynamoDB.
	if card.UID == "21 B2 D6 06" {
		decision = "yes"
	}

	payload, err := json.Marshal(Decision{
		UID:       card.UID,
		RequestID: card.RequestID,
		Decision:  decision,
	})
	if err != nil {
		return err
	}

	topic := fmt.Sprintf("doors/%s/decision", card.ThingName)
	return publish(ctx, topic, payload)
}
