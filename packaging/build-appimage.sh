#!/bin/sh
# Builds dist/MicFilter-Linux-x86_64.AppImage, the single file Linux users download, from
# dist/micfilter (./build.sh runs first when it is missing).
#   ./packaging/build-appimage.sh
# Needs appimagetool: https://github.com/AppImage/appimagetool/releases
#   APPIMAGETOOL      path to appimagetool when it is not on PATH
#   APPIMAGE_RUNTIME  a downloaded type2 runtime file; without it appimagetool downloads one
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
out="$root/dist"; appdir="$root/build/posix/MicFilter.AppDir"
target="$out/MicFilter-Linux-x86_64.AppImage"
tool=${APPIMAGETOOL:-appimagetool}
rn="$root/vendor/rnnoise"; rs="$root/vendor/speex-resampler"; ma="$root/vendor/miniaudio"

if [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != x86_64 ]; then
  echo "The AppImage is built on Linux x86_64 only." >&2; exit 1
fi
if ! command -v "$tool" >/dev/null 2>&1; then
  cat >&2 <<EOF
appimagetool was not found.
Download appimagetool-x86_64.AppImage from https://github.com/AppImage/appimagetool/releases,
make it executable (chmod +x) and run this script again with:
  APPIMAGETOOL=/path/to/appimagetool-x86_64.AppImage ./packaging/build-appimage.sh
EOF
  exit 1
fi
if [ -n "${APPIMAGE_RUNTIME:-}" ] && [ ! -f "$APPIMAGE_RUNTIME" ]; then
  echo "APPIMAGE_RUNTIME does not point to a file: $APPIMAGE_RUNTIME" >&2; exit 1
fi
if [ ! -f "$root/assets/micfilter.png" ]; then
  echo "The icon assets/micfilter.png is missing." >&2; exit 1
fi
[ -x "$out/micfilter" ] || "$root/build.sh"

rm -rf "$appdir"
icons="$appdir/usr/share/icons/hicolor"; doc="$appdir/usr/share/doc/micfilter"
mkdir -p "$appdir/usr/bin" "$appdir/usr/share/applications" "$icons/256x256/apps" "$doc"
cp "$out/micfilter" "$appdir/usr/bin/micfilter"; chmod 755 "$appdir/usr/bin/micfilter"

cat > "$appdir/AppRun" <<'EOF'
#!/bin/sh
exec "$(dirname "$(readlink -f "$0")")/usr/bin/micfilter" "$@"
EOF
chmod 755 "$appdir/AppRun"

cat > "$appdir/micfilter.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=MicFilter
Comment=Less background noise from your microphone
Exec=micfilter
Icon=micfilter
Terminal=true
Categories=AudioVideo;Audio;
EOF
cp "$appdir/micfilter.desktop" "$appdir/usr/share/applications/micfilter.desktop"

cp "$root/assets/micfilter.png" "$appdir/micfilter.png"
cp "$root/assets/micfilter.png" "$icons/256x256/apps/micfilter.png"
ln -s micfilter.png "$appdir/.DirIcon"
if [ -f "$root/assets/micfilter.svg" ]; then
  mkdir -p "$icons/scalable/apps"; cp "$root/assets/micfilter.svg" "$icons/scalable/apps/micfilter.svg"
fi

cp "$root/LICENSE" "$root/packaging/README-Linux.txt" "$doc/"
cp "$rn/COPYING" "$doc/RNNOISE-LICENSE.txt"; cp "$rs/COPYING" "$doc/SPEEX-LICENSE.txt"
sed -n '/^This software is available as a choice of the following licenses/,$p' "$ma/miniaudio.h" > "$doc/MINIAUDIO-LICENSE.txt"

# AppStream metadata is optional for an AppImage; skipping its check keeps the build quiet.
set -- --no-appstream
[ -n "${APPIMAGE_RUNTIME:-}" ] && set -- "$@" --runtime-file "$APPIMAGE_RUNTIME"
rm -f "$target"
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$tool" "$@" "$appdir" "$target"
chmod 755 "$target"
echo "AppImage ready: $target"
