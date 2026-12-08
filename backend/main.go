package main

import (
	"context"
	"encoding/json"
	"log"
	"os"

	"github.com/aws/aws-lambda-go/lambda"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/config"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	"secure_door_iot2/backend/src/dynamodb"
	"secure_door_iot2/backend/src/events"
	"secure_door_iot2/backend/src/events/iot"
)

// main creates AWS clients once, then starts the shared Lambda handler.
func main() {

	// load default AWS configs
	awsConfig, err := config.LoadDefaultConfig(context.Background())
	if err != nil {
		log.Fatal(err)
	}

	// create AWS client
	iotClient := iotdataplane.NewFromConfig(awsConfig, func(o *iotdataplane.Options) {
		o.BaseEndpoint = aws.String("https://" + os.Getenv("IOT_ENDPOINT"))
	})

	dynamoDBClient := dynamodb.NewDynamoDBClient(awsConfig)
	publishMQTTTopic := iot.NewTopicPublisher(iotClient)

	// Both IoT rules and HTTP URLs invoke this Lambda with different event shapes.
	lambda.Start(func(ctx context.Context, event json.RawMessage) (any, error) {
		return events.EventHandler(ctx, event, dynamoDBClient, publishMQTTTopic)
	})
}
