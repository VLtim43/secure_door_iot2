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

var ErrSyncUnavailable = errors.New("sync unavailable")

// SaveSyncWindow stores the latest window; cancellations also block late start messages.
func (store *Store) SaveSyncWindow(ctx context.Context, door, code, action string, issuedAt, expiresAt int64) error {
	status := "pending"
	windowCondition := "#issued < :issued"
	names := map[string]string{"#issued": "issued_at", "#status": "status"}
	values := map[string]types.AttributeValue{
		":issued":   &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
		":accepted": &types.AttributeValueMemberS{Value: "accepted"},
	}
	if action == "cancel" {
		status = "cancelled"
		// A cancel may arrive before its start; keep a tombstone until expiry.
		windowCondition += " OR (#issued = :issued AND #code = :code)"
		names["#code"] = "code"
		values[":code"] = &types.AttributeValueMemberS{Value: code}
	}
	// MQTT updates cannot reopen or cancel an accepted sync window.
	condition := "attribute_not_exists(door) OR (#status <> :accepted AND (" + windowCondition + "))"
	_, err := store.Client.PutItem(ctx, &awsdynamodb.PutItemInput{
		TableName: aws.String(store.SyncTable),
		Item: map[string]types.AttributeValue{
			"door":       &types.AttributeValueMemberS{Value: door},
			"code":       &types.AttributeValueMemberS{Value: code},
			"status":     &types.AttributeValueMemberS{Value: status},
			"issued_at":  &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
			"expires_at": &types.AttributeValueMemberN{Value: strconv.FormatInt(expiresAt, 10)},
		},
		ConditionExpression:       aws.String(condition),
		ExpressionAttributeNames:  names,
		ExpressionAttributeValues: values,
	})
	var stale *types.ConditionalCheckFailedException
	if errors.As(err, &stale) {
		return nil // QoS 1 duplicates and older windows are harmless.
	}
	return err
}

// AcceptSync marks an active sync window accepted and creates its owner together.
func (store *Store) AcceptSync(ctx context.Context, door, code, publicKey string) error {
	now := strconv.FormatInt(time.Now().Unix(), 10)
	_, err := store.Client.TransactWriteItems(ctx, &awsdynamodb.TransactWriteItemsInput{
		TransactItems: []types.TransactWriteItem{
			{Update: &types.Update{
				TableName: aws.String(store.SyncTable),
				Key: map[string]types.AttributeValue{
					"door": &types.AttributeValueMemberS{Value: door},
				},
				UpdateExpression:    aws.String("SET #status = :accepted"),
				ConditionExpression: aws.String("#status = :pending AND #code = :code AND expires_at > :now"),
				ExpressionAttributeNames: map[string]string{
					"#status": "status",
					"#code":   "code",
				},
				ExpressionAttributeValues: map[string]types.AttributeValue{
					":pending":  &types.AttributeValueMemberS{Value: "pending"},
					":accepted": &types.AttributeValueMemberS{Value: "accepted"},
					":code":     &types.AttributeValueMemberS{Value: code},
					":now":      &types.AttributeValueMemberN{Value: now},
				},
			}},
			{Put: &types.Put{
				TableName: aws.String(store.OwnersTable),
				Item: map[string]types.AttributeValue{
					"door":       &types.AttributeValueMemberS{Value: door},
					"public_key": &types.AttributeValueMemberS{Value: publicKey},
				},
				ConditionExpression: aws.String("attribute_not_exists(door)"),
			}},
		},
	})
	var cancelled *types.TransactionCanceledException
	if errors.As(err, &cancelled) {
		for _, reason := range cancelled.CancellationReasons {
			if aws.ToString(reason.Code) == "ConditionalCheckFailed" {
				return ErrSyncUnavailable
			}
		}
	}
	return err
}
