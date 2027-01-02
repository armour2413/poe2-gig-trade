# Build environment for the AppImage. Debian 12 is old enough that the result also runs on other
# current distributions (glibc 2.36 or newer), and new enough for Qt 6 and Tesseract 5.
FROM debian@sha256:8fc23199a66929a35c183c2592c022cd5a99f07fd512fc0e1b9cee4b7329fe2c
# Max-FutureTime: a computer whose clock runs behind would otherwise reject the package lists.
RUN apt-get -o Acquire::Max-FutureTime=86400 update && apt-get install -y --no-install-recommends \
      ca-certificates curl file g++ cmake ninja-build pkg-config binutils \
      qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools libqt6svg6-dev libgl-dev \
      qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtqml qml6-module-qtqml-models qml6-module-qtqml-workerscript \
      libtesseract-dev tesseract-ocr-eng libx11-dev libxtst-dev libxi-dev zlib1g-dev libsqlite3-dev \
  && rm -rf /var/lib/apt/lists/*

# Packaging tools: fixed versions, checked, and unpacked because containers have no FUSE.
WORKDIR /opt
RUN set -e; gh=https://github.com; \
  get() { curl -sSfL -o "$1" "$2"; echo "$3  $1" | sha256sum -c -; }; \
  get linuxdeploy $gh/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d; \
  get plugin-qt $gh/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage 15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724; \
  get appimagetool $gh/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0; \
  get runtime $gh/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d; \
  for t in linuxdeploy plugin-qt appimagetool; do chmod +x $t; ./$t --appimage-extract >/dev/null; mv squashfs-root $t.dir; rm $t; done; \
  chmod -R a+rX /opt; \
  ln -s /opt/linuxdeploy.dir/AppRun /usr/local/bin/linuxdeploy; \
  ln -s /opt/plugin-qt.dir/AppRun /usr/local/bin/linuxdeploy-plugin-qt; \
  ln -s /opt/appimagetool.dir/AppRun /usr/local/bin/appimagetool
