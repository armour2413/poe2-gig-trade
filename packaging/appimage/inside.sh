#!/bin/bash
# Runs in the container (see ../build-appimage.sh): /src is the project, /work keeps objects between runs.
set -euo pipefail
cmake -S /src -B /work/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr >/dev/null
cmake --build /work/build
echo "Running the tests"
QT_QPA_PLATFORM=offscreen ctest --test-dir /work/build --output-on-failure | tail -4

app=/work/AppDir
rm -rf "$app"
DESTDIR="$app" cmake --install /work/build --strip >/dev/null
desktop="$app/usr/share/applications/poe2-gig-trade.desktop"
sed -i 's|^Exec=.*|Exec=poe2-gig-trade|' "$desktop"
install -Dm644 "$(find /usr/share/tesseract-ocr -name eng.traineddata)" "$app/usr/share/tessdata/eng.traineddata"

export QMAKE=/usr/bin/qmake6 QML_SOURCES_PATHS=/src/qml EXTRA_PLATFORM_PLUGINS="libqxcb.so;libqoffscreen.so"
linuxdeploy --appdir "$app" --desktop-file "$desktop" --plugin qt > /work/linuxdeploy.log 2>&1 || { tail -30 /work/linuxdeploy.log; exit 1; }
# Rows are already read in parallel; Tesseract's own threads would only get in the way.
echo 'export OMP_THREAD_LIMIT=1' > "$app/apprun-hooks/poe2-gig-trade.sh"
sed -i 's|^exec |source "$this_dir"/apprun-hooks/poe2-gig-trade.sh\nexec |' "$app/AppRun"

# Under another name first: the old one can't be written to while it is running, but it can be replaced.
new=/out/.new.AppImage
rm -f "$new"
ARCH=x86_64 appimagetool --no-appstream --runtime-file /opt/runtime "$app" "$new" > /work/appimagetool.log 2>&1 || { tail -30 /work/appimagetool.log; exit 1; }
mv -f "$new" /out/poe2-gig-trade-x86_64.AppImage
