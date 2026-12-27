#!/usr/bin/env bash
# Sign, notarize, staple and check one macOS disk image.
#   ci_notarize_dmg.sh <file.dmg>
# Reads from the environment: CODESIGN_IDENTITY, and the App Store Connect API key as
# NOTARY_KEY_BASE64 (the .p8 file in base64), NOTARY_KEY_ID and NOTARY_ISSUER_ID.
set -euo pipefail

if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
  echo "::error::Expected one disk image, got: $*"
  exit 1
fi
dmg=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf '%s' "$NOTARY_KEY_BASE64" | base64 --decode > "$work/key.p8"
account=(--key "$work/key.p8" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID")

codesign --sign "$CODESIGN_IDENTITY" --timestamp "$dmg"

answer=$work/answer.json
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
