package dynamodb

import (
	"os"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"

	"secure_door_iot2/backend/src/dynamodb/attempts"
	"secure_door_iot2/backend/src/dynamodb/doorSync"
	"secure_door_iot2/backend/src/dynamodb/rfid"
)

// DynamoDBClient groups the queries that share one AWS SDK client.
type DynamoDBClient struct {
	DoorSync *doorsync.Queries
	RFID     *rfid.Queries
	Attempts *attempts.Queries
}

// NewDynamoDBClient creates the AWS SDK client and reads the configured table names.
func NewDynamoDBClient(awsConfig aws.Config) *DynamoDBClient {
	awsClient := awsdynamodb.NewFromConfig(awsConfig)
	return &DynamoDBClient{
		DoorSync: doorsync.NewQueries(awsClient, os.Getenv("SYNC_TABLE"), os.Getenv("OWNERS_TABLE")),
		RFID:     rfid.NewQueries(awsClient, os.Getenv("CARDS_TABLE")),
		Attempts: attempts.NewQueries(awsClient, os.Getenv("ATTEMPTS_TABLE")),
	}
}
