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

// ActiveCards returns complete snapshot data for the door's offline cache.
func (queries *Queries) ActiveCards(ctx context.Context) ([]string, error) {
	cards := make([]string, 0)
	var startKey map[string]types.AttributeValue
	for {
		result, err := queries.awsClient.Scan(ctx, &awsdynamodb.ScanInput{
			TableName:            aws.String(queries.cardsTable),
			ProjectionExpression: aws.String("RFID_UID, #status"),
			ExpressionAttributeNames: map[string]string{
				"#status": "status",
			},
			ExclusiveStartKey: startKey,
		})
		if err != nil {
			return nil, err
		}
		for _, item := range result.Items {
			uid, uidOK := item["RFID_UID"].(*types.AttributeValueMemberS)
			status, statusOK := item["status"].(*types.AttributeValueMemberS)
			if uidOK && statusOK && status.Value == "active" {
				cards = append(cards, uid.Value)
			}
		}
		if len(result.LastEvaluatedKey) == 0 {
			return cards, nil
		}
		startKey = result.LastEvaluatedKey
	}
}
