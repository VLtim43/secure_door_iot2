package main

import (
	"context"
	"log"
	"os"

	"github.com/aws/aws-lambda-go/lambda"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/config"
	"github.com/aws/aws-sdk-go-v2/service/iotdataplane"

	"secure_door_iot2/backend/src/iot"
)

func main() {
	cfg, err := config.LoadDefaultConfig(context.Background())
	if err != nil {
		log.Fatal(err)
	}

	iotClient := iotdataplane.NewFromConfig(cfg, func(o *iotdataplane.Options) {
		o.BaseEndpoint = aws.String("https://" + os.Getenv("IOT_ENDPOINT"))
	})
	publish := func(ctx context.Context, topic string, payload []byte) error {
		_, err := iotClient.Publish(ctx, &iotdataplane.PublishInput{
			Topic:   aws.String(topic),
			Payload: payload,
			Qos:     1,
		})
		return err
	}

	lambda.Start(func(ctx context.Context, card iot.CardRead) error {
		return iot.HandleCardRead(ctx, card, publish)
	})
}
