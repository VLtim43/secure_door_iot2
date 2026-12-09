package rfid

import (
	"context"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

// Queries looks up RFID permissions in DynamoDB.
type Queries struct {
	awsClient  *awsdynamodb.Client
	cardsTable string
}

// NewQueries binds the RFID allowlist to the shared AWS SDK client.
func NewQueries(awsClient *awsdynamodb.Client, cardsTable string) *Queries {
	return &Queries{awsClient: awsClient, cardsTable: cardsTable}
}

// CardAllowed grants access only when UID exists with status "active".
func (queries *Queries) CardAllowed(ctx context.Context, uid string) (bool, error) {
	result, err := queries.awsClient.GetItem(ctx, &awsdynamodb.GetItemInput{
		TableName: aws.String(queries.cardsTable),
		Key: map[string]types.AttributeValue{
			"RFID_UID": &types.AttributeValueMemberS{Value: uid},
		},
		ConsistentRead: aws.Bool(true),
	})
	if err != nil {
		return false, err
	}
	status, ok := result.Item["status"].(*types.AttributeValueMemberS)
	return ok && status.Value == "active", nil
}
