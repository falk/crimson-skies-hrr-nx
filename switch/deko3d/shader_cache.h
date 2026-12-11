#pragma once
// GLSL to loaded deko3d shaders: in memory by the source's hash, then the DKSH file <dir>/<hash>.dksh, then UAM.
// A compile writes its DKSH file, so a run only compiles what no earlier run (or a host prebake) has.
#include <deko3d.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gpu {

class ShaderCache {
public:
    enum Stage : uint8_t { kVertex, kFragment };
    // dir/g<version>: version names the GLSL generator (dk::kGeneratorVersion), its shaders kept apart
    void Init(DkDevice dev, const char* dir, uint32_t version);
    // null when it does not compile (the source is saved as <dir>/fail_<hash>.glsl)
    const DkShader* Get(Stage stage, const std::string& glsl);
    // the same without waiting: a shader not loaded yet is read or compiled on the cache's worker thread and null comes
    // back with pending set until a later call finds it ready (the game's draws: a new effect a frame or two late
    // instead of the frame stalled for a UAM compile). Null with pending clear: it does not compile
    const DkShader* GetAsync(Stage stage, const std::string& glsl, bool& pending, uint64_t* hash = nullptr);
    // a shader GetAsync left pending, by the hash it gave: no GLSL to build again while the worker has it (the draws
    // that wait for it ask every frame)
    const DkShader* Poll(uint64_t hash, bool& pending);
    uint32_t Compiled() const { return compiled_; }
    uint32_t Loaded() const { return loaded_; }
    void Stop();

private:
    bool Load(const std::vector<uint8_t>& dksh, DkShader& out);
    void Preload();
    void Work();
    void TakeDone();
    struct Job {
        uint64_t h;
        Stage stage;
        std::string glsl;
        bool ok = false;
        std::vector<uint8_t> dksh;
    };
    bool worker_started_ = false;
    bool stop_ = false;
    std::thread worker_;
    std::atomic<uint32_t> done_count_{0};
    std::mutex jobs_m_;
    std::condition_variable jobs_cv_;
    std::deque<Job> jobs_, done_;
    std::unordered_set<uint64_t> pending_;  // the render thread's: queued or being compiled
    std::mutex compile_m_;                  // UAM, one compile at a time (the worker's and Get's)
    DkDevice dev_ = nullptr;
    std::string dir_;
    std::vector<DkMemBlock> blocks_;
    uint32_t used_ = 0, size_ = 0;
    std::unordered_map<uint64_t, std::unique_ptr<DkShader>> shaders_;
    uint32_t compiled_ = 0, loaded_ = 0;
};

// UAM, GLSL 4.60 to a DKSH image; false with the compiler's message on stderr
bool CompileDksh(ShaderCache::Stage stage, const std::string& glsl, std::vector<uint8_t>& dksh);

}  // namespace gpu
