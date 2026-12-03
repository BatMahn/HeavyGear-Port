#!/bin/sh
# Package the current macOS build with SDL and the port's patch data.
set -eu

out=${1:-dist}
mkdir -p "$out"
stage=$(mktemp -d "$out/.hg-app.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
app="$stage/Heavy Gear.app"
contents="$app/Contents"
mkdir -p "$contents/MacOS" "$contents/Frameworks" "$contents/Resources"
cp heavygear hgview hgprj "$contents/MacOS/"
cp -R README.md FOLDER_SETUP.md THIRD_PARTY.md CHANGELOG.md KNOWN_ISSUES.md LICENSE docs gamedata "$contents/Resources/"
iconset="$stage/HeavyGear.iconset"
mkdir "$iconset"
for size in 16 32 128 256 512; do
    for scale in 1 2; do
        pixels=$((size * scale))
        suffix=
        if [ "$scale" = 2 ]; then suffix=@2x; fi
        sips -z "$pixels" "$pixels" packaging/macOS/HeavyGear.png \
            --out "$iconset/icon_${size}x${size}${suffix}.png" >/dev/null
    done
done
iconutil -c icns "$iconset" -o "$contents/Resources/HeavyGear.icns"
iconutil -c iconset "$contents/Resources/HeavyGear.icns" -o "$stage/verify.iconset"
test -s "$stage/verify.iconset/icon_512x512@2x.png"

for bin in heavygear hgview; do
    path="$contents/MacOS/$bin"
    linked=$(otool -L "$path" | awk '/libSDL3/ { print $1; exit }')
    case "$linked" in
        /*) source=$linked ;;
        @rpath/*) source="$(pkg-config --variable=libdir sdl3)/${linked#@rpath/}" ;;
        *) echo "Could not locate SDL3 for $bin" >&2; exit 1 ;;
    esac
    name=$(basename "$linked")
    library="$contents/Frameworks/$name"
    replacement="@executable_path/../Frameworks/$name"
    if [ ! -f "$library" ]; then
        cp -L "$source" "$library"
        chmod u+w "$library"
        install_name_tool -id "$replacement" "$library"
        codesign --force -s - "$library"
    fi
    install_name_tool -change "$linked" "$replacement" "$path"
done

version=${HG_APP_VERSION:-${GITHUB_REF_NAME:-}}
version=${version#v}
case "$version" in
    ''|*[!0-9.]*) version=1.4.2 ;;
esac
cat > "$contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>CFBundleName</key><string>Heavy Gear</string>
    <key>CFBundleDisplayName</key><string>Heavy Gear</string>
    <key>CFBundleExecutable</key><string>heavygear</string>
    <key>CFBundleIconFile</key><string>HeavyGear.icns</string>
    <key>CFBundleIdentifier</key><string>org.heavygearport.heavygear</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>$version</string>
    <key>CFBundleVersion</key><string>$version</string>
    <key>NSHighResolutionCapable</key><true/>
</dict></plist>
EOF
plutil -lint "$contents/Info.plist"
codesign --force -s - "$contents/MacOS/hgview" "$contents/MacOS/hgprj"
codesign --force -s - "$app"
codesign --verify --deep --strict "$app"

rm -rf "$out/Heavy Gear.app"
mv "$app" "$out/Heavy Gear.app"
