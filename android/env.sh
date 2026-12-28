# Sourced by build_app.sh and build_apk.sh: where the tools and inputs are (docs/ANDROID.md, "Building from source").
# Set them in the environment, or in env_local.sh in the work folder (outside the repository).
REPO=$(cd "$(dirname "$0")/.." && pwd)
command -v cygpath >/dev/null 2>&1 && REPO=$(cygpath -m "$REPO")
A=${CS_WORK:-$(dirname "$REPO")}  # work folder: build output, downloads/, apk/; by default the one holding the clone
# the Windows form of a /c/... path: Java does not read the other from a list file
command -v cygpath >/dev/null 2>&1 && A=$(cygpath -m "$A")
[ -f "$A/env_local.sh" ] && . "$A/env_local.sh"
SDK=${ANDROID_SDK:-$ANDROID_HOME}
: "${SDK:?set ANDROID_SDK to the Android SDK}" "${JAVA_HOME:?set JAVA_HOME to a JDK}"
export JAVA_HOME  # d8 and apksigner read it
: "${CS_DEPS:?set CS_DEPS to the _deps folder of a desktop build (sdl3-src, vulkan_headers-src)}"
: "${CS_GEN:?set CS_GEN to the generated/game folder of a desktop build}"
NDK=$SDK/ndk/${CS_NDK:-27.1.12297006}
