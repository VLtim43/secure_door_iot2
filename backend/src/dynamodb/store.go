package dynamodb

import (
	"context"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

// Store groups the door's DynamoDB tables behind one query interface.
type Store struct {
	Client        *awsdynamodb.Client
	CardsTable    string
	PairingsTable string
	ClaimsTable   string
}

// CardAllowed checks the allowlist with a strongly consistent read.
func (store *Store) CardAllowed(ctx context.Context, uid string) (bool, error) {
	result, err := store.Client.GetItem(ctx, &awsdynamodb.GetItemInput{
		TableName:      aws.String(store.CardsTable),
		Key:            map[string]types.AttributeValue{"RFID_UID": &types.AttributeValueMemberS{Value: uid}},
		ConsistentRead: aws.Bool(true),
	})
	if err != nil {
		return false, err
	}
	return len(result.Item) > 0, nil
}
