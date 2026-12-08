package dynamodb

import (
	"context"
	"errors"
	"strconv"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

var ErrPairingExists = errors.New("pairing already active or confirmed")
var ErrInvalidCode = errors.New("invalid or expired pairing code")
var ErrPairingNotPending = errors.New("no pending pairing to cancel")
var ErrPairingNotConfirmed = errors.New("confirmed pairing not found or key does not match")

// StartPairing saves the key for this device until confirmation or expiry.
func (store *Store) StartPairing(ctx context.Context, deviceID, door, key string) error {
	now := time.Now().Unix()
	_, err := store.Client.PutItem(ctx, &awsdynamodb.PutItemInput{
		TableName: aws.String(store.PairingsTable),
		Item: map[string]types.AttributeValue{
			"device_id":  &types.AttributeValueMemberS{Value: deviceID},
			"door":       &types.AttributeValueMemberS{Value: door},
			"shared_key": &types.AttributeValueMemberS{Value: key},
			"status":     &types.AttributeValueMemberS{Value: "pending"},
			"expires_at": &types.AttributeValueMemberN{Value: strconv.FormatInt(now+120, 10)},
		},
		ConditionExpression: aws.String("attribute_not_exists(device_id) OR (#status = :pending AND #expiry < :now)"),
		ExpressionAttributeNames: map[string]string{
			"#status": "status",
			"#expiry": "expires_at",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":pending": &types.AttributeValueMemberS{Value: "pending"},
			":now":     &types.AttributeValueMemberN{Value: strconv.FormatInt(now, 10)},
		},
	})
	var conflict *types.ConditionalCheckFailedException
	if errors.As(err, &conflict) {
		return ErrPairingExists
	}
	return err
}

// ConfirmPairing atomically verifies the code and keeps the confirmed shared key.
func (store *Store) ConfirmPairing(ctx context.Context, deviceID, code string) error {
	_, err := store.Client.UpdateItem(ctx, &awsdynamodb.UpdateItemInput{
		TableName: aws.String(store.PairingsTable),
		Key: map[string]types.AttributeValue{
			"device_id": &types.AttributeValueMemberS{Value: deviceID},
		},
		UpdateExpression:    aws.String("SET #status = :confirmed REMOVE #expiry"),
		ConditionExpression: aws.String("#status = :pending AND #key = :code AND #expiry > :now"),
		ExpressionAttributeNames: map[string]string{
			"#status": "status",
			"#key":    "shared_key",
			"#expiry": "expires_at",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":pending":   &types.AttributeValueMemberS{Value: "pending"},
			":confirmed": &types.AttributeValueMemberS{Value: "confirmed"},
			":code":      &types.AttributeValueMemberS{Value: code},
			":now":       &types.AttributeValueMemberN{Value: strconv.FormatInt(time.Now().Unix(), 10)},
		},
	})
	var invalid *types.ConditionalCheckFailedException
	if errors.As(err, &invalid) {
		return ErrInvalidCode
	}
	return err
}

// CancelPairing removes only an unconfirmed pairing for this device.
func (store *Store) CancelPairing(ctx context.Context, deviceID string) error {
	_, err := store.Client.DeleteItem(ctx, &awsdynamodb.DeleteItemInput{
		TableName: aws.String(store.PairingsTable),
		Key: map[string]types.AttributeValue{
			"device_id": &types.AttributeValueMemberS{Value: deviceID},
		},
		ConditionExpression: aws.String("#status = :pending"),
		ExpressionAttributeNames: map[string]string{
			"#status": "status",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":pending": &types.AttributeValueMemberS{Value: "pending"},
		},
	})
	var notPending *types.ConditionalCheckFailedException
	if errors.As(err, &notPending) {
		return ErrPairingNotPending
	}
	return err
}

// UnpairDevice removes a confirmed pairing only when its saved key matches.
func (store *Store) UnpairDevice(ctx context.Context, deviceID, code string) error {
	_, err := store.Client.DeleteItem(ctx, &awsdynamodb.DeleteItemInput{
		TableName: aws.String(store.PairingsTable),
		Key: map[string]types.AttributeValue{
			"device_id": &types.AttributeValueMemberS{Value: deviceID},
		},
		ConditionExpression: aws.String("#status = :confirmed AND #key = :code"),
		ExpressionAttributeNames: map[string]string{
			"#status": "status",
			"#key":    "shared_key",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":confirmed": &types.AttributeValueMemberS{Value: "confirmed"},
			":code":      &types.AttributeValueMemberS{Value: code},
		},
	})
	var notConfirmed *types.ConditionalCheckFailedException
	if errors.As(err, &notConfirmed) {
		return ErrPairingNotConfirmed
	}
	return err
}
