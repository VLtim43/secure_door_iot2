package attempts

import (
	"context"
	"errors"
	"fmt"
	"strconv"
	"strings"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

var ErrNotFound = errors.New("attempt not found")
var ErrClosed = errors.New("attempt changed or expired")

type Attempt struct {
	Door, RequestID, UID, Owner, Result, Reason string
	Methods                                     []string
	Step                                        int
	Deadline, ExpiresAt                         int64
}

type Queries struct {
	client *dynamodb.Client
	table  string
}

// NewQueries binds access attempts to the shared DynamoDB client.
func NewQueries(client *dynamodb.Client, table string) *Queries {
	return &Queries{client: client, table: table}
}

func text(value string) types.AttributeValue { return &types.AttributeValueMemberS{Value: value} }
func number(value int64) types.AttributeValue {
	return &types.AttributeValueMemberN{Value: strconv.FormatInt(value, 10)}
}
func key(door, id string) map[string]types.AttributeValue {
	return map[string]types.AttributeValue{"door": text(door), "request_id": text(id)}
}

// Create an attempt once; duplicate card messages cannot restart its deadline.
func (q *Queries) Create(ctx context.Context, a Attempt) error {
	now := time.Now().Unix()
	item := key(a.Door, a.RequestID)
	item["uid"], item["owner"] = text(a.UID), text(a.Owner)
	item["methods"], item["step"] = text(strings.Join(a.Methods, ",")), number(int64(a.Step))
	item["deadline"], item["expires_at"] = number(a.Deadline), number(a.ExpiresAt)
	item["result"], item["reason"] = text(a.Result), text(a.Reason)
	item["started_at"], item["ttl"] = number(now), number(now+7*24*3600)
	if a.Result != "next" {
		item["completed_at"] = number(now)
	}
	_, err := q.client.PutItem(ctx, &dynamodb.PutItemInput{
		TableName: aws.String(q.table), Item: item,
		ConditionExpression: aws.String("attribute_not_exists(request_id)"),
	})
	return closedOnConflict(err)
}

// Decode stored attempts strictly so malformed data never becomes a new attempt.
func decode(item map[string]types.AttributeValue) (Attempt, error) {
	var a Attempt
	for name, dest := range map[string]*string{
		"door": &a.Door, "request_id": &a.RequestID, "uid": &a.UID,
		"owner": &a.Owner, "result": &a.Result, "reason": &a.Reason,
	} {
		value, ok := item[name].(*types.AttributeValueMemberS)
		if !ok {
			return a, fmt.Errorf("invalid attempt %s", name)
		}
		*dest = value.Value
	}
	methods, ok := item["methods"].(*types.AttributeValueMemberS)
	if !ok {
		return a, errors.New("invalid attempt methods")
	}
	a.Methods = strings.Split(methods.Value, ",")
	var step int64
	for name, dest := range map[string]*int64{"step": &step, "deadline": &a.Deadline, "expires_at": &a.ExpiresAt} {
		value, ok := item[name].(*types.AttributeValueMemberN)
		if !ok {
			return a, fmt.Errorf("invalid attempt %s", name)
		}
		parsed, err := strconv.ParseInt(value.Value, 10, 64)
		if err != nil {
			return a, err
		}
		*dest = parsed
	}
	a.Step = int(step)
	if a.Step < 1 || a.Step > len(a.Methods) {
		return a, errors.New("invalid attempt step")
	}
	return a, nil
}

// Read a step across stateless Lambda invocations.
func (q *Queries) Read(ctx context.Context, door, id string) (Attempt, error) {
	result, err := q.client.GetItem(ctx, &dynamodb.GetItemInput{
		TableName: aws.String(q.table), Key: key(door, id), ConsistentRead: aws.Bool(true),
	})
	if err != nil {
		return Attempt{}, err
	}
	if len(result.Item) == 0 {
		return Attempt{}, ErrNotFound
	}
	return decode(result.Item)
}

// Advance or close one pending step atomically; timeout closure also works after expiry.
func (q *Queries) Advance(ctx context.Context, old, next Attempt) error {
	now := time.Now().Unix()
	condition := "#result = :pending AND #step = :step AND #deadline = :old_deadline"
	if next.Reason != "timeout" {
		condition += " AND #deadline > :now AND expires_at > :now"
	}
	update := "SET #result = :result, #step = :next, #deadline = :deadline, reason = :reason"
	values := map[string]types.AttributeValue{
		":pending": text("next"), ":result": text(next.Result), ":reason": text(next.Reason),
		":step": number(int64(old.Step)), ":next": number(int64(next.Step)),
		":old_deadline": number(old.Deadline), ":deadline": number(next.Deadline),
	}
	if next.Reason != "timeout" {
		values[":now"] = number(now)
	}
	if next.Result != "next" {
		update += ", completed_at = :completed"
		values[":completed"] = number(now)
	}
	_, err := q.client.UpdateItem(ctx, &dynamodb.UpdateItemInput{
		TableName: aws.String(q.table), Key: key(old.Door, old.RequestID),
		ConditionExpression: aws.String(condition), UpdateExpression: aws.String(update),
		ExpressionAttributeNames:  map[string]string{"#result": "result", "#step": "step", "#deadline": "deadline"},
		ExpressionAttributeValues: values,
	})
	return closedOnConflict(err)
}

// Finalize unattended/offline timeouts; TTL is retention cleanup, not an auth timer.
func (q *Queries) Expire(ctx context.Context, door string) error {
	var start map[string]types.AttributeValue
	for {
		page, err := q.client.Query(ctx, &dynamodb.QueryInput{
			TableName: aws.String(q.table), ExclusiveStartKey: start,
			KeyConditionExpression:    aws.String("door = :door"),
			FilterExpression:          aws.String("#result = :pending AND #deadline <= :now"),
			ExpressionAttributeNames:  map[string]string{"#result": "result", "#deadline": "deadline"},
			ExpressionAttributeValues: map[string]types.AttributeValue{":door": text(door), ":pending": text("next"), ":now": number(time.Now().Unix())},
		})
		if err != nil {
			return err
		}
		for _, item := range page.Items {
			old, err := decode(item)
			if err != nil {
				return err
			}
			next := old
			next.Result, next.Reason = "deny", "timeout"
			if err := q.Advance(ctx, old, next); err != nil && !errors.Is(err, ErrClosed) {
				return err
			}
		}
		start = page.LastEvaluatedKey
		if len(start) == 0 {
			return nil
		}
	}
}

func closedOnConflict(err error) error {
	var conflict *types.ConditionalCheckFailedException
	if errors.As(err, &conflict) {
		return ErrClosed
	}
	return err
}
