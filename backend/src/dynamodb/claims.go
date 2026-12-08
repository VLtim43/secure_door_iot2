package dynamodb

import (
	"context"
	"errors"
	"strconv"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

// SaveClaim stores the latest window; cancellations also block late start messages.
func (store *Store) SaveClaim(ctx context.Context, door, code, action string, issuedAt, expiresAt int64) error {
	status := "pending"
	condition := "attribute_not_exists(door) OR #issued < :issued"
	names := map[string]string{"#issued": "issued_at"}
	values := map[string]types.AttributeValue{
		":issued": &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
	}
	if action == "cancel" {
		status = "cancelled"
		// A cancel may arrive before its start; keep a tombstone until expiry.
		condition += " OR (#issued = :issued AND #code = :code)"
		names["#code"] = "code"
		values[":code"] = &types.AttributeValueMemberS{Value: code}
	}
	_, err := store.Client.PutItem(ctx, &awsdynamodb.PutItemInput{
		TableName: aws.String(store.ClaimsTable),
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
