package http

import (
	"context"
	"encoding/base64"
	"encoding/json"

	"github.com/aws/aws-lambda-go/events"
)

type RequestStore interface {
	AcceptSync(ctx context.Context, door, code, publicKey string) error
}

// HandleRequest routes HTTP requests by method and path.
func HandleRequest(ctx context.Context, request events.LambdaFunctionURLRequest, thingName string, dynamoDBStore RequestStore) events.LambdaFunctionURLResponse {
	if request.RequestContext.HTTP.Method != "POST" {
		return response(405, `{"error":"method not allowed"}`)
	}
	switch request.RawPath {
	case "/sync/accept":
		return acceptSync(ctx, request, thingName, dynamoDBStore)
	default:
		return response(404, `{"error":"not found"}`)
	}
}

// decodeBody parses the JSON body from a Lambda Function URL request.
func decodeBody(request events.LambdaFunctionURLRequest, target any) error {
	body := []byte(request.Body)
	if request.IsBase64Encoded {
		decoded, err := base64.StdEncoding.DecodeString(request.Body)
		if err != nil {
			return err
		}
		body = decoded
	}
	return json.Unmarshal(body, target)
}

// response builds a JSON HTTP response for the Lambda Function URL.
func response(status int, body string) events.LambdaFunctionURLResponse {
	return events.LambdaFunctionURLResponse{
		StatusCode: status,
		Headers:    map[string]string{"content-type": "application/json"},
		Body:       body,
	}
}
