#!/usr/bin/env bash
# The macOS release job calls this only after compiling the CLI and every plugin.
set -euo pipefail
[[ "${RUNNER_ENVIRONMENT:-}" == github-hosted && "${RUNNER_OS:-}" == macOS ]] || {
  echo "Use build.mjs --sign-macos with your local Keychain instead." >&2
  exit 1
}
for name in APPLE_TEAM_ID APPLE_APPLICATION_SIGNING_IDENTITY APPLE_INSTALLER_SIGNING_IDENTITY \
  APPLE_APPLICATION_CERTIFICATE_BASE64 APPLE_APPLICATION_CERTIFICATE_PASSWORD \
  APPLE_INSTALLER_CERTIFICATE_BASE64 APPLE_INSTALLER_CERTIFICATE_PASSWORD \
  APPLE_NOTARY_KEY_BASE64 APPLE_NOTARY_KEY_ID APPLE_NOTARY_ISSUER_ID; do
  if [[ -z "${!name:-}" ]]; then
    echo "Missing $name for macOS release signing" >&2
    exit 1
  fi
done

dir="$(mktemp -d "$RUNNER_TEMP/blood-sign.XXXXXXXX")"
export APPLE_SIGNING_KEYCHAIN="$dir/release.keychain-db"
export APPLE_NOTARY_PROFILE="blood-release"
original=()
while read -r path; do
  original+=("${path//\"/}")
done < <(security list-keychains -d user)

cleanup() {
  security list-keychains -d user -s ${original[@]+"${original[@]}"} || true
  security delete-keychain "$APPLE_SIGNING_KEYCHAIN" 2>/dev/null || true
  rm -rf "$dir"
}
trap 'exit 130' INT
trap 'exit 143' TERM
trap cleanup EXIT

password="$(openssl rand -hex 32)"
security create-keychain -p "$password" "$APPLE_SIGNING_KEYCHAIN"
security set-keychain-settings -lut 7200 "$APPLE_SIGNING_KEYCHAIN"
security unlock-keychain -p "$password" "$APPLE_SIGNING_KEYCHAIN"
security list-keychains -d user -s "$APPLE_SIGNING_KEYCHAIN" ${original[@]+"${original[@]}"}

printf '%s' "$APPLE_APPLICATION_CERTIFICATE_BASE64" | base64 -D > "$dir/application.p12"
printf '%s' "$APPLE_INSTALLER_CERTIFICATE_BASE64" | base64 -D > "$dir/installer.p12"
printf '%s' "$APPLE_NOTARY_KEY_BASE64" | base64 -D > "$dir/notary.p8"
unset APPLE_APPLICATION_CERTIFICATE_BASE64 APPLE_INSTALLER_CERTIFICATE_BASE64 APPLE_NOTARY_KEY_BASE64
security import "$dir/application.p12" -k "$APPLE_SIGNING_KEYCHAIN" -f pkcs12 \
  -P "$APPLE_APPLICATION_CERTIFICATE_PASSWORD" -T /usr/bin/codesign -T /usr/bin/security
security import "$dir/installer.p12" -k "$APPLE_SIGNING_KEYCHAIN" -f pkcs12 \
  -P "$APPLE_INSTALLER_CERTIFICATE_PASSWORD" -T /usr/bin/productbuild -T /usr/bin/security
unset APPLE_APPLICATION_CERTIFICATE_PASSWORD APPLE_INSTALLER_CERTIFICATE_PASSWORD
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$password" "$APPLE_SIGNING_KEYCHAIN" >/dev/null
unset password
xcrun notarytool store-credentials "$APPLE_NOTARY_PROFILE" --keychain "$APPLE_SIGNING_KEYCHAIN" \
  --key "$dir/notary.p8" --key-id "$APPLE_NOTARY_KEY_ID" --issuer "$APPLE_NOTARY_ISSUER_ID"
rm -f "$dir/application.p12" "$dir/installer.p12" "$dir/notary.p8"

node scripts/release/build.mjs "$VERSION_TAG" --package-only --sign-macos
