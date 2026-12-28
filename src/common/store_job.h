#pragma once
// The Xbox Store import as the game uses it (issue #16): the converter in store_import.h with this build's accepted
// xbe, the assets folder as its destination, a worker thread for the launcher and the command line.
//  - CrimsonSkies.exe --import-store [<DefaultPackage>] [--verify-only]: no window; prints "progress <0-1> <text>" lines,
//    exit 0 when the image is in assets\ (or already was), 1 otherwise. Without a path it looks for the install.
//  - --game <DefaultPackage or its folder>: imported on first use, then the game starts from the image.
#include <filesystem>
#include <string>

namespace store_job {

bool Wanted();  // --import-store on the command line
int Run(std::string& image);  // the process exit code; image: the path of the finished image

// --game named a Store package: imports it (no window, a log line each) and points game_path at the image; true when
// game_path was changed
bool FromGameArgument(std::string& game_path);

// the launcher's button
bool Start(const std::filesystem::path& package);  // a worker thread; false when one is running
void Cancel();
void Shutdown();  // cancels and waits: before the launcher closes
bool Running();
double Progress();      // 0-1
std::string Message();  // what it is doing, or why it stopped
bool Failed();
bool TakeDone(std::filesystem::path& iso);  // the finished image, once per success

}  // namespace store_job
