#!/bin/sh
# package build-app/libmain.so and SDL's Java into an APK with the SDK's own tools (no Gradle, no download).
# usage: build_apk.sh            debug-signed, debuggable: apk/CrimsonSkies-debug.apk
#        build_apk.sh release    not debuggable, unsigned: apk/CrimsonSkies-release-unsigned.apk (sign_release.ps1)
set -e
MODE=${1:-debug}
case $MODE in debug|release) ;; *) echo "usage: build_apk.sh [release]"; exit 2 ;; esac
# a failed release build must not leave an older APK for sign_release.ps1 to sign: gone before anything can fail
W=${CS_WORK:-$(cd "$(dirname "$0")/../.." && pwd)}
if [ $MODE = release ]; then rm -f "$W/apk/CrimsonSkies-release-unsigned.apk"; fi
. "$(dirname "$0")/env.sh"
BT=$SDK/build-tools/${CS_BUILD_TOOLS:-37.0.0}; JAR=$SDK/platforms/${CS_PLATFORM:-android-37.0}/android.jar
JB=$JAVA_HOME/bin
NDKB=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin
O=$A/apk/out-$MODE
# the native build and the recompiler's output it goes with (make_recipe.py records the files' hashes)
B=${CS_BUILD:-$A/build-app}; GEN=$CS_GEN
rm -rf "$O"; mkdir -p "$O/classes" "$O/dex" "$O/lib/arm64-v8a"
"$JB/javac" -nowarn --release 8 -classpath "$JAR" -d "$O/classes" "$CS_DEPS"/sdl3-src/android-project/app/src/main/java/org/libsdl/app/*.java "$REPO"/android/java/org/csrecomp/crimsonskies/*.java
# the class list in a file: the work folder may have spaces in its name
find "$O/classes" -name '*.class' > "$O/classes.txt"
"$BT/d8.bat" --release --min-api 30 --lib "$JAR" --output "$O/dex" "@$O/classes.txt"
MANIFEST=$REPO/android/AndroidManifest.xml
if [ $MODE = debug ]; then  # the manifest in the repository is the release one
    sed 's/android:debuggable="false"/android:debuggable="true"/' "$MANIFEST" > "$O/AndroidManifest.xml"
    grep -q 'android:debuggable="true"' "$O/AndroidManifest.xml"
    MANIFEST=$O/AndroidManifest.xml
else
    grep -q 'android:debuggable="false"' "$MANIFEST"
fi
"$BT/aapt2.exe" link -o "$O/base.apk" --manifest "$MANIFEST" -I "$JAR" --min-sdk-version 30 --target-sdk-version 35
# the APK holds the runtime, the tools that make the game's code on the phone, and no generated code or game data
L=$O/lib/arm64-v8a
ZIG=$A/downloads/zig-0.17.1/zig-aarch64-linux-0.17.1
for lib in main csdisc csbuild; do "$NDKB/llvm-strip.exe" -o "$L/lib$lib.so" "$B/lib$lib.so"; done
"$NDKB/llvm-strip.exe" -o "$L/libxbe_recomp.so" "$B/xbe_recomp"
cp "$ZIG/zig" "$L/libzig.so"
python -I "$REPO/android/make_recipe.py" "$REPO" "$GEN" "$L/libmain.so" "$ZIG" "$O/recipe.zip"
python -I "$REPO/android/make_licenses.py" "$REPO" "$CS_DEPS" "$A/downloads" "$O/licenses.txt"
python -I -c "import zipfile,sys,pathlib; o=pathlib.Path(sys.argv[1]); z=zipfile.ZipFile(o/'base.apk','a',zipfile.ZIP_DEFLATED); z.write(o/'dex/classes.dex','classes.dex'); z.write(o/'recipe.zip','assets/recipe.zip'); z.write(o/'licenses.txt','assets/licenses.txt'); [z.write(f,'lib/arm64-v8a/'+f.name) for f in sorted((o/'lib/arm64-v8a').iterdir())]; z.close()" "$O"
"$BT/zipalign.exe" -f -p 4 "$O/base.apk" "$O/aligned.apk"
if [ $MODE = release ]; then
    cp "$O/aligned.apk" "$A/apk/CrimsonSkies-release-unsigned.apk"
    echo "unsigned release APK: $A/apk/CrimsonSkies-release-unsigned.apk"
    exit 0
fi
DEBUG_KEY=$(cygpath -m "$USERPROFILE")/.android/debug.keystore
if [ ! -f "$DEBUG_KEY" ]; then  # Android Studio makes this one; the command-line tools alone do not
    mkdir -p "$(dirname "$DEBUG_KEY")"
    "$JB/keytool" -genkeypair -keystore "$DEBUG_KEY" -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug"
fi
"$BT/apksigner.bat" sign --ks "$DEBUG_KEY" --ks-pass pass:android --out "$A/apk/CrimsonSkies-debug.apk" "$O/aligned.apk"
"$BT/apksigner.bat" verify "$A/apk/CrimsonSkies-debug.apk" && echo APK OK
