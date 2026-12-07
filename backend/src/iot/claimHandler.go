package iot

import (
	"context"
	"errors"
	"fmt"
	"regexp"
	"strconv"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

var claimCodePattern = regexp.MustCompile(`^[A-HJ-NP-Z2-9]{8}$`)

type ClaimEvent struct {
	Action    string `json:"action"`
	Code      string `json:"code"`
	ThingName string `json:"thing_name"`
	EventType string `json:"event_type"`
	IssuedAt  int64  `json:"issued_at"`
	ExpiresAt int64  `json:"expires_at"`
}

type ClaimStore struct {
	Client    *dynamodb.Client
	TableName string
}

// HandleClaim accepts only short-lived announcements from the configured IoT rule.
func HandleClaim(ctx context.Context, event ClaimEvent, expectedDoor string, store *ClaimStore) error {
	now := time.Now().Unix()
	if event.EventType != "claim" || event.ThingName == "" || event.ThingName != expectedDoor ||
		!claimCodePattern.MatchString(event.Code) || event.IssuedAt <= 0 ||
		event.IssuedAt/1_000_000 > now+5 || event.IssuedAt/1_000_000 < now-120 ||
		event.ExpiresAt != event.IssuedAt/1_000_000+120 || event.ExpiresAt <= now {
		return fmt.Errorf("invalid or expired claim announcement")
	}
	if event.Action != "start" && event.Action != "cancel" {
		return fmt.Errorf("invalid claim action")
	}
	status := "pending"
	condition := "attribute_not_exists(door) OR #issued < :issued"
	names := map[string]string{"#issued": "issued_at"}
	values := map[string]types.AttributeValue{
		":issued": &types.AttributeValueMemberN{Value: strconv.FormatInt(event.IssuedAt, 10)},
	}
	if event.Action == "cancel" {
		status = "cancelled"
		// A cancel may arrive before its start; keep a tombstone until expiry.
		condition += " OR (#issued = :issued AND #code = :code)"
		names["#code"] = "code"
		values[":code"] = &types.AttributeValueMemberS{Value: event.Code}
	}
	_, err := store.Client.PutItem(ctx, &dynamodb.PutItemInput{
		TableName: aws.String(store.TableName),
		Item: map[string]types.AttributeValue{
			"door":       &types.AttributeValueMemberS{Value: event.ThingName},
			"code":       &types.AttributeValueMemberS{Value: event.Code},
			"status":     &types.AttributeValueMemberS{Value: status},
			"issued_at":  &types.AttributeValueMemberN{Value: strconv.FormatInt(event.IssuedAt, 10)},
			"expires_at": &types.AttributeValueMemberN{Value: strconv.FormatInt(event.ExpiresAt, 10)},
		},
		ConditionExpression:       aws.String(condition),
		ExpressionAttributeNames:  names,
		ExpressionAttributeValues: values,
	})
	var stale *types.ConditionalCheckFailedException
	if errors.As(err, &stale) {
		return nil // QoS 1 duplicates and out-of-order older windows are harmless.
	}
	return err
}
