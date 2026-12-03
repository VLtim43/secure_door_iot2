package http

import "github.com/aws/aws-lambda-go/events"

// HandleRequest responds to HTTP events; pairing logic is not added yet.
func HandleRequest(request events.LambdaFunctionURLRequest) events.LambdaFunctionURLResponse {
	// Pairing endpoint will be implemented here later.
	return events.LambdaFunctionURLResponse{
		StatusCode: 200,
		Headers:    map[string]string{"content-type": "application/json"},
		Body:       `{"status":"ok"}`,
	}
}
