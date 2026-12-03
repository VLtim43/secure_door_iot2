package main

import (
	"context"
	"encoding/json"
	"strings"
	"testing"
)

func TestQRRequestPublishesCode(t *testing.T) {
	t.Setenv("THING_NAME", "secure-door-01")
	event := Event{Version: "2.0", RawPath: "/qr"}
	event.RequestContext.HTTP.Method = "POST"

	var topic string
	var request QRRequest
	publish := func(_ context.Context, publishedTopic string, payload []byte) error {
		topic = publishedTopic
		return json.Unmarshal(payload, &request)
	}

	response := handleQRRequest(context.Background(), event, publish)
	if response.StatusCode != 202 || topic != "doors/secure-door-01/qr/show" {
		t.Fatalf("status=%d topic=%q", response.StatusCode, topic)
	}
	if len(request.RequestID) != 16 || len(request.Text) != 16 || request.TTLSeconds != 30 {
		t.Fatalf("invalid QR request: %+v", request)
	}
	if strings.Contains(response.Body, request.Text) {
		t.Fatal("HTTP response must not expose QR code")
	}
}

func TestQRRequestRejectsGet(t *testing.T) {
	t.Setenv("THING_NAME", "secure-door-01")
	event := Event{Version: "2.0", RawPath: "/qr"}
	event.RequestContext.HTTP.Method = "GET"

	publish := func(_ context.Context, _ string, _ []byte) error {
		t.Fatal("unexpected publish")
		return nil
	}
	if response := handleQRRequest(context.Background(), event, publish); response.StatusCode != 404 {
		t.Fatalf("status=%d, want 404", response.StatusCode)
	}
}

func TestCardReadStillPublishesDecision(t *testing.T) {
	for _, tc := range []struct{ uid, want string }{
		{"21 B2 D6 06", "yes"},
		{"00 00 00 00", "no"},
	} {
		t.Run(tc.want, func(t *testing.T) {
			var topic string
			var decision Decision
			publish := func(_ context.Context, publishedTopic string, payload []byte) error {
				topic = publishedTopic
				return json.Unmarshal(payload, &decision)
			}
			card := CardRead{UID: tc.uid, RequestID: "request-1", ThingName: "secure-door-01"}
			if err := handleCardRead(context.Background(), card, publish); err != nil {
				t.Fatal(err)
			}
			if topic != "doors/secure-door-01/decision" ||
				decision.Decision != tc.want || decision.UID != tc.uid ||
				decision.RequestID != card.RequestID {
				t.Fatalf("topic=%q decision=%+v", topic, decision)
			}
		})
	}
}
