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

// HandleCardRead checks the card and publishes a yes/no decision to the door.
func HandleCardRead(ctx context.Context, card CardRead, checkCard func(context.Context, string) (bool, error), publish func(context.Context, string, []byte) error) error {
	if card.UID == "" || card.RequestID == "" || card.ThingName == "" {
		return fmt.Errorf("missing UID, request ID, or thing name")
	}

	found, err := checkCard(ctx, card.UID)
	if err != nil {
		return fmt.Errorf("look up card: %w", err)
	}

	decision := "no"

	if found {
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
