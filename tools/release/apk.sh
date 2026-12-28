#!/usr/bin/env bash
# Called on public version tags only. Never distribute a playtest or unsigned APK.
set -euo pipefail
: "${TTR_KEYSTORE_BASE64:?Missing TT release keystore}" "${TTR_KEYSTORE_PASSWORD:?Missing TT release password}"
target=$1
case "$target" in
  android) args=(); apk=app/build/outputs/apk/release/app-release.apk ;;
  quest) args=(-Pquest); apk=app/build-quest/outputs/apk/release/app-quest-release.apk ;;
  *) exit 1 ;;
esac
cd android
umask 077
export TTR_KEYSTORE="$RUNNER_TEMP/ttr.jks"
trap 'rm -f "$TTR_KEYSTORE"' EXIT
printf '%s' "$TTR_KEYSTORE_BASE64" | base64 --decode > "$TTR_KEYSTORE"
unset TTR_KEYSTORE_BASE64
ccache -z
./gradlew --no-daemon "${args[@]}" -PcompilerLauncher=ccache :app:assembleRelease
ccache -s
tools="$ANDROID_HOME/build-tools/35.0.0"
# Only the TT production certificate can sign updates to both packages.
expected=fe1de1a842481b21650afea05fee3aec2e376c5c79194525c82e40e33244cab8
certs=$("$tools/apksigner" verify --print-certs "$apk")
signers=$(awk '/^Signer #[0-9]+ certificate SHA-256 digest:/ {print $NF}' <<< "$certs")
if [[ "$signers" != "$expected" ]]; then
    echo "Unexpected TT signing certificate for $target" >&2
    exit 1
fi
"$tools/zipalign" -c -P 16 4 "$apk"
badging=$("$tools/aapt" dump badging "$apk")
version=${GITHUB_REF_NAME#v}
grep -Fq "package: name='org.ttrspec.ttr'" <<< "$badging"
grep -Fq "versionName='$version'" <<< "$badging"
if grep -q '^application-debuggable' <<< "$badging"; then echo "Debug APK refused"; exit 1; fi
if [[ "$target" == quest ]]; then
    grep -Fq "android.hardware.vr.headtracking" <<< "$badging"
    grep -qx "native-code: 'arm64-v8a'" <<< "$badging"
    unzip -Z1 "$apk" > "$RUNNER_TEMP/quest-files"
    grep -Fxq 'lib/arm64-v8a/libopenxr_loader.so' "$RUNNER_TEMP/quest-files"
fi
mkdir -p ../dist
cp "$apk" "../dist/tt-rspec-$version-$target.apk"
