#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

: "${ANDROID_HOME:=${ANDROID_SDK_ROOT:-/opt/android-sdk}}"
: "${ANDROID_PLATFORM:=android-34}"
: "${BUILD_TOOLS_VERSION:=34.0.0}"
: "${VERSION:=2.0}"
: "${AAPT:=aapt}"
: "${APKSIGNER:=$ANDROID_HOME/build-tools/$BUILD_TOOLS_VERSION/apksigner}"
: "${D8:=$ANDROID_HOME/build-tools/$BUILD_TOOLS_VERSION/d8}"

if [ -n "${JAVA_HOME:-}" ]; then
  PATH="$JAVA_HOME/bin:$PATH"
  export PATH JAVA_HOME
fi
JAVAC="${JAVAC:-javac}"
JAR="${JAR:-jar}"
AJ="$ANDROID_HOME/platforms/$ANDROID_PLATFORM/android.jar"
BT="$ANDROID_HOME/build-tools/$BUILD_TOOLS_VERSION"
OUT="$ROOT/build"

[ -f "$AJ" ] || { echo "missing Android platform jar: $AJ" >&2; exit 1; }
[ -x "$D8" ] || command -v "$D8" >/dev/null || { echo "missing d8: $D8" >&2; exit 1; }
[ -x "$APKSIGNER" ] || command -v "$APKSIGNER" >/dev/null || { echo "missing apksigner: $APKSIGNER" >&2; exit 1; }
command -v "$AAPT" >/dev/null || { echo "missing aapt: $AAPT" >&2; exit 1; }

if [ -z "${CC:-}" ]; then
  if command -v aarch64-linux-gnu-gcc >/dev/null; then CC=aarch64-linux-gnu-gcc; else CC=gcc; fi
fi
case "$($CC -dumpmachine 2>/dev/null || true)" in
  aarch64*) ;;
  *) echo "CC must target aarch64 (use CC=aarch64-linux-gnu-gcc): $CC" >&2; exit 1 ;;
esac

rm -rf "$OUT"
mkdir -p "$OUT/classes" "$OUT/dex" "$OUT/stubs" "$OUT/deps"

fetch() {
  url="$1"; out="$2"
  if command -v curl >/dev/null; then
    curl -fsSL --connect-timeout 15 --max-time 120 -o "$out" "$url" && return 0
  fi
  if command -v wget >/dev/null; then
    wget -q --timeout=30 -O "$out" "$url" && return 0
  fi
  python3 - "$url" "$out" <<'PY' && return 0
import sys, urllib.request
try:
    urllib.request.urlretrieve(sys.argv[1], sys.argv[2])
except Exception:
    sys.exit(1)
PY
  return 1
}

# libxposed API 102 is compile-time only; LSPosed supplies it at runtime.
API_JAR="${LIBXPOSED_JAR:-}"
if [ -z "$API_JAR" ]; then
  AAR="$OUT/deps/api-102.0.0.aar"
  if [ -n "${LIBXPOSED_AAR:-}" ]; then
    cp "$LIBXPOSED_AAR" "$AAR"
  else
    ok=0
    for url in \
      "https://repo1.maven.org/maven2/io/github/libxposed/api/102.0.0/api-102.0.0.aar" \
      "https://maven.aliyun.com/repository/public/io/github/libxposed/api/102.0.0/api-102.0.0.aar" \
      "https://repo.huaweicloud.com/repository/maven/io/github/libxposed/api/102.0.0/api-102.0.0.aar"
    do
      if fetch "$url" "$AAR"; then ok=1; break; fi
    done
    [ "$ok" = 1 ] || { echo "failed to download libxposed api-102.0.0.aar; set LIBXPOSED_AAR=/path/to/api-102.0.0.aar" >&2; exit 1; }
  fi
  python3 - "$AAR" "$OUT/deps/classes.jar" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    open(sys.argv[2], "wb").write(z.read("classes.jar"))
PY
  API_JAR="$OUT/deps/classes.jar"
fi

"$JAVAC" --release 8 -nowarn -cp "$AJ:$API_JAR" -d "$OUT/classes" \
  "$ROOT/app/src/main/java/io/github/yg/dockhide/ModuleEntry.java"
( cd "$OUT/classes" && "$JAR" cf "$OUT/classes.jar" . )
"$D8" --lib "$AJ" --release --min-api 28 --output "$OUT/dex" "$OUT/classes.jar"

# Link-only stubs: the real libc/liblog symbols come from Android at runtime.
"$CC" -shared -fPIC -Wl,-soname,libc.so -o "$OUT/stubs/libc.so" "$ROOT/native/stubs/libc_stub.c"
"$CC" -shared -fPIC -Wl,-soname,liblog.so -o "$OUT/stubs/liblog.so" "$ROOT/native/stubs/liblog_stub.c"
"$CC" -shared -fPIC -O2 -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables \
  -nostdlib -Wl,-soname,libdockhide.so -Wl,-z,max-page-size=4096 \
  -L"$OUT/stubs" -o "$OUT/libdockhide.so" "$ROOT/native/dockhide.c" -lc -llog

"$AAPT" package -f -M "$ROOT/app/src/main/AndroidManifest.xml" -I "$AJ" -F "$OUT/base.apk"
python3 "$ROOT/tools/package_apk.py" \
  --base "$OUT/base.apk" --dex "$OUT/dex/classes.dex" \
  --meta "$ROOT/app/src/main/META-INF/xposed" \
  --lib "$OUT/libdockhide.so" --out "$OUT/unsigned.apk"

KEYSTORE="${KEYSTORE:-$ROOT/debug.keystore}"
"$APKSIGNER" sign --ks "$KEYSTORE" --ks-pass pass:android --key-pass pass:android \
  --out "$OUT/DockHide-MiDuoCompat-v$VERSION.apk" "$OUT/unsigned.apk"
echo "built: $OUT/DockHide-MiDuoCompat-v$VERSION.apk"
