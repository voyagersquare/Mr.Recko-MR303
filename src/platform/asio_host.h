#pragma once
#ifdef _WIN32

#include <functional>
#include <string>
#include <vector>

namespace mr303::platform {

struct AsioDriverDesc {
    std::string name;
    std::string clsid;
    std::string dllPath;
};

using AsioProcessCallback = std::function<void(const float* inInterleaved, float* outInterleaved, int numFrames, int inChannels)>;
using AsioResetCallback = std::function<void()>;

class AsioHost {
public:
    AsioHost();
    ~AsioHost();

    AsioHost(const AsioHost&) = delete;
    AsioHost& operator=(const AsioHost&) = delete;

    static std::vector<AsioDriverDesc> enumerateDrivers();

    bool openAndStart(const std::string& clsidStr, void* hwnd, double sampleRate,
                      AsioProcessCallback cb, std::string& errOut,
                      AsioResetCallback onReset = nullptr);
    void stopAndClose();
    void openControlPanel();

    bool isRunning() const { return running_; }
    std::string activeDriverName() const { return activeName_; }
    std::string activeClsid() const { return activeClsid_; }
    int bufferSize() const { return bufferSize_; }
    int numInputs() const { return activeInputs_; }
    int numOutputs() const { return activeOutputs_; }
    double sampleRate() const { return activeSampleRate_; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    bool running_ = false;
    std::string activeName_;
    std::string activeClsid_;
    int bufferSize_ = 0;
    int activeInputs_ = 0;
    int activeOutputs_ = 0;
    double activeSampleRate_ = 44100.0;
};

} // namespace mr303::platform

#endif // _WIN32
