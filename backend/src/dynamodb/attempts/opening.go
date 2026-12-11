package attempts

import (
	"context"
	"errors"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

// Record the first opening command on a retained grant without changing its outcome.
func (q *Queries) RecordOpeningCommand(ctx context.Context, door, id string, commandedAt, clockSkew int64) error {
	_, err := q.client.UpdateItem(ctx, &dynamodb.UpdateItemInput{
		TableName:           aws.String(q.table),
		Key:                 key(door, id),
		ConditionExpression: aws.String("#result = :grant AND #ttl > :now AND completed_at <= :latest_completion AND #deadline >= :earliest_deadline AND attribute_not_exists(opening_commanded_at)"),
		UpdateExpression:    aws.String("SET opening_commanded_at = :commanded"),
		ExpressionAttributeNames: map[string]string{
			"#result": "result", "#ttl": "ttl", "#deadline": "deadline",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":grant":             text("grant"),
			":now":               number(time.Now().Unix()),
			":latest_completion": number(commandedAt + clockSkew),
			":earliest_deadline": number(commandedAt - clockSkew),
			":commanded":         number(commandedAt),
		},
	})
	var ignored *types.ConditionalCheckFailedException
	if errors.As(err, &ignored) {
		return nil // Duplicate or unrelated reports must not create or change an attempt.
	}
	return err
}
