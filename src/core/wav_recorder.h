#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace mr303 {

// Real-time-safe stereo 16-bit 44.1 kHz WAV recorder for capturing SP-303 Master Output to PC
class WavStreamRecorder {
public:
    ~WavStreamRecorder() { stop(); }

    bool start(const std::string& path, uint32_t sampleRate = 44100) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (recording_) stopLocked();
        file_.open(path, std::ios::binary | std::ios::trunc);
        if (!file_) return false;
        sampleRate_ = sampleRate;
        dataBytes_ = 0;
        // Write placeholder 44-byte WAV header
        uint8_t hdr[44]{};
        file_.write(reinterpret_cast<const char*>(hdr), 44);
        recording_.store(true, std::memory_order_release);
        path_ = path;
        return file_.good();
    }

    void writeFrames(const float* interleavedStereo, int numFrames) {
        if (!recording_.load(std::memory_order_acquire) || !interleavedStereo || numFrames <= 0) return;
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || !file_.is_open()) return;
        scratch_.resize(static_cast<size_t>(numFrames) * 2);
        for (int i = 0; i < numFrames * 2; ++i) {
            float s = std::clamp(interleavedStereo[i], -1.0f, 1.0f);
            scratch_[i] = static_cast<int16_t>(s * 32767.0f);
        }
        uint32_t bytes = static_cast<uint32_t>(numFrames * 4);
        file_.write(reinterpret_cast<const char*>(scratch_.data()), bytes);
        dataBytes_ += bytes;
    }

    void stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopLocked();
    }

    bool isRecording() const { return recording_.load(std::memory_order_acquire); }
    std::string filePath() const { return path_; }

private:
    void stopLocked() {
        if (!recording_.exchange(false, std::memory_order_acq_rel)) return;
        if (file_.is_open()) {
            file_.seekp(0, std::ios::beg);
            uint32_t riffSize = 36 + dataBytes_;
            uint16_t audioFmt = 1, ch = 2, blockAlign = 4, bits = 16;
            uint32_t fmtSz = 16, byteRate = sampleRate_ * 4;
            file_.write("RIFF", 4);
            file_.write(reinterpret_cast<const char*>(&riffSize), 4);
            file_.write("WAVE", 4);
            file_.write("fmt ", 4);
            file_.write(reinterpret_cast<const char*>(&fmtSz), 4);
            file_.write(reinterpret_cast<const char*>(&audioFmt), 2);
            file_.write(reinterpret_cast<const char*>(&ch), 2);
            file_.write(reinterpret_cast<const char*>(&sampleRate_), 4);
            file_.write(reinterpret_cast<const char*>(&byteRate), 4);
            file_.write(reinterpret_cast<const char*>(&blockAlign), 2);
            file_.write(reinterpret_cast<const char*>(&bits), 2);
            file_.write("data", 4);
            file_.write(reinterpret_cast<const char*>(&dataBytes_), 4);
            file_.flush();
            file_.close();
        }
    }

    std::mutex mutex_;
    std::ofstream file_;
    std::vector<int16_t> scratch_;
    std::atomic<bool> recording_{false};
    uint32_t sampleRate_ = 44100;
    uint32_t dataBytes_ = 0;
    std::string path_;
};

// Lock-free SPSC stereo ring buffer connecting WASAPI PC System Audio Loopback capture to the SP-303 input!
class StereoRingBuffer {
public:
    explicit StereoRingBuffer(size_t capacityFrames = 16384)
        : cap_(capacityFrames), buf_(capacityFrames * 2, 0.f) {}

    void clear() {
        readIdx_.store(0, std::memory_order_relaxed);
        writeIdx_.store(0, std::memory_order_relaxed);
    }

    void push(const float* interleavedStereo, size_t frames) {
        size_t w = writeIdx_.load(std::memory_order_relaxed);
        size_t r = readIdx_.load(std::memory_order_acquire);
        size_t avail = cap_ - 1 - ((w - r + cap_) % cap_);
        size_t toWrite = std::min(frames, avail);
        for (size_t i = 0; i < toWrite; ++i) {
            size_t idx = ((w + i) % cap_) * 2;
            buf_[idx]     = interleavedStereo[i * 2];
            buf_[idx + 1] = interleavedStereo[i * 2 + 1];
        }
        writeIdx_.store((w + toWrite) % cap_, std::memory_order_release);
    }

    void pop(float* outInterleavedStereo, size_t frames) {
        size_t r = readIdx_.load(std::memory_order_relaxed);
        size_t w = writeIdx_.load(std::memory_order_acquire);
        size_t avail = (w - r + cap_) % cap_;
        size_t toRead = std::min(frames, avail);
        for (size_t i = 0; i < toRead; ++i) {
            size_t idx = ((r + i) % cap_) * 2;
            outInterleavedStereo[i * 2]     = buf_[idx];
            outInterleavedStereo[i * 2 + 1] = buf_[idx + 1];
        }
        for (size_t i = toRead; i < frames; ++i) {
            outInterleavedStereo[i * 2]     = 0.f;
            outInterleavedStereo[i * 2 + 1] = 0.f;
        }
        readIdx_.store((r + toRead) % cap_, std::memory_order_release);
    }

private:
    size_t cap_;
    std::vector<float> buf_;
    std::atomic<size_t> readIdx_{0};
    std::atomic<size_t> writeIdx_{0};
};

} // namespace mr303
