package doorsync

import (
	"context"
	"errors"
	"strconv"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

// Read the door's ordered methods, defaulting to RFID for existing owners.
func (queries *Queries) ReadAccessPolicy(ctx context.Context, door string) (string, []string, error) {
	result, err := queries.awsClient.GetItem(ctx, &awsdynamodb.GetItemInput{
		TableName:            aws.String(queries.ownersTable),
		Key:                  map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConsistentRead:       aws.Bool(true),
		ProjectionExpression: aws.String("public_key, access_methods"),
	})
	if err != nil {
		return "", nil, err
	}
	publicKey, _ := result.Item["public_key"].(*types.AttributeValueMemberS)
	if publicKey == nil {
		return "", nil, nil
	}
	value, exists := result.Item["access_methods"]
	if !exists {
		return publicKey.Value, []string{"rfid"}, nil
	}
	list, ok := value.(*types.AttributeValueMemberL)
	if !ok {
		return "", nil, errors.New("invalid stored access methods")
	}
	methods := make([]string, 0, len(list.Value))
	for _, value := range list.Value {
		method, ok := value.(*types.AttributeValueMemberS)
		if !ok {
			return "", nil, errors.New("invalid stored access method")
		}
		methods = append(methods, method.Value)
	}
	return publicKey.Value, methods, nil
}

// Update only the policy fields and reject older writes or changed owners.
func (queries *Queries) SaveAccessPolicy(ctx context.Context, door, publicKey string, methods []string, issuedAt int64) error {
	list := make([]types.AttributeValue, 0, len(methods))
	for _, method := range methods {
		list = append(list, &types.AttributeValueMemberS{Value: method})
	}
	_, err := queries.awsClient.UpdateItem(ctx, &awsdynamodb.UpdateItemInput{
		TableName:           aws.String(queries.ownersTable),
		Key:                 map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConditionExpression: aws.String("public_key = :owner AND (attribute_not_exists(access_policy_issued_at) OR access_policy_issued_at < :issued OR (access_policy_issued_at = :issued AND access_methods = :methods))"),
		UpdateExpression:    aws.String("SET access_methods = :methods, access_policy_issued_at = :issued"),
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":owner":   &types.AttributeValueMemberS{Value: publicKey},
			":methods": &types.AttributeValueMemberL{Value: list},
			":issued":  &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
		},
	})
	var stale *types.ConditionalCheckFailedException
	if errors.As(err, &stale) {
		return ErrSyncUnavailable
	}
	return err
}
