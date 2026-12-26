#!/bin/bash
# Builds SIDstring for distribution: the standalone app, the Audio Unit and the VST3, universal
# (Apple Silicon + Intel), signed with Developer ID (hardened runtime), notarized and stapled,
# inside a signed, notarized and stapled disk image: dist/SIDstring-<version>.dmg.
# Adapted from SIDwire's tools/make_release.sh.
#
# Needs Xcode command line tools, CMake + Ninja, a "Developer ID Application" certificate in the
# keychain, and notarytool credentials saved under a keychain profile:
#   xcrun notarytool store-credentials <profile> --apple-id ... --team-id ...
# The profile is $NOTARY_PROFILE, else the first of roughtrack-notary and rifftrack-notary that
# works (shared with the other release scripts).
#
# The version is the CMake project version (CMakeLists.txt). Publish the disk image on
# github.com/dantaipan/sidstring as release v<version>.

set -euo pipefail

identity="Developer ID Application"
profile="${NOTARY_PROFILE:-}"
if [ -z "$profile" ]; then
    for p in roughtrack-notary rifftrack-notary; do
        if xcrun notarytool history --keychain-profile "$p" >/dev/null 2>&1; then
            profile="$p"
            break
        fi
    done
fi
if [ -z "$profile" ]; then
    echo "No notarytool credentials found: set NOTARY_PROFILE (see the top of this script)." >&2
    exit 1
fi

cd "$(dirname "$0")/.."
root="$(pwd)"
version=$(sed -nE 's/^project\(SIDstring VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)
if [ -z "$version" ]; then
    echo "Couldn't read the version from CMakeLists.txt" >&2
    exit 1
fi
out="$root/dist"
work="$out/work"
artefacts="$root/build/dist/plugin/SidString_artefacts/Release"

for sub in external/JUCE/CMakeLists.txt external/sidwire/cpp/core/CMakeLists.txt; do
    if [ ! -f "$sub" ]; then
        echo "$sub is missing: git submodule update --init --recursive" >&2
        exit 1
    fi
done

rm -rf "$work"
mkdir -p "$work"

echo "== Building SIDstring $version (universal)"
cmake --preset dist >/dev/null && cmake --build --preset dist

app="$work/SIDstring.app"
au="$work/SIDstring.component"
vst3="$work/SIDstring.vst3"
ditto "$artefacts/Standalone/SIDstring.app" "$app"
ditto "$artefacts/AU/SIDstring.component" "$au"
ditto "$artefacts/VST3/SIDstring.vst3" "$vst3"

echo "== Signing"
# the app with the entitlement JUCE wrote for it (audio input, for the guitar): the hardened
# runtime refuses the interface's input without it. The plug-ins run inside the DAW and have
# its entitlements, so they need none of their own.
entitlements="$root/build/dist/plugin/SidString_artefacts/JuceLibraryCode/SidString_Standalone.entitlements"
codesign --force --options runtime --timestamp --entitlements "$entitlements" --sign "$identity" "$app"
for bundle in "$au" "$vst3"; do
    codesign --force --options runtime --timestamp --sign "$identity" "$bundle"
done
for bundle in "$app" "$au" "$vst3"; do
    codesign --verify --strict --verbose=1 "$bundle"
done
codesign --display --verbose=2 "$app" 2>&1 | grep -E "Authority=Developer ID Application|Timestamp=|flags=.*runtime"
codesign --display --entitlements - "$app" 2>/dev/null | grep -q "device.audio-input" \
    || { echo "The app has no audio-input entitlement" >&2; exit 1; }
lipo -archs "$app/Contents/MacOS/SIDstring"

echo "== Notarizing the app and plug-ins"
(cd "$work" && ditto -c -k --keepParent "SIDstring.app" bundles.zip \
    && zip -qry bundles.zip "SIDstring.component" "SIDstring.vst3")
xcrun notarytool submit "$work/bundles.zip" --keychain-profile "$profile" --wait
for bundle in "$app" "$au" "$vst3"; do
    xcrun stapler staple "$bundle"
done

echo "== Making the disk image"
image="$work/image"
mkdir -p "$image/Plug-ins"
ditto "$app" "$image/SIDstring.app"
ditto "$au" "$image/Plug-ins/SIDstring.component"
ditto "$vst3" "$image/Plug-ins/SIDstring.vst3"
ln -s /Applications "$image/Applications"
ln -s /Library/Audio/Plug-Ins/Components "$image/Plug-ins/Audio Unit folder"
ln -s /Library/Audio/Plug-Ins/VST3 "$image/Plug-ins/VST3 folder"
sed "s/@VERSION@/$version/g" tools/dmg-readme.txt > "$image/Read Me.txt"

dmg="$out/SIDstring-$version.dmg"
rm -f "$dmg"
# a writable image first, so the volume can get the app's icon (if it has one); then compress it
rw="$work/rw.dmg"
hdiutil create -volname "SIDstring $version" -srcfolder "$image" -fs HFS+ -format UDRW "$rw" >/dev/null
mount=$(hdiutil attach -readwrite -noverify -nobrowse "$rw" | tail -1 | awk -F'\t' '{print $NF}')
if [ -f "$app/Contents/Resources/AppIcon.icns" ]; then
    cp "$app/Contents/Resources/AppIcon.icns" "$mount/.VolumeIcon.icns"
    xcrun SetFile -a C "$mount"
fi
hdiutil detach -quiet "$mount"
hdiutil convert "$rw" -format UDZO -o "$dmg" >/dev/null
codesign --sign "$identity" --timestamp "$dmg"

echo "== Notarizing the disk image"
xcrun notarytool submit "$dmg" --keychain-profile "$profile" --wait
xcrun stapler staple "$dmg"

echo "== Checking what a downloaded copy will see"
spctl --assess --type open --context context:primary-signature --verbose=2 "$dmg"
spctl --assess --type execute --verbose=2 "$app"
for bundle in "$au" "$vst3"; do
    xcrun stapler validate "$bundle"
done
xcrun stapler validate "$dmg"

rm -rf "$work"
echo "SHA-256: $(shasum -a 256 "$dmg" | cut -d' ' -f1)"
echo "Done: $dmg"
