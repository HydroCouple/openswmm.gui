#!/usr/bin/env bash
# Sign, notarize, staple and check one macOS disk image.
#   ci_notarize_dmg.sh <file.dmg>
# Reads CODESIGN_IDENTITY, APPLE_ID, TEAM_ID and APP_PASSWORD from the environment.
set -euo pipefail

if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
  echo "::error::Expected one disk image, got: $*"
  exit 1
fi
dmg=$1
account=(--apple-id "$APPLE_ID" --team-id "$TEAM_ID" --password "$APP_PASSWORD")

codesign --sign "$CODESIGN_IDENTITY" --timestamp "$dmg"

answer=$(mktemp)
trap 'rm -f "$answer"' EXIT
xcrun notarytool submit "$dmg" "${account[@]}" --wait --output-format json > "$answer" || {
  cat "$answer"
  echo "::error::The submission to Apple's notary service failed"
  exit 1
}
field() { python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$answer" "$1"; }
status=$(field status)
echo "Notarization: $status"
if [ "$status" != "Accepted" ]; then
  xcrun notarytool log "$(field id)" "${account[@]}" || true
  echo "::error::Apple did not accept $dmg: $status"
  exit 1
fi

xcrun stapler staple "$dmg"
xcrun stapler validate "$dmg"
# What Gatekeeper decides on a user's Mac.
spctl --assess --type open --context context:primary-signature --verbose=4 "$dmg"
