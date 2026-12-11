#!/usr/bin/env bash
# Clear cloud records only; reset ESP32 local pairing separately.
set -euo pipefail

region="${AWS_REGION:-us-east-1}"
thing_name="${THING_NAME:-secure-door-01}"
sync_table="${SYNC_TABLE:-${thing_name}-door-sync}"
owners_table="${OWNERS_TABLE:-${thing_name}-owners}"

if [[ "${1:-}" != "--yes" ]]; then
  read -r -p \
    "Delete sync window and owner for ${thing_name} in ${region}? [y/N] " answer
  [[ "$answer" == "y" || "$answer" == "Y" ]] || exit 0
fi

aws dynamodb delete-item \
  --region "$region" \
  --table-name "$sync_table" \
  --key "{\"door\":{\"S\":\"$thing_name\"}}"

aws dynamodb delete-item \
  --region "$region" \
  --table-name "$owners_table" \
  --key "{\"door\":{\"S\":\"$thing_name\"}}"

echo "Cleared sync window and owner for ${thing_name}."
echo "ESP32 local sync state was not changed."
