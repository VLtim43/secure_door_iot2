#!/usr/bin/env bash
# Delete cloud records except saved RFID UID records.
# Also tell a connected ESP32 to clear its local pairing and cache.
set -euo pipefail

region="${AWS_REGION:-us-east-1}"
thing_name="${THING_NAME:-secure-door-01}"
sync_table="${SYNC_TABLE:-${thing_name}-door-sync}"
owners_table="${OWNERS_TABLE:-${thing_name}-owners}"
attempts_table="${ATTEMPTS_TABLE:-${thing_name}-access-attempts}"
cards_table="${CARDS_TABLE:-${thing_name}-allowed-cards}"
sync_status_topic="doors/${thing_name}/sync-status"

if ! command -v jq >/dev/null; then
  echo "Missing required command: jq" >&2
  exit 1
fi

for table in "$sync_table" "$owners_table" "$attempts_table"; do
  if [[ "$table" == "$cards_table" || "$table" == "${thing_name}-allowed-cards" ]]; then
    echo "Refusing to clear the RFID allowlist table: $table" >&2
    exit 1
  fi
done

if [[ "${1:-}" != "--yes" ]]; then
  read -r -p \
    "Clear ${sync_table}, ${owners_table}, and ${attempts_table} in ${region}? [y/N] " answer
  [[ "$answer" == "y" || "$answer" == "Y" ]] || exit 0
fi

delete_door_key_table() {
  local table="$1"
  local keys

  keys="$(
    aws dynamodb scan \
      --region "$region" \
      --table-name "$table" \
      --consistent-read \
      --projection-expression door \
      --query 'Items[].door.S' \
      --output json
  )"

  while IFS= read -r door; do
    [[ -n "$door" ]] || continue
    aws dynamodb delete-item \
      --region "$region" \
      --table-name "$table" \
      --key "$(jq -nc --arg door "$door" '{door:{S:$door}}')"
  done < <(jq -r '.[]' <<<"$keys")
}

delete_attempt_table() {
  local keys
  keys="$(
    aws dynamodb scan \
      --region "$region" \
      --table-name "$attempts_table" \
      --consistent-read \
      --projection-expression 'door, request_id' \
      --query 'Items[].[door.S, request_id.S]' \
      --output json
  )"

  while IFS=$'\t' read -r door request_id; do
    [[ -n "$door" && -n "$request_id" ]] || continue
    aws dynamodb delete-item \
      --region "$region" \
      --table-name "$attempts_table" \
      --key "$(jq -nc \
        --arg door "$door" \
        --arg request_id "$request_id" \
        '{door:{S:$door},request_id:{S:$request_id}}')"
  done < <(jq -r '.[] | @tsv' <<<"$keys")
}

delete_door_key_table "$sync_table"
delete_door_key_table "$owners_table"
delete_attempt_table

endpoint="$(
  aws iot describe-endpoint \
    --region "$region" \
    --endpoint-type iot:Data-ATS \
    --query endpointAddress \
    --output text
)"

aws iot-data publish \
  --region "$region" \
  --endpoint-url "https://${endpoint}" \
  --topic "$sync_status_topic" \
  --qos 1 \
  --payload '{"status":"reset"}'

echo "Cleared sync, owner, and access-attempt records."
echo "Sent local reset to ${thing_name}."
echo "Preserved all records in ${cards_table}."
echo "Saved RFID UIDs:"
aws dynamodb scan \
  --region "$region" \
  --table-name "$cards_table" \
  --consistent-read \
  --projection-expression RFID_UID \
  --query 'Items[].RFID_UID.S' \
  --output text
