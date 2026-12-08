#pragma once
#ifdef _WIN32

#include <functional>
#include <string>
#include <vector>

namespace mr303::platform {

struct AsioDriverDesc {
    std::string name;
    std::string clsid;
};

using AsioProcessCallback = std::function<void(const float* inInterleaved, float* outInterleaved, int numFrames, int inChannels)>;

class AsioHost {
public:
    AsioHost();
    ~AsioHost();

    static std::vector<AsioDriverDesc> enumerateDrivers();

    bool openAndStart(const std::string& clsidStr, void* hwnd, double sampleRate, AsioProcessCallback cb, std::string& errOut);
    void stopAndClose();
    void openControlPanel();

    bool isRunning() const { return running_; }
    std::string activeDriverName() const { return activeName_; }
    int bufferSize() const { return bufferSize_; }
    int numInputs() const { return activeInputs_; }
    int numOutputs() const { return activeOutputs_; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    bool running_ = false;
    std::string activeName_;
    int bufferSize_ = 0;
    int activeInputs_ = 0;
    int activeOutputs_ = 0;
};

} // namespace mr303::platform

#endif // _WIN32
