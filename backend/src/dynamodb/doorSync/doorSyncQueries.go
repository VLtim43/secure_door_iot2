package doorsync

import (
	"context"
	"errors"
	"strconv"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	awsdynamodb "github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

var ErrSyncUnavailable = errors.New("sync unavailable")

// Queries manages sync windows and owner keys in DynamoDB.
type Queries struct {
	awsClient   *awsdynamodb.Client
	syncTable   string
	ownersTable string
}

// NewQueries binds the door sync tables to the shared AWS SDK client.
func NewQueries(awsClient *awsdynamodb.Client, syncTable, ownersTable string) *Queries {
	return &Queries{awsClient: awsClient, syncTable: syncTable, ownersTable: ownersTable}
}

// SaveSyncWindowFromMQTT records a start or cancellation received from the door.
func (queries *Queries) SaveSyncWindowFromMQTT(ctx context.Context, door, code, action string, issuedAt, expiresAt int64) error {
	status := "pending"
	// A start can overwrite an older window, but can't reopen the same one.
	windowCondition := "#issued < :issued"
	names := map[string]string{"#issued": "issued_at", "#status": "status"}
	values := map[string]types.AttributeValue{
		":issued":   &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
		":accepted": &types.AttributeValueMemberS{Value: "accepted"},
	}
	if action == "cancel" {
		status = "cancelled"
		// Allow cancellation of the same window and keep the record to block a late start.
		windowCondition += " OR (#issued = :issued AND #code = :code)"
		names["#code"] = "code"
		values[":code"] = &types.AttributeValueMemberS{Value: code}
	}
	// MQTT updates cannot reopen or cancel an accepted sync window.
	condition := "attribute_not_exists(door) OR (#status <> :accepted AND (" + windowCondition + "))"
	_, err := queries.awsClient.PutItem(ctx, &awsdynamodb.PutItemInput{
		TableName: aws.String(queries.syncTable),
		Item: map[string]types.AttributeValue{
			"door":       &types.AttributeValueMemberS{Value: door},
			"code":       &types.AttributeValueMemberS{Value: code},
			"status":     &types.AttributeValueMemberS{Value: status},
			"issued_at":  &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
			"expires_at": &types.AttributeValueMemberN{Value: strconv.FormatInt(expiresAt, 10)},
		},
		ConditionExpression:       aws.String(condition),
		ExpressionAttributeNames:  names,
		ExpressionAttributeValues: values,
	})
	var stale *types.ConditionalCheckFailedException
	if errors.As(err, &stale) {
		return nil // QoS 1 duplicates and older windows are harmless.
	}
	return err
}

// AcceptSyncFromHTTP completes an app's sync request and registers the door's owner key.
func (queries *Queries) AcceptSyncFromHTTP(ctx context.Context, door, code, publicKey string) error {
	// Accept only the matching pending window while its code is still valid.
	acceptWindow := &types.Update{
		TableName: aws.String(queries.syncTable),
		Key: map[string]types.AttributeValue{
			"door": &types.AttributeValueMemberS{Value: door},
		},
		UpdateExpression:    aws.String("SET #status = :accepted"),
		ConditionExpression: aws.String("#status = :pending AND #code = :code AND expires_at > :now"),
		ExpressionAttributeNames: map[string]string{
			"#status": "status",
			"#code":   "code",
		},
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":pending":  &types.AttributeValueMemberS{Value: "pending"},
			":accepted": &types.AttributeValueMemberS{Value: "accepted"},
			":code":     &types.AttributeValueMemberS{Value: code},
			":now":      &types.AttributeValueMemberN{Value: strconv.FormatInt(time.Now().Unix(), 10)},
		},
	}

	// Create the owner record only if the door doesn't already have one.
	registerOwner := &types.Put{
		TableName: aws.String(queries.ownersTable),
		Item: map[string]types.AttributeValue{
			"door":       &types.AttributeValueMemberS{Value: door},
			"public_key": &types.AttributeValueMemberS{Value: publicKey},
		},
		ConditionExpression: aws.String("attribute_not_exists(door)"),
	}

	// Commit both writes together so a sync can't succeed without saving the owner.
	_, err := queries.awsClient.TransactWriteItems(ctx, &awsdynamodb.TransactWriteItemsInput{
		TransactItems: []types.TransactWriteItem{
			{Update: acceptWindow},
			{Put: registerOwner},
		},
	})

	// Tell the HTTP handler if a write condition rejected the request.
	var cancelled *types.TransactionCanceledException
	if !errors.As(err, &cancelled) {
		return err
	}
	for _, reason := range cancelled.CancellationReasons {
		if aws.ToString(reason.Code) == "ConditionalCheckFailed" {
			return ErrSyncUnavailable
		}
	}
	return err
}

// Read the paired owner's public key and optional TOTP secret.
func (queries *Queries) ReadOwnerCredentials(ctx context.Context, door string) (string, string, error) {
	result, err := queries.awsClient.GetItem(ctx, &awsdynamodb.GetItemInput{
		TableName:      aws.String(queries.ownersTable),
		Key:            map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConsistentRead: aws.Bool(true),
	})
	if err != nil {
		return "", "", err
	}
	publicKey, _ := result.Item["public_key"].(*types.AttributeValueMemberS)
	if publicKey == nil {
		return "", "", nil
	}
	secret, _ := result.Item["totp_secret"].(*types.AttributeValueMemberS)
	if secret == nil {
		return publicKey.Value, "", nil
	}
	return publicKey.Value, secret.Value, nil
}

// Delete owner and sync window together, only for the current owner.
func (queries *Queries) DeletePairing(ctx context.Context, door, publicKey string) error {
	_, err := queries.awsClient.TransactWriteItems(ctx, &awsdynamodb.TransactWriteItemsInput{
		TransactItems: []types.TransactWriteItem{
			{Delete: &types.Delete{
				TableName:           aws.String(queries.ownersTable),
				Key:                 map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
				ConditionExpression: aws.String("public_key = :owner"),
				ExpressionAttributeValues: map[string]types.AttributeValue{
					":owner": &types.AttributeValueMemberS{Value: publicKey},
				},
			}},
			{Delete: &types.Delete{
				TableName: aws.String(queries.syncTable),
				Key:       map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
			}},
		},
	})
	var cancelled *types.TransactionCanceledException
	if errors.As(err, &cancelled) {
		for _, reason := range cancelled.CancellationReasons {
			if aws.ToString(reason.Code) == "ConditionalCheckFailed" {
				return ErrSyncUnavailable
			}
		}
	}
	return err
}

// Read only an enrolled TOTP secret for access checks, never an unconfirmed one.
func (queries *Queries) ReadConfirmedTOTP(ctx context.Context, door string) (string, string, error) {
	result, err := queries.awsClient.GetItem(ctx, &awsdynamodb.GetItemInput{
		TableName:            aws.String(queries.ownersTable),
		Key:                  map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConsistentRead:       aws.Bool(true),
		ProjectionExpression: aws.String("public_key, totp_secret, totp_confirmed"),
	})
	if err != nil {
		return "", "", err
	}
	owner, ok := result.Item["public_key"].(*types.AttributeValueMemberS)
	if !ok {
		return "", "", nil
	}
	confirmed, ok := result.Item["totp_confirmed"].(*types.AttributeValueMemberBOOL)
	if !ok || !confirmed.Value {
		return owner.Value, "", nil
	}
	secret, ok := result.Item["totp_secret"].(*types.AttributeValueMemberS)
	if !ok {
		return owner.Value, "", nil
	}
	return owner.Value, secret.Value, nil
}

// Keep one secret per owner so retries and concurrent setup requests display the same value.
func (queries *Queries) SaveTOTPSecret(ctx context.Context, door, publicKey, candidate string) (string, error) {
	result, err := queries.awsClient.UpdateItem(ctx, &awsdynamodb.UpdateItemInput{
		TableName:           aws.String(queries.ownersTable),
		Key:                 map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConditionExpression: aws.String("public_key = :owner"),
		UpdateExpression:    aws.String("SET totp_secret = if_not_exists(totp_secret, :secret)"),
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":owner":  &types.AttributeValueMemberS{Value: publicKey},
			":secret": &types.AttributeValueMemberS{Value: candidate},
		},
		ReturnValues: types.ReturnValueAllNew,
	})
	var ownerChanged *types.ConditionalCheckFailedException
	if errors.As(err, &ownerChanged) {
		return "", ErrSyncUnavailable
	}
	if err != nil {
		return "", err
	}
	secret, ok := result.Attributes["totp_secret"].(*types.AttributeValueMemberS)
	if !ok {
		return "", errors.New("invalid stored TOTP secret")
	}
	return secret.Value, nil
}

// Mark the verified secret as confirmed only if it still belongs to this owner.
func (queries *Queries) ConfirmTOTPSecret(ctx context.Context, door, publicKey, secret string) error {
	_, err := queries.awsClient.UpdateItem(ctx, &awsdynamodb.UpdateItemInput{
		TableName:           aws.String(queries.ownersTable),
		Key:                 map[string]types.AttributeValue{"door": &types.AttributeValueMemberS{Value: door}},
		ConditionExpression: aws.String("public_key = :owner AND totp_secret = :secret"),
		UpdateExpression:    aws.String("SET totp_confirmed = :confirmed"),
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":owner":     &types.AttributeValueMemberS{Value: publicKey},
			":secret":    &types.AttributeValueMemberS{Value: secret},
			":confirmed": &types.AttributeValueMemberBOOL{Value: true},
		},
	})
	var setupChanged *types.ConditionalCheckFailedException
	if errors.As(err, &setupChanged) {
		return ErrSyncUnavailable
	}
	return err
}

// Remove TOTP and make RFID the active policy in one owner-checked write.
func (queries *Queries) RevokeTOTP(ctx context.Context, door, publicKey string, issuedAt int64) error {
	_, err := queries.awsClient.UpdateItem(ctx, &awsdynamodb.UpdateItemInput{
		TableName: aws.String(queries.ownersTable),
		Key: map[string]types.AttributeValue{
			"door": &types.AttributeValueMemberS{Value: door},
		},
		ConditionExpression: aws.String("public_key = :owner"),
		UpdateExpression:    aws.String("SET access_methods = :rfid, access_policy_issued_at = :issued REMOVE totp_secret, totp_confirmed"),
		ExpressionAttributeValues: map[string]types.AttributeValue{
			":owner":  &types.AttributeValueMemberS{Value: publicKey},
			":rfid":   &types.AttributeValueMemberL{Value: []types.AttributeValue{&types.AttributeValueMemberS{Value: "rfid"}}},
			":issued": &types.AttributeValueMemberN{Value: strconv.FormatInt(issuedAt, 10)},
		},
	})
	var ownerChanged *types.ConditionalCheckFailedException
	if errors.As(err, &ownerChanged) {
		return ErrSyncUnavailable
	}
	return err
}
