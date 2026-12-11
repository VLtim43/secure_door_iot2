# Backend

One Go Lambda handles POST requests from the app, MQTT events from the door, and
a scheduled timeout sweep. Deployment is separate from building:

```bash
go build ./...
```

From the repository root, package with `bash backend/build.sh`, review
`terraform -chdir=terraform plan`, then apply when ready. Deploy the matching ESP32
firmware too; the new decision protocol is not compatible with legacy firmware.
Applying also deletes the removed, unused legacy `pairings` table.

## Storage

Terraform creates door-prefixed tables:

- `door-sync`: temporary pairing windows keyed by `door`.
- `owners`: owner key, TOTP enrollment, and ordered access policy keyed by `door`.
- `allowed-cards`: active/revoked cards keyed by `RFID_UID`.
- `access-attempts`: policy snapshot and outcome keyed by `door` and `request_id`.
  Records are retained for roughly seven days using `ttl`; TTL is not used to
  enforce authentication deadlines. No entered codes or secrets are stored here.

## Routes

POST endpoints: `/sync/accept`, `/totp/setup`, `/totp/confirm`, `/totp/verify`,
`/access/settings/read`, `/access/settings/save`, and `/access/activity`.

MQTT inputs under `doors/<door>/`: `sync`, `card-read`, `access-response`, and `servo-opening`.
Outputs: `sync-status`, `totp-setup`, and `decision`.

An access attempt starts with RFID, reads the policy once, and replies with:

```json
{"uid":"AABBCCDD","request_id":"0123456789abcdef","decision":"next","method":"totp","step":2,"total":2,"timeout_seconds":30,"expires_at":1800000000}
```

The ESP32 publishes the same request ID, step, method, and entered `code` to
`access-response` (`action: submit`). `action: cancel` ends the attempt without
requiring a code. Only the requested step can advance. Bad codes end the entire
attempt; duplicate messages replay the saved result rather than reverify it.

Each step has up to 30 seconds, bounded by a two-minute overall expiry. A scheduled
invocation closes offline timeouts every minute; late inputs are rejected
immediately regardless of that sweep. Authentication grants are not evidence of
physical opening. When the servo accepts an open command, the door reports the
request ID and `opening_commanded_at`. Lambda records it once on the matching
grant. The owner-signed Activity endpoint includes that timestamp with the latest
20 attempt outcomes, newest first.

Currently supported policies are RFID alone and RFID followed by confirmed TOTP.
New PIN policies are rejected, and previously saved unsupported policies deny
access. To add a method, extend policy validation, backend verification, and the
firmware input handler; do not skip unknown methods. PIN enrollment and
cross-attempt guess limiting are still future work.
