#ifdef _WIN32
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>

#include "platform/asio_host.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace mr303::platform {

namespace {

// Exact Steinberg ASIO 2.3 ABI structs (4-byte packed on Windows)
#pragma pack(push, 4)

using ASIOBool = long;
using ASIOError = long;
using ASIOSampleRate = double;
using ASIOSampleType = long;

constexpr ASIOError ASE_OK = 0;
constexpr ASIOError ASE_SUCCESS = 0x3f4847a0;

constexpr ASIOSampleType ASIOSTInt16LSB   = 16;
constexpr ASIOSampleType ASIOSTInt24LSB   = 17;
constexpr ASIOSampleType ASIOSTInt32LSB   = 18;
constexpr ASIOSampleType ASIOSTFloat32LSB = 19;
constexpr ASIOSampleType ASIOSTFloat64LSB = 20;
constexpr ASIOSampleType ASIOSTInt32LSB16 = 24;
constexpr ASIOSampleType ASIOSTInt32LSB18 = 25;
constexpr ASIOSampleType ASIOSTInt32LSB20 = 26;
constexpr ASIOSampleType ASIOSTInt32LSB24 = 27;

struct ASIOSamples { unsigned long hi; unsigned long lo; };
struct ASIOTimeStamp { unsigned long hi; unsigned long lo; };

struct ASIOClockSource {
    long index;
    long associatedChannel;
    long associatedGroup;
    ASIOBool isCurrentSource;
    char name[32];
};

struct ASIOChannelInfo {
    long channel;
    ASIOBool isInput;
    ASIOBool isActive;
    long channelGroup;
    ASIOSampleType type;
    char name[32];
};

struct ASIOBufferInfo {
    ASIOBool isInput;
    long channelNum;
    void* buffers[2];
};

struct ASIOTimeInfo {
    double speed;
    ASIOTimeStamp systemTime;
    ASIOSamples samplePosition;
    ASIOSampleRate sampleRate;
    unsigned long flags;
    char reserved[12];
};

struct ASIOTimeCode {
    double speed;
    ASIOSamples timeCodeSamples;
    unsigned long flags;
    char future[64];
};

struct ASIOTime {
    long reserved[4];
    ASIOTimeInfo timeInfo;
    ASIOTimeCode timeCode;
};

struct ASIOCallbacks {
    void (*bufferSwitch)(long doubleBufferIndex, ASIOBool directProcess);
    void (*sampleRateDidChange)(ASIOSampleRate sRate);
    long (*asioMessage)(long selector, long value, void* message, double* opt);
    ASIOTime* (*bufferSwitchTimeInfo)(ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess);
};

// Exact COM interface layout for IASIO
struct IASIO : public IUnknown {
    virtual ASIOBool init(void* sysHandle) = 0;
    virtual void getDriverName(char* name) = 0;
    virtual long getDriverVersion() = 0;
    virtual void getErrorMessage(char* string) = 0;
    virtual ASIOError start() = 0;
    virtual ASIOError stop() = 0;
    virtual ASIOError getChannels(long* numInputChannels, long* numOutputChannels) = 0;
    virtual ASIOError getLatencies(long* inputLatency, long* outputLatency) = 0;
    virtual ASIOError getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) = 0;
    virtual ASIOError canSampleRate(ASIOSampleRate sampleRate) = 0;
    virtual ASIOError getSampleRate(ASIOSampleRate* sampleRate) = 0;
    virtual ASIOError setSampleRate(ASIOSampleRate sampleRate) = 0;
    virtual ASIOError getClockSources(ASIOClockSource* clocks, long* numSources) = 0;
    virtual ASIOError setClockSource(long reference) = 0;
    virtual ASIOError getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) = 0;
    virtual ASIOError getChannelInfo(ASIOChannelInfo* info) = 0;
    virtual ASIOError createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) = 0;
    virtual ASIOError disposeBuffers() = 0;
    virtual ASIOError controlPanel() = 0;
    virtual ASIOError future(long selector, void* opt) = 0;
    virtual ASIOError outputReady() = 0;
};

#pragma pack(pop)

std::string w2u(const std::wstring& ws) {
    if (ws.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(sz > 0 ? sz - 1 : 0, '\0');
    if (sz > 1) WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, out.data(), sz, nullptr, nullptr);
    return out;
}

std::wstring u2w(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), sz);
    return out;
}

float readAsioSample(const void* buf, ASIOSampleType type, int idx) {
    switch (type) {
        case ASIOSTFloat32LSB:
            return static_cast<const float*>(buf)[idx];
        case ASIOSTFloat64LSB:
            return static_cast<float>(static_cast<const double*>(buf)[idx]);
        case ASIOSTInt32LSB:
            return static_cast<float>(static_cast<const int32_t*>(buf)[idx]) / 2147483648.0f;
        case ASIOSTInt32LSB24:
            return static_cast<float>(static_cast<const int32_t*>(buf)[idx] << 8) / 2147483648.0f;
        case ASIOSTInt32LSB20:
            return static_cast<float>(static_cast<const int32_t*>(buf)[idx] << 12) / 2147483648.0f;
        case ASIOSTInt32LSB18:
            return static_cast<float>(static_cast<const int32_t*>(buf)[idx] << 14) / 2147483648.0f;
        case ASIOSTInt32LSB16:
            return static_cast<float>(static_cast<const int32_t*>(buf)[idx] << 16) / 2147483648.0f;
        case ASIOSTInt24LSB: {
            const uint8_t* p = static_cast<const uint8_t*>(buf) + idx * 3;
            int32_t v = (int32_t(p[0]) << 8) | (int32_t(p[1]) << 16) | (int32_t(p[2]) << 24);
            return static_cast<float>(v) / 2147483648.0f;
        }
        case ASIOSTInt16LSB:
            return static_cast<float>(static_cast<const int16_t*>(buf)[idx]) / 32768.0f;
        default:
            return 0.0f;
    }
}

void writeAsioSample(void* buf, ASIOSampleType type, int idx, float val) {
    val = std::clamp(val, -1.0f, 1.0f);
    switch (type) {
        case ASIOSTFloat32LSB:
            static_cast<float*>(buf)[idx] = val;
            break;
        case ASIOSTFloat64LSB:
            static_cast<double*>(buf)[idx] = static_cast<double>(val);
            break;
        case ASIOSTInt32LSB:
            static_cast<int32_t*>(buf)[idx] = static_cast<int32_t>(val * 2147483647.0f);
            break;
        case ASIOSTInt32LSB24:
            static_cast<int32_t*>(buf)[idx] = static_cast<int32_t>(val * 8388607.0f);
            break;
        case ASIOSTInt32LSB20:
            static_cast<int32_t*>(buf)[idx] = static_cast<int32_t>(val * 524287.0f);
            break;
        case ASIOSTInt32LSB18:
            static_cast<int32_t*>(buf)[idx] = static_cast<int32_t>(val * 131071.0f);
            break;
        case ASIOSTInt32LSB16:
            static_cast<int32_t*>(buf)[idx] = static_cast<int32_t>(val * 32767.0f);
            break;
        case ASIOSTInt24LSB: {
            int32_t v = static_cast<int32_t>(val * 8388607.0f);
            uint8_t* p = static_cast<uint8_t*>(buf) + idx * 3;
            p[0] = static_cast<uint8_t>(v & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
            break;
        }
        case ASIOSTInt16LSB:
            static_cast<int16_t*>(buf)[idx] = static_cast<int16_t>(val * 32767.0f);
            break;
        default: break;
    }
}

} // namespace

struct AsioHost::Impl {
    IASIO* driver = nullptr;
    bool buffersCreated = false;
    bool postOutput = false;
    int bufSize = 0;
    int nIn = 0;
    int nOut = 0;
    std::vector<ASIOBufferInfo> bufInfos;
    std::vector<ASIOSampleType> chTypes;
    std::vector<float> tmpIn;
    std::vector<float> tmpOut;
    ASIOCallbacks callbacks{};
    AsioProcessCallback processCb;

    static Impl* s_active;

    static void cbBufferSwitch(long doubleBufferIndex, ASIOBool /*directProcess*/) {
        Impl* self = s_active;
        if (!self || !self->driver || !self->processCb) return;
        int n = self->bufSize;
        if (n <= 0) return;

        // Read up to 2 input channels interleaved
        if (self->nIn > 0) {
            for (int i = 0; i < n; ++i) {
                for (int c = 0; c < self->nIn; ++c) {
                    void* b = self->bufInfos[c].buffers[doubleBufferIndex];
                    self->tmpIn[i * self->nIn + c] = b ? readAsioSample(b, self->chTypes[c], i) : 0.f;
                }
            }
        }

        self->processCb(self->nIn > 0 ? self->tmpIn.data() : nullptr,
                        self->tmpOut.data(), n, self->nIn);

        // Write 2 stereo output channels
        for (int c = 0; c < self->nOut; ++c) {
            int bi = self->nIn + c;
            void* b = self->bufInfos[bi].buffers[doubleBufferIndex];
            if (!b) continue;
            for (int i = 0; i < n; ++i) {
                writeAsioSample(b, self->chTypes[bi], i, self->tmpOut[i * 2 + (c & 1)]);
            }
        }

        if (self->postOutput) self->driver->outputReady();
    }

    static ASIOTime* cbBufferSwitchTimeInfo(ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess) {
        cbBufferSwitch(doubleBufferIndex, directProcess);
        return params;
    }

    static void cbSampleRateDidChange(ASIOSampleRate /*sRate*/) {}

    static long cbAsioMessage(long selector, long value, void* /*message*/, double* /*opt*/) {
        // kAsioSelectorSupported = 1, kAsioEngineVersion = 2, kAsioSupportsTimeInfo = 7
        if (selector == 1) {
            if (value == 2 || value == 3 || value == 7) return 1;
            return 0;
        }
        if (selector == 2) return 2; // ASIO 2.0
        if (selector == 7) return 1;
        return 0;
    }
};

AsioHost::Impl* AsioHost::Impl::s_active = nullptr;

AsioHost::AsioHost() : impl_(new Impl()) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
}

AsioHost::~AsioHost() {
    stopAndClose();
    delete impl_;
}

std::vector<AsioDriverDesc> AsioHost::enumerateDrivers() {
    std::vector<AsioDriverDesc> list;
    HKEY hAsio = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &hAsio) != ERROR_SUCCESS) {
        return list;
    }
    DWORD idx = 0;
    wchar_t subKeyName[256];
    DWORD subKeyLen = 256;
    while (RegEnumKeyExW(hAsio, idx++, subKeyName, &subKeyLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        HKEY hSub = nullptr;
        if (RegOpenKeyExW(hAsio, subKeyName, 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
            wchar_t clsidBuf[128]{};
            wchar_t descBuf[256]{};
            DWORD cSize = sizeof(clsidBuf);
            DWORD dSize = sizeof(descBuf);
            if (RegQueryValueExW(hSub, L"CLSID", nullptr, nullptr, reinterpret_cast<LPBYTE>(clsidBuf), &cSize) == ERROR_SUCCESS) {
                std::wstring disp = subKeyName;
                if (RegQueryValueExW(hSub, L"Description", nullptr, nullptr, reinterpret_cast<LPBYTE>(descBuf), &dSize) == ERROR_SUCCESS && descBuf[0]) {
                    disp = descBuf;
                }
                list.push_back(AsioDriverDesc{w2u(disp), w2u(clsidBuf)});
            }
            RegCloseKey(hSub);
        }
        subKeyLen = 256;
    }
    RegCloseKey(hAsio);
    return list;
}

bool AsioHost::openAndStart(const std::string& clsidStr, void* hwnd, double sampleRate, AsioProcessCallback cb, std::string& errOut) {
    stopAndClose();

    CLSID clsid{};
    std::wstring wClsid = u2w(clsidStr);
    if (FAILED(CLSIDFromString(wClsid.c_str(), &clsid))) {
        errOut = "Invalid ASIO driver CLSID";
        return false;
    }

    IASIO* drv = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, clsid, reinterpret_cast<void**>(&drv));
    if (FAILED(hr) || !drv) {
        errOut = "Could not load ASIO COM driver (CoCreateInstance failed)";
        return false;
    }

    if (!drv->init(hwnd)) {
        char msg[256]{};
        drv->getErrorMessage(msg);
        errOut = msg[0] ? std::string(msg) : "ASIO driver init() failed";
        drv->Release();
        return false;
    }

    char nameBuf[64]{};
    drv->getDriverName(nameBuf);

    long totIn = 0, totOut = 0;
    if (drv->getChannels(&totIn, &totOut) != ASE_OK || totOut < 1) {
        errOut = "ASIO driver reported no output channels";
        drv->Release();
        return false;
    }

    if (drv->canSampleRate(sampleRate) == ASE_OK) {
        drv->setSampleRate(sampleRate);
    }

    long minSz = 64, maxSz = 2048, prefSz = 256, gran = 0;
    if (drv->getBufferSize(&minSz, &maxSz, &prefSz, &gran) != ASE_OK) {
        prefSz = 256;
    }
    int bufSz = static_cast<int>(std::clamp<long>(prefSz > 0 ? prefSz : 256, 32, 4096));

    int useIn = static_cast<int>(std::min<long>(totIn, 2));
    int useOut = static_cast<int>(std::min<long>(totOut, 2));

    impl_->driver = drv;
    impl_->bufSize = bufSz;
    impl_->nIn = useIn;
    impl_->nOut = useOut;
    impl_->processCb = std::move(cb);
    impl_->bufInfos.resize(useIn + useOut);
    impl_->chTypes.resize(useIn + useOut);
    impl_->tmpIn.assign(static_cast<size_t>(bufSz) * std::max(1, useIn), 0.f);
    impl_->tmpOut.assign(static_cast<size_t>(bufSz) * 2, 0.f);

    for (int i = 0; i < useIn; ++i) {
        impl_->bufInfos[i].isInput = 1;
        impl_->bufInfos[i].channelNum = i;
        impl_->bufInfos[i].buffers[0] = impl_->bufInfos[i].buffers[1] = nullptr;
    }
    for (int o = 0; o < useOut; ++o) {
        impl_->bufInfos[useIn + o].isInput = 0;
        impl_->bufInfos[useIn + o].channelNum = o;
        impl_->bufInfos[useIn + o].buffers[0] = impl_->bufInfos[useIn + o].buffers[1] = nullptr;
    }

    impl_->callbacks.bufferSwitch = &Impl::cbBufferSwitch;
    impl_->callbacks.sampleRateDidChange = &Impl::cbSampleRateDidChange;
    impl_->callbacks.asioMessage = &Impl::cbAsioMessage;
    impl_->callbacks.bufferSwitchTimeInfo = &Impl::cbBufferSwitchTimeInfo;

    Impl::s_active = impl_;
    if (drv->createBuffers(impl_->bufInfos.data(), useIn + useOut, bufSz, &impl_->callbacks) != ASE_OK) {
        errOut = "ASIO createBuffers() failed";
        Impl::s_active = nullptr;
        impl_->driver = nullptr;
        drv->Release();
        return false;
    }
    impl_->buffersCreated = true;

    for (int i = 0; i < useIn + useOut; ++i) {
        ASIOChannelInfo ci{};
        ci.channel = impl_->bufInfos[i].channelNum;
        ci.isInput = impl_->bufInfos[i].isInput;
        drv->getChannelInfo(&ci);
        impl_->chTypes[i] = ci.type;
    }
    impl_->postOutput = (drv->outputReady() == ASE_OK);

    if (drv->start() != ASE_OK) {
        errOut = "ASIO start() failed";
        stopAndClose();
        return false;
    }

    running_ = true;
    activeName_ = nameBuf[0] ? std::string(nameBuf) : "ASIO Driver";
    bufferSize_ = bufSz;
    activeInputs_ = useIn;
    activeOutputs_ = useOut;
    return true;
}

void AsioHost::stopAndClose() {
    if (!impl_ || !impl_->driver) return;
    if (running_) {
        impl_->driver->stop();
        running_ = false;
    }
    if (impl_->buffersCreated) {
        impl_->driver->disposeBuffers();
        impl_->buffersCreated = false;
    }
    Impl::s_active = nullptr;
    impl_->driver->Release();
    impl_->driver = nullptr;
    activeName_.clear();
    bufferSize_ = activeInputs_ = activeOutputs_ = 0;
}

void AsioHost::openControlPanel() {
    if (impl_ && impl_->driver) {
        impl_->driver->controlPanel();
    }
}

} // namespace mr303::platform
#endif
