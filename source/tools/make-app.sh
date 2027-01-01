#!/bin/zsh
# Package one executable as a local, ad-hoc signed SF2HD.app.
# Usage: tools/make-app.sh <executable> <output.app>
if [ $# -ne 2 ]; then
  echo "usage: $0 <executable> <output.app>" >&2
  exit 2
fi
CALLER=$PWD
EXE=$1
APP=$2
[[ $EXE != /* ]] && EXE=$CALLER/$EXE
[[ $APP != /* ]] && APP=$CALLER/$APP
ROOT=${0:a:h}/..
cd $ROOT || exit 1
[ -f "$EXE" ] || { echo "executable not found: $EXE" >&2; exit 1; }
VERSION=$(cat version.txt)
mkdir -p obj/app-tools
if [ ! -x obj/app-tools/make-icon ] || [ tools/make_icon.cpp -nt obj/app-tools/make-icon ]; then
  clang++ -std=c++17 -O2 tools/make_icon.cpp -o obj/app-tools/make-icon \
    -framework CoreGraphics -framework CoreFoundation -framework ImageIO || exit 1
fi
if [ -e "$APP" ]; then rm -r "$APP" || exit 1; fi
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" || exit 1
cp "$EXE" "$APP/Contents/MacOS/SF2HD" || exit 1
chmod +x "$APP/Contents/MacOS/SF2HD" || exit 1
cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>zh-Hant</string>
  <key>CFBundleExecutable</key><string>SF2HD</string>
  <key>CFBundleIconFile</key><string>icon</string>
  <key>CFBundleIconName</key><string>icon</string>
  <key>CFBundleIdentifier</key><string>io.github.cslaimx.SF2HD</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>SF2HD</string>
  <key>CFBundleDisplayName</key><string>SF2HD</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>CFBundleSignature</key><string>????</string>
  <key>CFBundleSupportedPlatforms</key><array><string>MacOSX</string></array>
  <key>CFBundleLocalizations</key><array><string>zh-Hant</string><string>en</string></array>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSGameControllerSupported</key><true/>
  <key>NSPrincipalClass</key><string>NSApplication</string>
</dict>
</plist>
EOF
ICONSET=$ROOT/obj/app-icon.iconset
icon_args=()
if [[ -f local/AppIcon.png ]]; then
  icon_args=(--image local/AppIcon.png)
fi
obj/app-tools/make-icon "${icon_args[@]}" "$ICONSET" || exit 1
iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/icon.icns" || exit 1
plutil -lint "$APP/Contents/Info.plist" || exit 1
if [[ ${SF2HD_SKIP_SIGN:-0} == 1 ]]; then
  echo "Skipping signing (SF2HD_SKIP_SIGN=1)"
else
  codesign -s - --force --deep "$APP" || exit 1
  codesign --verify --deep --strict "$APP" || exit 1
fi
# Keep the bundle free of the previous build machine's absolute paths.
if strings "$APP/Contents/MacOS/SF2HD" | grep -E '/Users/|/home/|ClaudeCodeAssistant' >/dev/null; then
  echo "app contains a developer-local path" >&2
  exit 1
fi
echo "created and verified $APP"
