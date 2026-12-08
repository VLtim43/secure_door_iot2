package main

import (
	"context"
	"encoding/json"
	"log"
	"os"

	"github.com/aws/aws-lambda-go/lambda"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/config"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	storedb "secure_door_iot2/backend/src/dynamodb"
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

	// initialize database
	dynamoDBStore := &storedb.Store{
		Client:        awsdynamodb.NewFromConfig(awsConfig),
		CardsTable:    os.Getenv("CARDS_TABLE"),
		PairingsTable: os.Getenv("PAIRINGS_TABLE"),
		ClaimsTable:   os.Getenv("CLAIMS_TABLE"),
	}

	// Publish backend decisions and pairing updates through AWS IoT.
	publishMQTTTopic := func(ctx context.Context, topic string, payload []byte) error {
		_, err := iotClient.Publish(ctx, &iotdataplane.PublishInput{
			Topic:   aws.String(topic),
			Payload: payload,
			Qos:     1,
		})
		return err
	}

	// Both IoT rules and HTTP URLs invoke this Lambda with different event shapes.
	lambda.Start(func(ctx context.Context, event json.RawMessage) (any, error) {
		return eventHandler(ctx, event, dynamoDBStore, publishMQTTTopic)
	})
}
