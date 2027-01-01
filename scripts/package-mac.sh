#!/bin/bash
# Builds dist/BloodDesk.app. With --release it also makes the files of a release: a disk image for people,
# and an archive for the BloodDesk that updates itself.
#
# macOS ties the Screen Recording and Accessibility permissions to the signature. With a certificate
# they outlast a new build, so this takes the first "Apple Development" one by name. Pick another with
# BLOODDESK_SIGN, by its name or its hash. BLOODDESK_SIGN=- signs without one, and then every build is
# a stranger to macOS: its switches still look on, but no longer count.
#
# A release is signed with "Developer ID Application", and Apple looks it over: BLOODDESK_NOTARY names the
# profile that "xcrun notarytool store-credentials" made for that.
set -euo pipefail
cd "$(dirname "$0")/.."

sign=${BLOODDESK_SIGN:-}
if [ -z "$sign" ]; then
    sign=$(security find-identity -v -p codesigning |
        sed -n 's/^ *[0-9]*) \([0-9A-F]*\) "\(Apple Development: .*\)"$/\2|\1/p' | sort | sed -n '1s/.*|//p')
fi
sign=${sign:--}
release=
case "${1:-}" in
    --release) release=yes ;;
    ?*) echo "package-mac.sh: I do not know $1" >&2; exit 2 ;;
esac
version=$(sed -n 's/^pub const VERSION: str = "\(.*\)"$/\1/p' src/update.blood)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
app=$work/BloodDesk.app
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources" "$app/Contents/Library/LaunchAgents"

blood build -o "$app/Contents/MacOS/blooddesk"
cp LICENSE "$app/Contents/Resources/LICENSE.txt"
cp THIRD-PARTY-NOTICES.txt "$app/Contents/Resources"

# Xcode makes the icon. Without Xcode the program works the same, with a plain one. The path is a
# full one because actool hands the work to a process that runs in another folder.
if xcrun --find actool >/dev/null 2>&1; then
    xcrun actool "$PWD/assets/AppIcon.icon" --compile "$app/Contents/Resources" --app-icon AppIcon \
        --platform macosx --target-device mac --minimum-deployment-target 15.0 \
        --output-partial-info-plist "$work/icon.plist" >"$work/icon.log" || { cat "$work/icon.log" >&2; exit 1; }
else
    echo "package-mac.sh: no Xcode, so no icon" >&2
fi

cat >"$app/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>en</string>
    <key>CFBundleExecutable</key><string>blooddesk</string>
    <key>CFBundleIconFile</key><string>AppIcon</string>
    <key>CFBundleIconName</key><string>AppIcon</string>
    <key>CFBundleIdentifier</key><string>app.blooddesk</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleName</key><string>BloodDesk</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>$version</string>
    <key>CFBundleVersion</key><string>$version</string>
    <key>LSApplicationCategoryType</key><string>public.app-category.utilities</string>
    <key>LSMinimumSystemVersion</key><string>15.0</string>
    <key>NSAppTransportSecurity</key>
    <dict>
        <!-- For a server of someone's own that they named with http://. Ours and updates keep to HTTPS. -->
        <key>NSAllowsArbitraryLoads</key><true/>
        <key>NSExceptionDomains</key>
        <dict>
            <key>blooddesk.app</key><dict><key>NSIncludesSubdomains</key><true/></dict>
            <key>github.com</key><dict><key>NSIncludesSubdomains</key><true/></dict>
            <key>githubusercontent.com</key><dict><key>NSIncludesSubdomains</key><true/></dict>
        </dict>
    </dict>
    <key>NSAppleEventsUsageDescription</key><string>A visitor who may control this Mac asked to restart it.</string>
    <key>NSDesktopFolderUsageDescription</key><string>Files that someone copies from one computer to the other are saved there or come from there.</string>
    <key>NSDocumentsFolderUsageDescription</key><string>Files that someone copies from one computer to the other are saved there or come from there.</string>
    <key>NSDownloadsFolderUsageDescription</key><string>Files that someone copies from one computer to the other are saved there or come from there.</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSLocalNetworkUsageDescription</key><string>BloodDesk finds the computers on your network and connects to them.</string>
    <key>NSNetworkVolumesUsageDescription</key><string>Files that someone copies from one computer to the other are saved there or come from there.</string>
    <key>NSRemovableVolumesUsageDescription</key><string>Files that someone copies from one computer to the other are saved there or come from there.</string>
</dict>
</plist>
EOF
# What "Share in the background" turns on.
cat >"$app/Contents/Library/LaunchAgents/app.blooddesk.background.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key><string>app.blooddesk.background</string>
    <key>BundleProgram</key><string>Contents/MacOS/blooddesk</string>
    <key>ProgramArguments</key><array><string>blooddesk</string><string>background</string></array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><true/>
    <key>ProcessType</key><string>Interactive</string>
</dict>
</plist>
EOF
# Without this, macOS does not even ask the owner whether BloodDesk may restart the Mac for a visitor.
cat >"$work/entitlements.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.automation.apple-events</key><true/>
</dict>
</plist>
EOF
plutil -lint -s "$app/Contents/Info.plist" "$app/Contents/Library/LaunchAgents/app.blooddesk.background.plist" "$work/entitlements.plist"

# Has Apple look over a .zip or .dmg.
notarize() {
    xcrun notarytool submit "$1" --keychain-profile "$BLOODDESK_NOTARY" --wait --timeout 30m \
        --output-format json >"$work/notary.json" || { cat "$work/notary.json" >&2; exit 1; }
    if [ "$(plutil -extract status raw "$work/notary.json")" != Accepted ]; then
        cat "$work/notary.json" >&2
        xcrun notarytool log "$(plutil -extract id raw "$work/notary.json")" --keychain-profile "$BLOODDESK_NOTARY" >&2
        exit 1
    fi
}

stamp=--timestamp=none
if [ -n "${BLOODDESK_NOTARY:-}" ]; then stamp=--timestamp; fi
codesign --force --options runtime --entitlements "$work/entitlements.plist" --timestamp=none --sign "$sign" "$app"
team=$(codesign --display --verbose=2 "$app" 2>&1 | sed -n 's/^TeamIdentifier=\([A-Z0-9]*\)$/\1/p')
if [ -n "$team" ]; then
    # By default macOS would know this program by the one certificate. By the team, it stays the same one
    # when a build of your own replaces a release, or the other way round.
    known="designated => anchor apple generic and identifier \"app.blooddesk\" and certificate leaf[subject.OU] = \"$team\""
    codesign --force --options runtime --entitlements "$work/entitlements.plist" "$stamp" -r="$known" --sign "$sign" "$app"
fi
codesign --verify --strict "$app"
if [ -n "${BLOODDESK_NOTARY:-}" ]; then
    ditto -c -k --keepParent "$app" "$work/app.zip"
    notarize "$work/app.zip"
    xcrun stapler staple -q "$app"
    spctl --assess --type execute "$app"
fi
if [ "$sign" = - ]; then
    echo "package-mac.sh: no certificate, so macOS wants its permissions given again: remove BloodDesk" >&2
    echo "from both lists in System Settings > Privacy & Security first" >&2
fi

if [ -n "$release" ]; then
    ditto -c -k --keepParent "$app" "$work/BloodDesk-mac-arm64.zip"
    # assets/dmg-layout is what Finder keeps in .DS_Store: the window's size, and where the two icons are.
    dmg=$work/BloodDesk-mac-arm64.dmg
    mkdir "$work/disk"
    ditto "$app" "$work/disk/BloodDesk.app"
    ln -s /Applications "$work/disk/Applications"
    cp assets/dmg-layout "$work/disk/.DS_Store"
    hdiutil create -quiet -volname BloodDesk -srcfolder "$work/disk" -fs HFS+ -format ULFO "$dmg"
    if [ "$sign" != - ]; then codesign --force "$stamp" --sign "$sign" "$dmg"; fi
    if [ -n "${BLOODDESK_NOTARY:-}" ]; then
        notarize "$dmg"
        xcrun stapler staple -q "$dmg"
        spctl --assess --type open --context context:primary-signature "$dmg"
    fi
fi

mkdir -p dist
rm -rf dist/BloodDesk.app
mv "$app" dist/BloodDesk.app
echo "dist/BloodDesk.app"
if [ -n "$release" ]; then
    mv -f "$work/BloodDesk-mac-arm64.zip" "$dmg" dist
    echo "dist/BloodDesk-mac-arm64.zip"
    echo "dist/BloodDesk-mac-arm64.dmg"
fi
