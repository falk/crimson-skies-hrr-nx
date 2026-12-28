// The DLC import for the Android start screen (SetupActivity.java), in the setup library (libcsdisc.so), which has no
// game in it: the pieces of the runtime that common/dlc.cpp uses are given here. ImportInto also builds on Linux, for
// tests without the game.
#include <string>

#include "app/app.h"
#include "common/data_root.h"
#include "common/dlc.h"
#include "kernel/crypto.h"

#ifdef __ANDROID__
#include <jni.h>
#endif

namespace {
std::filesystem::path g_root;
}

std::filesystem::path DataRoot() { return g_root; }

namespace app {
int Instance() { return 0; }
std::string Sha1(const std::vector<uint8_t>& data) {
    alignas(8) uint8_t ctx[128];
    uint8_t digest[20];
    crypto::ShaInit(ctx);
    crypto::ShaUpdate(ctx, data.data(), data.size());
    crypto::ShaFinal(ctx, digest);
    std::string hex;
    for (uint8_t b : digest) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}
}  // namespace app

dlc::Result ImportInto(const std::filesystem::path& source, const std::filesystem::path& root) {
    g_root = root;
    try {
        return dlc::Import(source);
    } catch (const std::exception& e) {
        return {false, std::string("The import stopped unexpectedly: ") + e.what()};
    }
}

#ifdef __ANDROID__
// the message for the player; it is ASCII
extern "C" JNIEXPORT jstring JNICALL Java_org_csrecomp_crimsonskies_SetupActivity_nativeImportDlc(JNIEnv* env, jclass,
                                                                                                jstring source, jstring root) {
    const char* s = env->GetStringUTFChars(source, nullptr);
    if (!s) return nullptr;  // Java's exception is pending: no further JNI calls
    const char* r = env->GetStringUTFChars(root, nullptr);
    if (!r) {
        env->ReleaseStringUTFChars(source, s);
        return nullptr;
    }
    const dlc::Result result = ImportInto(s, r);
    env->ReleaseStringUTFChars(source, s);
    env->ReleaseStringUTFChars(root, r);
    return env->NewStringUTF(result.message.c_str());
}
#endif
