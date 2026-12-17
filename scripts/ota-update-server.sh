#!/usr/bin/env bash
# Update the Altruist STABLE firmware served by the OTA update server
# (upd.sensors.robonomics.network) from an altruist-firmware release.
#
#   1. download the stable artifacts of the release and check their md5
#   2. create a dated snapshot dir inside each channel dir
#   3. copy the artifacts into it
#   4. repoint the `latest` symlink
#   5. verify the served checksums against the release
#
# Designed to run ON the OTA server (user robonomics-upd-sensors), executed as:
#   ssh <user>@<host> "RELEASE_REPO=<owner/repo> RELEASE_TAG=<tag> bash -s" < scripts/ota-update-server.sh
#
# Rollback: in the affected channel dir run `ln -sfn <previous_dir>/ latest`.

set -euo pipefail

HTDOCS="$HOME/htdocs"
RELEASE_REPO="${RELEASE_REPO:?RELEASE_REPO is required}"
RELEASE_TAG="${RELEASE_TAG:?RELEASE_TAG is required}"
RELEASE_DIR="$HTDOCS/altruist-releases/$RELEASE_TAG"
UPD_ROOT="$HTDOCS/upd.sensors.robonomics.network"

# Snapshot naming convention used on the server: <date>_09-00, Moscow time.
STAMP="$(TZ=Europe/Moscow date +%Y%m%d)_09-00"

# channel dir (relative to UPD_ROOT) -> stable artifacts to copy
CHANNELS=(
	"insight/esp32c6 latest32c6ins_en latest32c6ins_ru"
	"urban/esp32c3 latest32c3_en latest32c3_ru"
	"urban/esp32c6 latest32c6urb_en latest32c6urb_ru"
)
# OTA_PRODUCT=insight|urban rotates only that product's channels; the others keep serving their current
# snapshot. A product release (tag with R-INS_ or R-URB_) must not make the other devices re-download.
case "${OTA_PRODUCT:-}" in
	"") ;;
	insight|urban)
		selected=()
		for entry in "${CHANNELS[@]}"; do
			[[ "$entry" == "$OTA_PRODUCT/"* ]] && selected+=("$entry")
		done
		CHANNELS=("${selected[@]}")
		;;
	*) echo "Unexpected OTA_PRODUCT: $OTA_PRODUCT" >&2; exit 1 ;;
esac

echo "==> Downloading $RELEASE_REPO release $RELEASE_TAG"
mkdir -p "$RELEASE_DIR"
base_url="https://github.com/$RELEASE_REPO/releases/download/$RELEASE_TAG"
for entry in "${CHANNELS[@]}"; do
	read -r dir artifacts <<< "$entry"
	for artifact in $artifacts; do
		for suffix in .bin .bin.md5 .version; do
			curl -fsSL --retry 3 -o "$RELEASE_DIR/$artifact$suffix" "$base_url/$artifact$suffix"
		done
		expected="$(tr -d '[:space:]' < "$RELEASE_DIR/$artifact.bin.md5")"
		actual="$(md5sum "$RELEASE_DIR/$artifact.bin" | cut -d' ' -f1)"
		if [[ "$expected" != "$actual" ]]; then
			echo "md5 mismatch in the release for $artifact.bin: expected $expected, got $actual" >&2
			exit 1
		fi
	done
done

for entry in "${CHANNELS[@]}"; do
	read -r dir artifacts <<< "$entry"
	dest="$UPD_ROOT/$dir/$STAMP"
	echo "==> $dir -> $dest"
	mkdir -p "$dest"
	for artifact in $artifacts; do
		# copies .bin, .bin.md5 and .version when present
		cp -f "$RELEASE_DIR/$artifact".* "$dest/"
	done
	ln -sfn "$STAMP/" "$UPD_ROOT/$dir/latest"
done

echo "==> Ensuring root-level symlinks (what sensors actually download)"
for entry in "${CHANNELS[@]}"; do
	read -r dir artifacts <<< "$entry"
	for artifact in $artifacts; do
		ln -sfn "./$dir/latest/${artifact}.bin" "$UPD_ROOT/${artifact}.bin"
		ln -sfn "./$dir/latest/${artifact}.bin.md5" "$UPD_ROOT/${artifact}.bin.md5"
		ln -sfn "./$dir/latest/${artifact}.version" "$UPD_ROOT/${artifact}.version"
	done
done

echo "==> Verifying served files against the release checksums"
failed=0
for artifact in $(for entry in "${CHANNELS[@]}"; do read -r _ arts <<< "$entry"; echo "$arts"; done); do
	# firmware downloads <artifact>.bin and checks <artifact>.bin.md5
	served="$UPD_ROOT/${artifact}.bin"
	expected="$(tr -d '[:space:]' < "$RELEASE_DIR/$artifact.bin.md5")"
	actual="$(md5sum "$served" | cut -d' ' -f1)"
	if [[ "$expected" == "$actual" ]]; then
		echo "    OK   $artifact.bin ($actual)"
	else
		echo "    FAIL $artifact.bin: expected $expected, got $actual" >&2
		failed=1
	fi
	# firmware reads <artifact>.version for the OTA version check
	if [[ ! -e "$UPD_ROOT/${artifact}.version" ]]; then
		echo "    FAIL $artifact.version: not served at web root" >&2
		failed=1
	else
		served_version="$(tr -d '[:space:]' < "$UPD_ROOT/${artifact}.version")"
		expected_version="$(tr -d '[:space:]' < "$RELEASE_DIR/$artifact.version")"
		if [[ "$served_version" == "$expected_version" ]]; then
			echo "    OK   $artifact.version ($served_version)"
		else
			echo "    FAIL $artifact.version: expected $expected_version, got $served_version" >&2
			failed=1
		fi
	fi
done

if [[ "$failed" -ne 0 ]]; then
	echo "Verification FAILED; roll back with: ln -sfn <previous_snapshot>/ latest" >&2
	exit 1
fi

echo "==> Done: OTA channels now serve $STAMP (release $RELEASE_TAG)"
