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
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>

namespace mr303::platform {

// Exact Steinberg ASIO 2.3 ABI structs.
// CRITICAL: Steinberg asio.h uses pack(8) on _WIN64 and pack(4) on 32-bit x86!
#if defined(_WIN64)
#pragma pack(push, 8)
#else
#pragma pack(push, 4)
#endif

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

// ASIO 2.x asioMessage selectors
constexpr long kAsioSelectorSupported    = 1;
constexpr long kAsioEngineVersion        = 2;
constexpr long kAsioResetRequest         = 3;
constexpr long kAsioBufferSizeChange     = 4;
constexpr long kAsioResyncRequest        = 5;
constexpr long kAsioLatenciesChanged     = 6;
constexpr long kAsioSupportsTimeInfo     = 7;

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

// Explicit C-style COM vtable for IASIO.
// Using an explicit lpVtbl struct guarantees 100% binary compatibility across MinGW GCC and MSVC
// and prevents C++ compiler devirtualization of abstract COM interfaces!
struct IASIO_C;
struct IASIOVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IASIO_C* This, REFIID riid, void** ppvObject);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IASIO_C* This);
    ULONG   (STDMETHODCALLTYPE *Release)(IASIO_C* This);
    ASIOBool  (*init)(IASIO_C* This, void* sysHandle);
    void      (*getDriverName)(IASIO_C* This, char* name);
    long      (*getDriverVersion)(IASIO_C* This);
    void      (*getErrorMessage)(IASIO_C* This, char* string);
    ASIOError (*start)(IASIO_C* This);
    ASIOError (*stop)(IASIO_C* This);
    ASIOError (*getChannels)(IASIO_C* This, long* numInputChannels, long* numOutputChannels);
    ASIOError (*getLatencies)(IASIO_C* This, long* inputLatency, long* outputLatency);
    ASIOError (*getBufferSize)(IASIO_C* This, long* minSize, long* maxSize, long* preferredSize, long* granularity);
    ASIOError (*canSampleRate)(IASIO_C* This, ASIOSampleRate sampleRate);
    ASIOError (*getSampleRate)(IASIO_C* This, ASIOSampleRate* sampleRate);
    ASIOError (*setSampleRate)(IASIO_C* This, ASIOSampleRate sampleRate);
    ASIOError (*getClockSources)(IASIO_C* This, ASIOClockSource* clocks, long* numSources);
    ASIOError (*setClockSource)(IASIO_C* This, long reference);
    ASIOError (*getSamplePosition)(IASIO_C* This, ASIOSamples* sPos, ASIOTimeStamp* tStamp);
    ASIOError (*getChannelInfo)(IASIO_C* This, ASIOChannelInfo* info);
    ASIOError (*createBuffers)(IASIO_C* This, ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks);
    ASIOError (*disposeBuffers)(IASIO_C* This);
    ASIOError (*controlPanel)(IASIO_C* This);
    ASIOError (*future)(IASIO_C* This, long selector, void* opt);
    ASIOError (*outputReady)(IASIO_C* This);
};

struct IASIO_C {
    const IASIOVtbl* lpVtbl;
};

#pragma pack(pop)

namespace {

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

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Check that a registered ASIO InprocServer32 DLL exists on disk and matches our process architecture (x64).
bool isValidAsioDllForArch(const std::wstring& path) {
    if (path.empty()) return false;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    IMAGE_DOS_HEADER dos{};
    DWORD bytesRead = 0;
    bool ok = false;
    if (ReadFile(hFile, &dos, sizeof(dos), &bytesRead, nullptr) &&
        bytesRead == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0) {
        if (SetFilePointer(hFile, dos.e_lfanew, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER) {
            DWORD peSig = 0;
            IMAGE_FILE_HEADER fileHdr{};
            if (ReadFile(hFile, &peSig, sizeof(peSig), &bytesRead, nullptr) &&
                bytesRead == sizeof(peSig) && peSig == IMAGE_NT_SIGNATURE &&
                ReadFile(hFile, &fileHdr, sizeof(fileHdr), &bytesRead, nullptr) &&
                bytesRead == sizeof(fileHdr)) {
#if defined(_WIN64)
                ok = (fileHdr.Machine == IMAGE_FILE_MACHINE_AMD64);
#else
                ok = (fileHdr.Machine == IMAGE_FILE_MACHINE_I386);
#endif
            }
        }
    }
    CloseHandle(hFile);
    return ok;
}

std::wstring lookupClsidInprocDll(const std::wstring& clsidStr) {
    std::wstring keyPath = L"SOFTWARE\\Classes\\CLSID\\" + clsidStr + L"\\InprocServer32";
    HKEY hKey = nullptr;
    REGSAM sam = KEY_READ;
#if defined(_WIN64)
    sam |= KEY_WOW64_64KEY;
#endif
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keyPath.c_str(), 0, sam, &hKey) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t rawBuf[1024]{};
    DWORD sz = sizeof(rawBuf);
    DWORD type = 0;
    std::wstring result;
    if (RegQueryValueExW(hKey, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(rawBuf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && rawBuf[0]) {
        wchar_t expBuf[1024]{};
        DWORD n = ExpandEnvironmentStringsW(rawBuf, expBuf, 1024);
        result = (n > 0 && n < 1024) ? std::wstring(expBuf) : std::wstring(rawBuf);
        // Strip surrounding quotes if present
        if (result.size() >= 2 && result.front() == L'"' && result.back() == L'"') {
            result = result.substr(1, result.size() - 2);
        }
    }
    RegCloseKey(hKey);
    return result;
}

bool isValidVtbl(const IASIO_C* drv) {
    if (!drv || !drv->lpVtbl) return false;
    const auto* v = drv->lpVtbl;
    return v->Release && v->init && v->getDriverName && v->getErrorMessage &&
           v->start && v->stop && v->getChannels && v->getBufferSize &&
           v->canSampleRate && v->getSampleRate && v->setSampleRate &&
           v->getChannelInfo && v->createBuffers && v->disposeBuffers;
}

// Exception-protected wrapper for 3rd-party ASIO COM DLL calls (native SEH on MSVC, C++ try/catch on MinGW).
template <typename Fn>
bool safeCallDriver(Fn&& fn) {
#if defined(_MSC_VER)
    __try {
        fn();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    try {
        fn();
        return true;
    } catch (...) {
        return false;
    }
#endif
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
    IASIO_C* driver = nullptr;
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
    AsioResetCallback resetCb;

    std::atomic<bool> callbackEnabled{false};
    std::mutex cbMutex;

    static std::atomic<Impl*> s_active;

    static void cbBufferSwitch(long doubleBufferIndex, ASIOBool /*directProcess*/) {
        Impl* self = s_active.load(std::memory_order_acquire);
        if (!self || !self->callbackEnabled.load(std::memory_order_acquire)) return;
        if (doubleBufferIndex != 0 && doubleBufferIndex != 1) return;

        // Non-blocking lock in realtime audio thread; if stopAndClose holds cbMutex we exit immediately.
        std::unique_lock<std::mutex> lock(self->cbMutex, std::try_to_lock);
        if (!lock.owns_lock()) return;
        if (!self->callbackEnabled.load(std::memory_order_relaxed)) return;

        IASIO_C* drv = self->driver;
        if (!drv || !drv->lpVtbl || !self->processCb) return;

        const int n = self->bufSize;
        const int nIn = self->nIn;
        const int nOut = self->nOut;
        if (n <= 0 || nOut <= 0) return;
        if (static_cast<int>(self->bufInfos.size()) < nIn + nOut) return;
        if (static_cast<int>(self->chTypes.size()) < nIn + nOut) return;
        if (static_cast<int>(self->tmpOut.size()) < n * 2) return;

        // Read input channels interleaved
        if (nIn > 0 && static_cast<int>(self->tmpIn.size()) >= n * nIn) {
            for (int i = 0; i < n; ++i) {
                for (int c = 0; c < nIn; ++c) {
                    void* b = self->bufInfos[c].buffers[doubleBufferIndex];
                    self->tmpIn[static_cast<size_t>(i) * nIn + c] =
                        b ? readAsioSample(b, self->chTypes[c], i) : 0.f;
                }
            }
        }

        self->processCb(nIn > 0 ? self->tmpIn.data() : nullptr,
                        self->tmpOut.data(), n, nIn);

        // Write output channels
        for (int c = 0; c < nOut; ++c) {
            const int bi = nIn + c;
            void* b = self->bufInfos[bi].buffers[doubleBufferIndex];
            if (!b) continue;
            const ASIOSampleType st = self->chTypes[bi];
            const int stereoCh = c & 1;
            for (int i = 0; i < n; ++i) {
                writeAsioSample(b, st, i, self->tmpOut[static_cast<size_t>(i) * 2 + stereoCh]);
            }
        }

        if (self->postOutput && drv->lpVtbl->outputReady) {
            drv->lpVtbl->outputReady(drv);
        }
    }

    static ASIOTime* cbBufferSwitchTimeInfo(ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess) {
        cbBufferSwitch(doubleBufferIndex, directProcess);
        return params;
    }

    static void cbSampleRateDidChange(ASIOSampleRate /*sRate*/) {}

    static long cbAsioMessage(long selector, long value, void* /*message*/, double* /*opt*/) {
        switch (selector) {
            case kAsioSelectorSupported:
                if (value == kAsioEngineVersion ||
                    value == kAsioResetRequest ||
                    value == kAsioResyncRequest ||
                    value == kAsioLatenciesChanged ||
                    value == kAsioSupportsTimeInfo) {
                    return 1;
                }
                return 0;
            case kAsioEngineVersion:
                return 2; // ASIO 2.0
            case kAsioResetRequest: {
                Impl* self = s_active.load(std::memory_order_acquire);
                if (self && self->resetCb) {
                    self->resetCb();
                }
                return 1;
            }
            case kAsioBufferSizeChange:
                return 0;
            case kAsioResyncRequest:
            case kAsioLatenciesChanged:
            case kAsioSupportsTimeInfo:
                return 1;
            default:
                return 0;
        }
    }
};

std::atomic<AsioHost::Impl*> AsioHost::Impl::s_active{nullptr};

AsioHost::AsioHost() : impl_(new Impl()) {}

AsioHost::~AsioHost() {
    stopAndClose();
    delete impl_;
    impl_ = nullptr;
}

std::vector<AsioDriverDesc> AsioHost::enumerateDrivers() {
    std::vector<AsioDriverDesc> list;
    std::set<std::string> seenClsids;

    HKEY hAsio = nullptr;
    REGSAM sam = KEY_READ;
#if defined(_WIN64)
    sam |= KEY_WOW64_64KEY;
#endif
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, sam, &hAsio) != ERROR_SUCCESS) {
        return list;
    }

    DWORD idx = 0;
    wchar_t subKeyName[256];
    DWORD subKeyLen = 256;
    while (RegEnumKeyExW(hAsio, idx++, subKeyName, &subKeyLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        HKEY hSub = nullptr;
        if (RegOpenKeyExW(hAsio, subKeyName, 0, sam, &hSub) == ERROR_SUCCESS) {
            wchar_t clsidBuf[128]{};
            wchar_t descBuf[256]{};
            DWORD cSize = sizeof(clsidBuf);
            DWORD dSize = sizeof(descBuf);
            if (RegQueryValueExW(hSub, L"CLSID", nullptr, nullptr, reinterpret_cast<LPBYTE>(clsidBuf), &cSize) == ERROR_SUCCESS &&
                clsidBuf[0]) {
                std::wstring wClsid(clsidBuf);
                std::wstring dllPath = lookupClsidInprocDll(wClsid);
                // Only list drivers with an existing, matching-architecture (64-bit) COM DLL!
                if (!dllPath.empty() && isValidAsioDllForArch(dllPath)) {
                    std::string clsidUtf8 = w2u(wClsid);
                    std::string keyLower = toLowerAscii(clsidUtf8);
                    if (seenClsids.insert(keyLower).second) {
                        std::wstring disp = subKeyName;
                        if (RegQueryValueExW(hSub, L"Description", nullptr, nullptr, reinterpret_cast<LPBYTE>(descBuf), &dSize) == ERROR_SUCCESS && descBuf[0]) {
                            disp = descBuf;
                        }
                        list.push_back(AsioDriverDesc{w2u(disp), clsidUtf8, w2u(dllPath)});
                    }
                }
            }
            RegCloseKey(hSub);
        }
        subKeyLen = 256;
    }
    RegCloseKey(hAsio);

    std::sort(list.begin(), list.end(), [](const AsioDriverDesc& a, const AsioDriverDesc& b) {
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });
    return list;
}

bool AsioHost::openAndStart(const std::string& clsidStr, void* hwnd,
                            double sampleRate, int requestedBufSize,
                            int outFirstCh, int inFirstCh, bool enableInputs,
                            AsioProcessCallback cb, std::string& errOut,
                            AsioResetCallback onReset) {
    stopAndClose();
    errOut.clear();

    CLSID clsid{};
    std::wstring wClsid = u2w(clsidStr);
    if (FAILED(CLSIDFromString(wClsid.c_str(), &clsid))) {
        errOut = "Invalid ASIO driver CLSID";
        return false;
    }

    std::wstring dllPath = lookupClsidInprocDll(wClsid);
    if (dllPath.empty() || !isValidAsioDllForArch(dllPath)) {
        errOut = "ASIO driver DLL is missing or not 64-bit (x64)";
        return false;
    }

    IASIO_C* drv = nullptr;
    HRESULT hr = E_FAIL;
    if (!safeCallDriver([&] {
            hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, clsid, reinterpret_cast<void**>(&drv));
        }) || FAILED(hr) || !isValidVtbl(drv)) {
        errOut = "Could not create ASIO COM driver instance (CoCreateInstance failed)";
        if (drv && drv->lpVtbl && drv->lpVtbl->Release) {
            safeCallDriver([&] { drv->lpVtbl->Release(drv); });
        }
        return false;
    }

    ASIOBool initOk = 0;
    char errMsg[512]{};
    bool noCrash = safeCallDriver([&] {
        initOk = drv->lpVtbl->init(drv, hwnd);
        if (!initOk) {
            drv->lpVtbl->getErrorMessage(drv, errMsg);
        }
    });
    if (!noCrash || !initOk) {
        errOut = errMsg[0] ? std::string(errMsg) : "ASIO driver init() failed (is the audio device connected?)";
        safeCallDriver([&] { drv->lpVtbl->Release(drv); });
        return false;
    }

    char nameBuf[256]{};
    long totIn = 0, totOut = 0;
    ASIOError chErr = -1;
    noCrash = safeCallDriver([&] {
        drv->lpVtbl->getDriverName(drv, nameBuf);
        chErr = drv->lpVtbl->getChannels(drv, &totIn, &totOut);
    });
    if (!noCrash || chErr != ASE_OK || totOut < 1) {
        errOut = "ASIO driver reported no active output channels";
        safeCallDriver([&] { drv->lpVtbl->Release(drv); });
        return false;
    }

    // Query device capabilities (channel names, supported sample rates, buffer sizes)
    AsioDeviceCaps devCaps{};
    devCaps.totalInputs = static_cast<int>(std::clamp<long>(totIn, 0, 64));
    devCaps.totalOutputs = static_cast<int>(std::clamp<long>(totOut, 0, 64));

    double actualRate = sampleRate;
    safeCallDriver([&] {
        constexpr double kStdRates[] = {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0};
        for (double r : kStdRates) {
            if (drv->lpVtbl->canSampleRate(drv, r) == ASE_OK) {
                devCaps.supportedRates.push_back(r);
            }
        }
        if (drv->lpVtbl->canSampleRate(drv, sampleRate) == ASE_OK) {
            drv->lpVtbl->setSampleRate(drv, sampleRate);
        }
        double sr = 0.0;
        if (drv->lpVtbl->getSampleRate(drv, &sr) == ASE_OK && sr >= 8000.0 && sr <= 384000.0) {
            actualRate = sr;
            if (std::find(devCaps.supportedRates.begin(), devCaps.supportedRates.end(), sr) == devCaps.supportedRates.end()) {
                devCaps.supportedRates.push_back(sr);
                std::sort(devCaps.supportedRates.begin(), devCaps.supportedRates.end());
            }
        }
        for (int i = 0; i < devCaps.totalOutputs; ++i) {
            ASIOChannelInfo ci{};
            ci.channel = i;
            ci.isInput = 0;
            if (drv->lpVtbl->getChannelInfo(drv, &ci) == ASE_OK && ci.name[0]) {
                devCaps.outputNames.emplace_back(ci.name);
            } else {
                devCaps.outputNames.emplace_back("Out " + std::to_string(i + 1));
            }
        }
        for (int i = 0; i < devCaps.totalInputs; ++i) {
            ASIOChannelInfo ci{};
            ci.channel = i;
            ci.isInput = 1;
            if (drv->lpVtbl->getChannelInfo(drv, &ci) == ASE_OK && ci.name[0]) {
                devCaps.inputNames.emplace_back(ci.name);
            } else {
                devCaps.inputNames.emplace_back("In " + std::to_string(i + 1));
            }
        }
    });
    if (devCaps.supportedRates.empty()) {
        devCaps.supportedRates.push_back(actualRate);
    }

    long minSz = 64, maxSz = 4096, prefSz = 256, gran = 0;
    ASIOError bsErr = -1;
    safeCallDriver([&] {
        bsErr = drv->lpVtbl->getBufferSize(drv, &minSz, &maxSz, &prefSz, &gran);
    });
    if (bsErr != ASE_OK || minSz <= 0 || maxSz < minSz) {
        minSz = 64; maxSz = 4096; prefSz = 256; gran = 0;
    }
    devCaps.minBufSize = static_cast<int>(minSz);
    devCaps.maxBufSize = static_cast<int>(maxSz);
    devCaps.prefBufSize = static_cast<int>(prefSz);
    devCaps.granularity = static_cast<int>(gran);

    // Build list of valid buffer sizes for the UI dropdown
    auto addBufCandidate = [&](int s) {
        if (s < minSz || s > maxSz) return;
        if (gran > 0 && ((s - minSz) % gran) != 0) return;
        if (std::find(devCaps.supportedBufSizes.begin(), devCaps.supportedBufSizes.end(), s) == devCaps.supportedBufSizes.end()) {
            devCaps.supportedBufSizes.push_back(s);
        }
    };
    if (minSz == maxSz) {
        devCaps.supportedBufSizes.push_back(static_cast<int>(minSz));
    } else {
        for (int s : {32, 48, 64, 96, 128, 160, 192, 256, 384, 512, 768, 1024, 1536, 2048, 4096}) {
            addBufCandidate(s);
        }
        addBufCandidate(static_cast<int>(prefSz));
        addBufCandidate(static_cast<int>(minSz));
        addBufCandidate(static_cast<int>(maxSz));
        std::sort(devCaps.supportedBufSizes.begin(), devCaps.supportedBufSizes.end());
    }

    long chosenSz = prefSz;
    if (requestedBufSize > 0 && requestedBufSize >= minSz && requestedBufSize <= maxSz) {
        if (gran == -1) {
            // Power of 2 required
            long p = 1;
            while (p < requestedBufSize && p * 2 <= maxSz) p <<= 1;
            chosenSz = std::clamp<long>(p, minSz, maxSz);
        } else if (gran > 0) {
            long steps = (requestedBufSize - minSz) / gran;
            chosenSz = std::clamp<long>(minSz + steps * gran, minSz, maxSz);
        } else {
            chosenSz = (minSz == maxSz) ? minSz : requestedBufSize;
        }
    } else if (chosenSz < minSz || chosenSz > maxSz) {
        chosenSz = std::clamp<long>(256, minSz, maxSz);
    }
    if (chosenSz <= 0) chosenSz = 256;
    if (chosenSz > 16384) chosenSz = 16384;
    const int bufSz = static_cast<int>(chosenSz);

    // Clamp selected output/input stereo pair indices
    outFirstCh = std::clamp(outFirstCh, 0, std::max(0, devCaps.totalOutputs - 1));
    int maxOut = std::min(2, devCaps.totalOutputs - outFirstCh);
    if (maxOut < 1) { outFirstCh = 0; maxOut = std::min(2, devCaps.totalOutputs); }

    inFirstCh = std::clamp(inFirstCh, 0, std::max(0, devCaps.totalInputs - 1));
    int maxIn = (enableInputs && devCaps.totalInputs > 0) ? std::min(2, devCaps.totalInputs - inFirstCh) : 0;

    // Try duplex first (if enabled & driver has inputs), then automatically fall back to output-only!
    int attempts[2][2] = {
        { maxIn, maxOut },
        { 0,     maxOut }
    };
    int numAttempts = (maxIn > 0) ? 2 : 1;

    bool created = false;
    int finalIn = 0;
    int finalOut = maxOut;

    impl_->driver = drv;
    impl_->processCb = std::move(cb);
    impl_->resetCb = std::move(onReset);
    impl_->callbacks.bufferSwitch = &Impl::cbBufferSwitch;
    impl_->callbacks.sampleRateDidChange = &Impl::cbSampleRateDidChange;
    impl_->callbacks.asioMessage = &Impl::cbAsioMessage;
    impl_->callbacks.bufferSwitchTimeInfo = &Impl::cbBufferSwitchTimeInfo;
    impl_->callbackEnabled.store(false, std::memory_order_release);

    for (int a = 0; a < numAttempts && !created; ++a) {
        int useIn  = attempts[a][0];
        int useOut = attempts[a][1];
        int totalCh = useIn + useOut;

        impl_->bufSize = bufSz;
        impl_->nIn = useIn;
        impl_->nOut = useOut;
        impl_->bufInfos.assign(static_cast<size_t>(totalCh), ASIOBufferInfo{});
        impl_->chTypes.assign(static_cast<size_t>(totalCh), ASIOSTInt32LSB);
        impl_->tmpIn.assign(static_cast<size_t>(bufSz) * std::max(1, useIn), 0.f);
        impl_->tmpOut.assign(static_cast<size_t>(bufSz) * 2, 0.f);

        for (int i = 0; i < useIn; ++i) {
            impl_->bufInfos[i].isInput = 1;
            impl_->bufInfos[i].channelNum = inFirstCh + i;
            impl_->bufInfos[i].buffers[0] = nullptr;
            impl_->bufInfos[i].buffers[1] = nullptr;
        }
        for (int o = 0; o < useOut; ++o) {
            impl_->bufInfos[useIn + o].isInput = 0;
            impl_->bufInfos[useIn + o].channelNum = outFirstCh + o;
            impl_->bufInfos[useIn + o].buffers[0] = nullptr;
            impl_->bufInfos[useIn + o].buffers[1] = nullptr;
        }

        Impl::s_active.store(impl_, std::memory_order_release);
        ASIOError cbErr = -1;
        noCrash = safeCallDriver([&] {
            cbErr = drv->lpVtbl->createBuffers(drv, impl_->bufInfos.data(), totalCh, bufSz, &impl_->callbacks);
        });
        if (noCrash && cbErr == ASE_OK) {
            created = true;
            finalIn = useIn;
            finalOut = useOut;
            impl_->buffersCreated = true;
        } else {
            Impl::s_active.store(nullptr, std::memory_order_release);
        }
    }

    if (!created) {
        errOut = "ASIO createBuffers() failed (driver may be in use by another app or sample rate mismatch)";
        impl_->driver = nullptr;
        impl_->processCb = nullptr;
        impl_->resetCb = nullptr;
        safeCallDriver([&] { drv->lpVtbl->Release(drv); });
        return false;
    }

    // Query channel sample types while callbacks are still muted
    safeCallDriver([&] {
        for (int i = 0; i < finalIn + finalOut; ++i) {
            ASIOChannelInfo ci{};
            ci.channel = impl_->bufInfos[i].channelNum;
            ci.isInput = impl_->bufInfos[i].isInput;
            if (drv->lpVtbl->getChannelInfo(drv, &ci) == ASE_OK) {
                impl_->chTypes[i] = ci.type;
            }
        }
        impl_->postOutput = (drv->lpVtbl->outputReady && drv->lpVtbl->outputReady(drv) == ASE_OK);
    });

    // Arm audio callback right before starting the driver stream
    impl_->callbackEnabled.store(true, std::memory_order_release);

    ASIOError startErr = -1;
    noCrash = safeCallDriver([&] {
        startErr = drv->lpVtbl->start(drv);
    });
    if (!noCrash || startErr != ASE_OK) {
        errOut = "ASIO start() failed";
        stopAndClose();
        return false;
    }

    running_ = true;
    activeName_ = nameBuf[0] ? std::string(nameBuf) : "ASIO Driver";
    activeClsid_ = clsidStr;
    bufferSize_ = bufSz;
    activeInputs_ = finalIn;
    activeOutputs_ = finalOut;
    activeOutFirstCh_ = outFirstCh;
    activeInFirstCh_ = inFirstCh;
    activeSampleRate_ = actualRate;
    caps_ = std::move(devCaps);
    return true;
}

void AsioHost::stopAndClose() {
    if (!impl_) return;

    // 1. Immediately mute any realtime audio callbacks
    impl_->callbackEnabled.store(false, std::memory_order_release);

    // 2. Wait for any in-flight bufferSwitch callback to exit cleanly
    {
        std::lock_guard<std::mutex> lock(impl_->cbMutex);
    }

    IASIO_C* drv = impl_->driver;
    if (drv && drv->lpVtbl) {
        if (running_ && drv->lpVtbl->stop) {
            safeCallDriver([&] { drv->lpVtbl->stop(drv); });
            running_ = false;
            Sleep(25);
        }
        if (impl_->buffersCreated && drv->lpVtbl->disposeBuffers) {
            safeCallDriver([&] { drv->lpVtbl->disposeBuffers(drv); });
            impl_->buffersCreated = false;
            Sleep(15);
        }
        Impl::s_active.store(nullptr, std::memory_order_release);
        if (drv->lpVtbl->Release) {
            safeCallDriver([&] { drv->lpVtbl->Release(drv); });
        }
    } else {
        Impl::s_active.store(nullptr, std::memory_order_release);
    }

    running_ = false;
    impl_->buffersCreated = false;
    impl_->postOutput = false;
    impl_->driver = nullptr;
    impl_->processCb = nullptr;
    impl_->resetCb = nullptr;
    impl_->bufInfos.clear();
    impl_->chTypes.clear();
    impl_->tmpIn.clear();
    impl_->tmpOut.clear();
    activeName_.clear();
    activeClsid_.clear();
    bufferSize_ = 0;
    activeInputs_ = 0;
    activeOutputs_ = 0;
    activeOutFirstCh_ = 0;
    activeInFirstCh_ = 0;
    activeSampleRate_ = 44100.0;
    caps_ = {};
}

void AsioHost::openControlPanel() {
    if (impl_ && impl_->driver && impl_->driver->lpVtbl && impl_->driver->lpVtbl->controlPanel) {
        IASIO_C* drv = impl_->driver;
        safeCallDriver([&] { drv->lpVtbl->controlPanel(drv); });
    }
}

} // namespace mr303::platform
#endif
