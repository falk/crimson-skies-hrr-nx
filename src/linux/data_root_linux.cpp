// DataRoot (common/data_root.h) in the game. The Android setup screen's library has its own (dlc_jni_android.cpp).
#include "common/data_root.h"
#include "linux/paths_linux.h"

std::filesystem::path DataRoot() { return linuxpaths::DataDir(); }
