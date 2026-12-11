package attempts

import (
	"context"
	"errors"
	"sort"
	"strconv"
	"time"

	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb"
	"github.com/aws/aws-sdk-go-v2/service/dynamodb/types"
)

type ActivityEntry struct {
	StartedAt          int64  `json:"started_at"`
	Result             string `json:"result"`
	Reason             string `json:"reason,omitempty"`
	OpeningCommandedAt int64  `json:"opening_commanded_at,omitempty"`
}

// Query one door's retained records and keep its newest 20 attempts.
func (q *Queries) RecentActivity(ctx context.Context, door string) ([]ActivityEntry, error) {
	const limit = 20
	entries := make([]ActivityEntry, 0, limit)
	pages := dynamodb.NewQueryPaginator(q.client, &dynamodb.QueryInput{
		TableName:                 aws.String(q.table),
		ConsistentRead:            aws.Bool(true),
		KeyConditionExpression:    aws.String("door = :door"),
		FilterExpression:          aws.String("#ttl > :now"),
		ProjectionExpression:      aws.String("started_at, #result, #reason, opening_commanded_at"),
		ExpressionAttributeNames:  map[string]string{"#ttl": "ttl", "#result": "result", "#reason": "reason"},
		ExpressionAttributeValues: map[string]types.AttributeValue{":door": text(door), ":now": number(time.Now().Unix())},
	})
	for pages.HasMorePages() {
		page, err := pages.NextPage(ctx)
		if err != nil {
			return nil, err
		}
		for _, item := range page.Items {
			started, timestampOK := item["started_at"].(*types.AttributeValueMemberN)
			result, resultOK := item["result"].(*types.AttributeValueMemberS)
			if !timestampOK || !resultOK {
				return nil, errors.New("invalid access activity record")
			}
			unix, err := strconv.ParseInt(started.Value, 10, 64)
			if err != nil {
				return nil, err
			}
			entry := ActivityEntry{StartedAt: unix, Result: result.Value}
			if reason, ok := item["reason"].(*types.AttributeValueMemberS); ok {
				entry.Reason = reason.Value
			}
			if opening, ok := item["opening_commanded_at"].(*types.AttributeValueMemberN); ok {
				entry.OpeningCommandedAt, err = strconv.ParseInt(opening.Value, 10, 64)
				if err != nil {
					return nil, err
				}
			}
			entries = append(entries, entry)
		}
		// Request IDs are random, so DynamoDB query order is not chronological.
		sort.SliceStable(entries, func(i, j int) bool {
			return entries[i].StartedAt > entries[j].StartedAt
		})
		if len(entries) > limit {
			entries = entries[:limit]
		}
	}
	return entries, nil
}
