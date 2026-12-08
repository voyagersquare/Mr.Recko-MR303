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

struct AsioDeviceCaps {
    int totalInputs = 0;
    int totalOutputs = 0;
    int minBufSize = 64;
    int maxBufSize = 2048;
    int prefBufSize = 256;
    int granularity = 0;
    std::vector<std::string> inputNames;
    std::vector<std::string> outputNames;
    std::vector<double> supportedRates;
    std::vector<int> supportedBufSizes;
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

    bool openAndStart(const std::string& clsidStr, void* hwnd,
                      double sampleRate, int requestedBufSize,
                      int outFirstCh, int inFirstCh, bool enableInputs,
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
    int activeOutFirstCh() const { return activeOutFirstCh_; }
    int activeInFirstCh() const { return activeInFirstCh_; }
    double sampleRate() const { return activeSampleRate_; }
    const AsioDeviceCaps& caps() const { return caps_; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    bool running_ = false;
    std::string activeName_;
    std::string activeClsid_;
    int bufferSize_ = 0;
    int activeInputs_ = 0;
    int activeOutputs_ = 0;
    int activeOutFirstCh_ = 0;
    int activeInFirstCh_ = 0;
    double activeSampleRate_ = 44100.0;
    AsioDeviceCaps caps_{};
};

} // namespace mr303::platform

#endif // _WIN32
