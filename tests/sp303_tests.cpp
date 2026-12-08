#include "core/audio_io.h"
#include "core/midi_mapper.h"
#include "core/sp303_machine.h"
#include "core/wav_recorder.h"
#include "dsp/sp303_effects.h"
#include "ui/sp303_renderer.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

static void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
    std::cout << "[PASS] " << msg << "\n";
}

int main() {
    using namespace mr303;

    // 1. Verify ALL 26 DSP Effects produce clean, finite, active audio
    {
        dsp::SP303EffectsProcessor fx;
        fx.setSyncBpm(120.0f);
        for (int e = 1; e <= 26; ++e) {
            auto et = static_cast<EffectType>(e);
            fx.setEffect(et);
            fx.setKnobs(0.55f, 0.45f, 0.65f);
            double energy = 0.0;
            bool finite = true;
            for (int i = 0; i < 4096; ++i) {
                float t = static_cast<float>(i) / kSampleRate;
                float l = 0.45f * std::sin(2.0f * 3.14159265f * 220.0f * t) + 0.25f * std::sin(2.0f * 3.14159265f * 880.0f * t);
                float r = 0.45f * std::sin(2.0f * 3.14159265f * 330.0f * t) - 0.20f * std::sin(2.0f * 3.14159265f * 660.0f * t);
                fx.process(l, r);
                if (!std::isfinite(l) || !std::isfinite(r) || std::fabs(l) > 20.f || std::fabs(r) > 20.f) {
                    finite = false;
                    break;
                }
                energy += l * l + r * r;
            }
            if (!finite || energy < 1e-4) {
                std::cerr << "[FAIL] Effect #" << e << " finite=" << finite << " energy=" << energy << "\n";
                return 1;
            }
        }
        check(true, "All 26 SP-303 DSP effects produce clean finite audio");
    }

    // 2. Verify Isolator full kill (0,0,0 -> silence!) & Vinyl Sim noise generation
    {
        dsp::SP303EffectsProcessor fx;
        fx.setEffect(EffectType::Isolator);
        fx.setKnobs(0.0f, 0.0f, 0.0f);
        // Settle smoother
        for (int i = 0; i < 6000; ++i) { float l = 0.5f, r = 0.5f; fx.process(l, r); }
        float peak = 0.f;
        for (int i = 0; i < 1024; ++i) {
            float l = 0.5f * std::sin(i * 0.08f), r = l;
            fx.process(l, r);
            peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
        }
        check(peak < 0.01f, "Isolator full-kill (0,0,0) silences signal");

        fx.setEffect(EffectType::VinylSim);
        fx.setKnobs(0.75f, 0.85f, 0.50f);
        double noiseEnergy = 0.0;
        for (int i = 0; i < 8000; ++i) {
            float l = 0.f, r = 0.f;
            fx.process(l, r);
            if (i > 2000) noiseEnergy += l * l + r * r;
        }
        check(noiseEnergy > 0.01, "Vinyl Sim generates analog vinyl surface noise & crackle");
    }

    // 3. Verify fresh launch opens 100% EMPTY (zero preloaded samples, zero preloaded patterns!)
    SP303Machine sp;
    sp.powerOn(true); // skip 1.15s boot wait for fast test
    {
        bool anySample = false, anyPattern = false;
        for (int i = 0; i < kTotalPads; ++i) {
            if (sp.sampleSlot(i).hasData) anySample = true;
            if (sp.patternSlot(i).hasData) anyPattern = true;
        }
        check(!anySample && !anyPattern, "Program opens completely empty (0 samples, 0 patterns)");
    }
    // Load optional Demo Kit explicitly to exercise Bank A & Pattern A1 DSP/state tests
    sp.resetFactoryData();
    std::vector<float> dummyIn(512 * 2, 0.f);
    std::vector<float> out(512 * 2, 0.f);

    // Trigger Factory Bank A Pad 1 (Kick) and verify non-silent audio output
    sp.onButtonDown(ui::PAD_1);
    sp.processAudioBlock(nullptr, out.data(), 512, 0);
    sp.onButtonUp(ui::PAD_1);
    float kickPeak = 0.f;
    for (float s : out) kickPeak = std::max(kickPeak, std::fabs(s));
    check(kickPeak > 0.1f, "Factory Bank A Pad 1 plays punchy audio");

    // Verify Demo Pattern A1 plays audio via [PATTERN SELECT] -> [PAD 1]
    sp.onButtonDown(ui::BTN_PATTERN_SEL); sp.onButtonUp(ui::BTN_PATTERN_SEL);
    auto snapPtn = sp.getUiSnapshot();
    check(snapPtn.display.chars[0] == 'P' && snapPtn.display.chars[1] == 't' && snapPtn.display.chars[2] == 'n',
          "PATTERN SELECT displays 'Ptn'");
    sp.onButtonDown(ui::PAD_1); sp.onButtonUp(ui::PAD_1);
    float ptnPeak = 0.f;
    for (int b = 0; b < 20; ++b) {
        sp.processAudioBlock(nullptr, out.data(), 512, 0);
        for (float s : out) ptnPeak = std::max(ptnPeak, std::fabs(s));
    }
    check(ptnPeak > 0.1f, "Factory Demo Pattern A1 plays groove");
    sp.onButtonDown(ui::BTN_CANCEL); sp.onButtonUp(ui::BTN_CANCEL);

    // Verify Auto-Sampling (CANCEL + REC -> set threshold -> sample live sine into Bank B Pad 1 in Lo-Fi 11.025 kHz!)
    sp.onButtonDown(ui::BTN_CANCEL);
    sp.onButtonDown(ui::BTN_REC);
    sp.onButtonUp(ui::BTN_REC);
    sp.onButtonUp(ui::BTN_CANCEL);
    sp.onKnobChanged(ui::KNOB_CTRL3, 0.25f); // Threshold -2-
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC);

    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC);
    sp.onButtonDown(ui::BTN_BANK_B); sp.onButtonUp(ui::BTN_BANK_B);
    sp.onButtonDown(ui::PAD_1); sp.onButtonUp(ui::PAD_1); // Target Bank B Pad 1
    // Cycle grade twice: Standard -> Long -> Lo-Fi!
    sp.onButtonDown(ui::BTN_LONG_LOFI); sp.onButtonUp(ui::BTN_LONG_LOFI);
    sp.onButtonDown(ui::BTN_LONG_LOFI); sp.onButtonUp(ui::BTN_LONG_LOFI);
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC); // Armed waiting auto-trigger ("rdY")
    check(sp.mode() == MachineMode::SampleWaitingAutoTrigger, "Auto-Sampling enters 'rdY' waiting state");

    // Feed loud 440Hz sine wave to trigger Auto-Sampling!
    for (int i = 0; i < 512; ++i) {
        float s = 0.6f * std::sin(2.0f * 3.14159265f * 440.0f * i / kSampleRate);
        dummyIn[i * 2] = s; dummyIn[i * 2 + 1] = s;
    }
    for (int b = 0; b < 30; ++b) sp.processAudioBlock(dummyIn.data(), out.data(), 512, 2);
    check(sp.mode() == MachineMode::SamplingActive, "Auto-Sampling triggers automatically on audio input");
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC); // Finish sampling
    check(sp.sampleSlot(8).hasData && sp.sampleSlot(8).grade == SamplingGrade::LoFi && sp.sampleSlot(8).sampleRate == 11025,
          "Sampled Bank B Pad 1 stored at authentic Lo-Fi 11.025 kHz grade");

    // Verify Digital Resampling (Pad A1 through Vinyl Sim -> Bank B Pad 2)
    sp.onButtonDown(ui::BTN_RESAMPLE); sp.onButtonUp(ui::BTN_RESAMPLE);
    sp.onButtonDown(ui::BTN_VINYL_SIM); sp.onButtonUp(ui::BTN_VINYL_SIM);
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC);
    sp.onButtonDown(ui::BTN_BANK_B); sp.onButtonUp(ui::BTN_BANK_B);
    sp.onButtonDown(ui::PAD_2); sp.onButtonUp(ui::PAD_2);
    sp.onButtonDown(ui::BTN_BANK_A); sp.onButtonUp(ui::BTN_BANK_A);
    sp.onButtonDown(ui::PAD_1); sp.onButtonUp(ui::PAD_1); // Triggers source A1 & starts resampling!
    check(sp.mode() == MachineMode::ResamplingActive, "Resampling starts when source pad is pressed");
    for (int b = 0; b < 25; ++b) sp.processAudioBlock(nullptr, out.data(), 512, 0);
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC);
    check(sp.sampleSlot(9).hasData && sp.sampleSlot(9).totalFrames() > 1000,
          "Resampled Bank B Pad 2 captured Pad A1 through Vinyl Sim");

    // Verify WAV export & re-import round-trip
    fs::path tmpDir = fs::temp_directory_path();
    std::string tmpWav = (tmpDir / "mr303_test_roundtrip.wav").string();
    check(sp.exportPadToWav(0, 0, tmpWav, false), "Export Pad A1 to 16-bit WAV");
    check(sp.loadAudioToPad(2, 0, tmpWav), "Import WAV into SmartMedia Card Bank C Pad 1");
    check(sp.sampleSlot(16).hasData, "Card Bank C Pad 1 has loaded audio data");
    fs::remove(tmpWav);

    // Verify SmartMedia Backup Save (CANCEL+BANK C -> Pad 1 -> REC) & Load (CANCEL+BANK A -> Pad 1 -> REC)
    sp.onButtonDown(ui::BTN_CANCEL); sp.onButtonDown(ui::BTN_BANK_C);
    sp.onButtonUp(ui::BTN_BANK_C); sp.onButtonUp(ui::BTN_CANCEL);
    sp.onButtonDown(ui::PAD_1); sp.onButtonUp(ui::PAD_1);
    sp.onButtonDown(ui::BTN_REC); sp.onButtonUp(ui::BTN_REC);
    for (int b = 0; b < 60; ++b) sp.processAudioBlock(nullptr, out.data(), 512, 0);
    check(sp.mode() == MachineMode::Normal, "SmartMedia Sample Save (S.SV) completes cleanly");

    // Verify MIDI Note On (Note 36 = Pad A1 on Ch 1) + Velocity
    sp.onMidiShortMessage(0x90, 36, 100);
    sp.processAudioBlock(nullptr, out.data(), 512, 0);
    float midiPeak = 0.f;
    for (float s : out) midiPeak = std::max(midiPeak, std::fabs(s));
    check(midiPeak > 0.05f, "MIDI Note 36 (C2) triggers Pad A1");

    // 4. Verify C++ SP303Renderer renders exact Blender-composited frames!
    ui::SP303Renderer renderer;
    check(renderer.loadFromFiles("assets"), "SP303Renderer loads Blender PNG assets");

    // Configure exact Screenshot_(391).png state: Bank A, MFX lit, LOOP lit, Pad 1 playing, BPM 120!
    SP303Machine uiSp;
    uiSp.powerOn(true);
    uiSp.onKnobChanged(ui::KNOB_VOLUME, 0.5f);
    uiSp.onKnobChanged(ui::KNOB_CTRL1, 0.5f);
    uiSp.onKnobChanged(ui::KNOB_CTRL2, 0.5f);
    uiSp.onKnobChanged(ui::KNOB_CTRL3, 0.5f);
    uiSp.onButtonDown(ui::BTN_MFX); uiSp.onButtonUp(ui::BTN_MFX);
    uiSp.onButtonDown(ui::PAD_1); uiSp.onButtonUp(ui::PAD_1);
    uiSp.onButtonDown(ui::BTN_LOOP); uiSp.onButtonUp(ui::BTN_LOOP);
    // Advance past temp MFX number display so BPM is shown
    for (int b = 0; b < 110; ++b) uiSp.processAudioBlock(nullptr, out.data(), 512, 0);
    uiSp.onButtonDown(ui::PAD_1); uiSp.onButtonUp(ui::PAD_1); // Ensure Pad 1 is lit & playing

    std::array<bool, ui::kControlCount> nonePressed{};
    renderer.renderFrame(uiSp.getUiSnapshot(), nonePressed);
    check(renderer.saveFramePng((tmpDir / "mr303_cpp_rendered_ui.png").string()), "C++ SP303Renderer exports live UI PNG");

    // Also render Boot "303" screen!
    uiSp.powerOff();
    uiSp.powerOn(false);
    renderer.renderFrame(uiSp.getUiSnapshot(), nonePressed);
    check(renderer.saveFramePng((tmpDir / "mr303_cpp_boot_303.png").string()), "C++ SP303Renderer exports boot '303' PNG");

    // 5. Verify Universal MIDI Mapper (Akai MPD/MPC/MPK preset + Interactive MIDI Learn)
    {
        MidiMapper mapper;
        mapper.setPreset(MidiControllerPreset::AkaiMpdMpcMpk);
        uiSp.powerOn(true);
        // Akai MPK/MPD Q-Link CC 70 -> CTRL 1
        mapper.handleMidiMessage(0xB0, 70, 100, uiSp);
        check(std::fabs(uiSp.getUiSnapshot().knobValues[ui::KNOB_CTRL1] - (100.f / 127.f)) < 0.02f,
              "Akai MPD/MPC/MPK Q-Link CC 70 controls CTRL 1");
        // Interactive MIDI Learn on CTRL 2 with arbitrary CC 99 on Ch 5
        mapper.beginLearnKnob(ui::KNOB_CTRL2);
        bool learned = mapper.handleMidiMessage(0xB4, 99, 64, uiSp);
        check(learned && !mapper.isLearning(), "Interactive MIDI Learn binds custom CC 99 to CTRL 2");
        mapper.handleMidiMessage(0xB4, 99, 127, uiSp);
        check(uiSp.getUiSnapshot().knobValues[ui::KNOB_CTRL2] > 0.98f, "Learned MIDI CC 99 drives CTRL 2");
    }

    // 6. Verify PC Loopback StereoRingBuffer & Master WavStreamRecorder
    {
        StereoRingBuffer ring(1024);
        std::vector<float> testFrames(256 * 2, 0.25f), readFrames(256 * 2, 0.f);
        ring.push(testFrames.data(), 256);
        ring.pop(readFrames.data(), 256);
        check(std::fabs(readFrames[0] - 0.25f) < 1e-5f && std::fabs(readFrames[511] - 0.25f) < 1e-5f,
              "WASAPI PC Loopback StereoRingBuffer transfers audio accurately");

        WavStreamRecorder rec;
        std::string recPath = (tmpDir / "mr303_master_rec_test.wav").string();
        check(rec.start(recPath, 44100), "Master WavStreamRecorder starts");
        rec.writeFrames(testFrames.data(), 256);
        rec.stop();
        check(fs::exists(recPath) && fs::file_size(recPath) == 44 + 256 * 4,
              "Master WavStreamRecorder writes valid 16-bit stereo WAV");
        fs::remove(recPath);
    }

    // 7. Verify Live START/END/LEVEL (CTRL 1 = Start Point, CTRL 2 = End Point) & MARK
    {
        auto rmsOf = [](const std::vector<float>& v) {
            double s = 0.0;
            for (float x : v) s += static_cast<double>(x) * static_cast<double>(x);
            return std::sqrt(s / std::max<size_t>(1, v.size()));
        };

        SP303Machine se;
        se.powerOn(true);
        // Sample 1.0s audio onto Bank B Pad 3 (global idx 10): first 0.5s silence, last 0.5s loud 440 Hz tone
        std::vector<float> testWav(44100 * 2, 0.0f);
        for (int i = 22050; i < 44100; ++i) {
            float v = 0.6f * std::sin(2.0f * 3.14159265f * 440.0f * i / 44100.0f);
            testWav[i * 2] = v;
            testWav[i * 2 + 1] = v;
        }
        std::string seWavPath = (tmpDir / "mr303_start_end_test.wav").string();
        WavStreamRecorder wr;
        wr.start(seWavPath, 44100);
        wr.writeFrames(testWav.data(), 44100);
        wr.stop();

        check(se.loadAudioToPad(1, 2, seWavPath), "Loaded 1.0s test WAV onto Bank B Pad 3");
        se.onButtonDown(ui::BTN_BANK_B); se.onButtonUp(ui::BTN_BANK_B);
        se.onButtonDown(ui::PAD_3); se.onButtonUp(ui::PAD_3);

        // Before trimming, first 1024 samples are silent!
        std::vector<float> buf(1024 * 2, 0.f);
        se.processAudioBlock(nullptr, buf.data(), 1024, 0);
        check(rmsOf(buf) < 1e-4, "Untrimmed sample starts with silence");

        // Press START/END/LEVEL and turn CTRL 1 (Start Point) to 0.65 (past the 0.5s silence) LIVE!
        se.onButtonDown(ui::BTN_START_END); se.onButtonUp(ui::BTN_START_END);
        se.onKnobChanged(ui::KNOB_CTRL1, 0.65f);
        check(se.sampleSlot(10).markActive && se.sampleSlot(10).startFrame > 22050,
              "START/END/LEVEL CTRL 1 updates startFrame & markActive immediately");
        // Trigger pad WHILE still in START/END/LEVEL — MUST hear loud tone immediately!
        se.onButtonDown(ui::PAD_3); se.onButtonUp(ui::PAD_3);
        se.processAudioBlock(nullptr, buf.data(), 1024, 0);
        check(rmsOf(buf) > 0.1, "START/END/LEVEL CTRL 1 moves Start Point LIVE during audition");

        // Turn CTRL 2 (End Point) to 0.5 -> shortens endFrame LIVE!
        se.onKnobChanged(ui::KNOB_CTRL2, 0.50f);
        check(se.sampleSlot(10).endFrame < 40000 && se.sampleSlot(10).endFrame > se.sampleSlot(10).startFrame,
              "START/END/LEVEL CTRL 2 moves End Point LIVE");
        se.onButtonDown(ui::BTN_START_END); se.onButtonUp(ui::BTN_START_END); // Commit

        // Verify trimmed WAV export reflects shortened Start..End duration
        std::string trimOut = (tmpDir / "mr303_start_end_trim.wav").string();
        check(se.exportPadToWav(1, 2, trimOut, true), "Exported trimmed Start/End WAV");
        auto origSz = fs::file_size(seWavPath);
        auto trimSz = fs::file_size(trimOut);
        check(trimSz > 44 && trimSz < origSz / 2, "Trimmed Start/End WAV is significantly shorter than original");

        // Verify live MARK: clear old mark, play pad, mark Start at ~0.55s, mark End at ~0.75s
        se.onButtonDown(ui::BTN_MARK); se.onButtonUp(ui::BTN_MARK); // clears old mark
        check(!se.sampleSlot(10).markActive, "MARK clears previous mark cleanly");
        se.onButtonDown(ui::PAD_3); se.onButtonUp(ui::PAD_3);
        for (int b = 0; b < 48; ++b) se.processAudioBlock(nullptr, out.data(), 512, 0); // ~0.55s
        se.onButtonDown(ui::BTN_MARK); se.onButtonUp(ui::BTN_MARK); // Start Point
        for (int b = 0; b < 18; ++b) se.processAudioBlock(nullptr, out.data(), 512, 0); // ~0.21s later
        se.onButtonDown(ui::BTN_MARK); se.onButtonUp(ui::BTN_MARK); // End Point
        check(se.sampleSlot(10).markActive && se.sampleSlot(10).startFrame > 22050 && se.sampleSlot(10).endFrame < 40000,
              "Live MARK captures both Start Point and End Point accurately");

        // Verify retriggering after live MARK plays loud tone right away (from ~0.55s)
        se.onButtonDown(ui::PAD_3); se.onButtonUp(ui::PAD_3);
        se.processAudioBlock(nullptr, buf.data(), 1024, 0);
        check(rmsOf(buf) > 0.1, "Live MARK playback starts directly from marked Start Point");

        fs::remove(seWavPath);
        fs::remove(trimOut);
    }

    // 8. Verify 256-Step Song Arranger (Play/Stop, Step Delete, Offline WAV & 320 kbps MP3 Export + Decode!)
    {
        SP303Machine songSp;
        songSp.powerOn(true);
        songSp.resetFactoryData();
        // Place P1 (Factory Demo Pattern A1) on step 0, step 1, and step 2; then delete step 1
        songSp.setSongStep(0, 0);
        songSp.setSongStep(1, 0);
        songSp.setSongStep(2, 0);
        songSp.setSongStep(1, -1); // Right-click delete simulation
        auto snap = songSp.getSongSnapshot();
        check(snap.filledSteps == 2 && snap.steps[0] == 0 && snap.steps[1] == -1 && snap.steps[2] == 0,
              "Song Arranger stores 256 steps and deletes step cleanly");

        // Toggle PLAY/STOP live playback & verify step advances past step 0 -> step 2!
        songSp.setSongLoop(false);
        songSp.toggleSongPlayStop();
        check(songSp.getSongSnapshot().playing && songSp.getSongSnapshot().currentStep == 0,
              "Song Arranger PLAY starts at first filled step");

        // Factory Pattern A1 is 2 bars @ 92 BPM (~5.22s); run ~6.0s of audio to cross into step 2!
        double energy = 0.0;
        bool reachedStep2 = false;
        for (int b = 0; b < 540; ++b) {
            songSp.processAudioBlock(nullptr, out.data(), 512, 0);
            for (float s : out) energy += std::fabs(s);
            if (songSp.getSongSnapshot().currentStep == 2) reachedStep2 = true;
        }
        check(energy > 50.0, "Song Arranger live playback produces punchy audio");
        check(reachedStep2, "Song Arranger seamlessly advances from step 0 -> step 2 skipping deleted step 1");

        songSp.toggleSongPlayStop();
        check(!songSp.getSongSnapshot().playing, "Song Arranger STOP stops playback cleanly");

        // Export 256-step song to WAV
        std::string songWav = (tmpDir / "mr303_song_test.wav").string();
        std::string err;
        check(songSp.exportSongToWav(songWav, err), "Song Arranger exports full WAV offline");
        check(fs::exists(songWav) && fs::file_size(songWav) > 44100 * 4 * 4,
              "Exported Song WAV has expected stereo duration");

        // Export 256-step song to 320 kbps MP3 & decode back via miniaudio MP3 decoder!
        std::string songMp3 = (tmpDir / "mr303_song_test.mp3").string();
        check(songSp.exportSongToMp3(songMp3, 320, err), "Song Arranger exports full 320 kbps MP3 offline");
        check(fs::exists(songMp3) && fs::file_size(songMp3) > 50000, "Exported Song MP3 is non-empty");
        SampleSlot decodedMp3;
        check(loadAudioFileToSlot(songMp3, decodedMp3, SamplingGrade::Standard, false) && decodedMp3.totalFrames() > 44100 * 5,
              "Exported MP3 decodes cleanly as valid MPEG-1 Layer III audio");

        fs::remove(songWav);
        fs::remove(songMp3);
    }

    // 9. Host Sample Rate Sync & Tempo Accuracy (48 kHz vs 44.1 kHz!)
    {
        SP303Machine sp48;
        sp48.powerOn(true);
        sp48.resetFactoryData();
        sp48.setHostSampleRate(48000.0);
        check(std::fabs(sp48.hostSampleRate() - 48000.0) < 0.1, "SP303Machine accepts 48 kHz host sample rate");

        // Trigger Factory Demo Pattern A1 (2 bars @ 92 BPM = 5.21739s) inside Song Arranger step 0 -> step 1
        sp48.setSongStep(0, 0);
        sp48.setSongStep(1, 0);
        sp48.startSongPlay(0);

        // At 48 kHz, 5.15s = 247,200 frames -> must STILL be on step 0 (not prematurely jumped at 44.1k timing!)
        std::vector<float> buf48(480 * 2, 0.f);
        for (int b = 0; b < 515; ++b) sp48.processAudioBlock(nullptr, buf48.data(), 480, 0);
        check(sp48.getSongSnapshot().currentStep == 0, "48 kHz sequencer stays on step 0 at 5.15s (no +8.8% tempo drift)");
        // Advance another 0.15s (to 5.30s > 5.217s) -> must now be on step 1!
        for (int b = 0; b < 15; ++b) sp48.processAudioBlock(nullptr, buf48.data(), 480, 0);
        check(sp48.getSongSnapshot().currentStep == 1, "48 kHz sequencer advances to step 1 accurately at 5.22s");
    }

    // 10. Precision MARK Zero-Crossing Snap, Tight 30ms Chop & Visual Waveform API
    {
        SP303Machine mSp;
        mSp.powerOn(true);
        // Generate clean 220 Hz sine wave on Bank B Pad 4 (zero crossings every ~100 frames at 44.1 kHz)
        std::string sineWav = (tmpDir / "mr303_zc_test.wav").string();
        {
            SampleSlot s;
            s.hasData = true;
            s.isStereo = false;
            s.sampleRate = 44100;
            s.left.resize(44100);
            for (int i = 0; i < 44100; ++i) s.left[i] = 0.8f * std::sin(2.0f * 3.14159265f * 220.0f * i / 44100.0f);
            s.startFrame = 0; s.endFrame = 44100;
            exportSlotToWav(sineWav, s, false);
        }
        check(mSp.loadAudioToPad(1, 3, sineWav), "Loaded 220 Hz sine test WAV to Bank B Pad 4");
        // Apply tight 30ms chop (1323 frames) with zero-crossing snap!
        check(mSp.setPadStartEnd(1, 3, 10025, 11348, true), "setPadStartEnd accepts tight 30ms chop");
        auto snap = mSp.getPadWaveformSnapshot(1, 3);
        check(snap.hasData && snap.markActive, "Pad waveform snapshot reflects active MARK");
        check(std::fabs(snap.left[snap.startFrame]) < 0.08f, "Zero-crossing snap lands START right on zero crossing");
        check(std::fabs(snap.left[snap.endFrame]) < 0.08f, "Zero-crossing snap lands END right on zero crossing");

        // 11. Sample Browser Preview Decoder & Built-in Audition Mixer
        std::vector<float> pL, pR;
        int pSr = 0, pCh = 0;
        check(decodeAudioFileForPreview(sineWav, pL, pR, pSr, pCh, 10.0) && pL.size() == 44100,
              "decodeAudioFileForPreview decodes WAV cleanly for waveform & audition");
        mSp.startAudition(pL, pR, pSr, false, 0, -1);
        check(mSp.getAuditionState().playing, "Built-in audition player enters playing state");
        std::vector<float> audOut(1024 * 2, 0.f);
        mSp.processAudioBlock(nullptr, audOut.data(), 1024, 0);
        double audRms = 0.0;
        for (float v : audOut) audRms += v * v;
        audRms = std::sqrt(audRms / audOut.size());
        check(audRms > 0.15, "Built-in audition player mixes clean preview audio through master callback");
        mSp.stopAudition();
        check(!mSp.getAuditionState().playing, "stopAudition halts preview cleanly");
        fs::remove(sineWav);
    }

    // 12. Portable .mr303 Project Save / Save As / Open Round-Trip (Samples, MARK, Patterns, 256 Song Steps, FX & BPM)
    {
        SP303Machine srcProj;
        srcProj.powerOn(true);
        srcProj.resetFactoryData();
        // Set a custom MARK start/end on Bank A Pad 1, arrange song steps, activate Vinyl Sim FX, adjust knob & BPM
        check(srcProj.setPadStartEnd(0, 0, 200, 1800, false), "Set custom MARK range before saving .mr303 project");
        srcProj.setSongStep(0, 0);
        srcProj.setSongStep(3, 0);
        srcProj.setSongLoop(false);
        srcProj.onButtonDown(ui::BTN_VINYL_SIM); srcProj.onButtonUp(ui::BTN_VINYL_SIM);
        srcProj.onKnobChanged(ui::KNOB_CTRL1, 0.77f);

        fs::path projFsPath = tmpDir / std::u8string(u8"moj_projekt_\u0107\u010D\u017E\u0161\u0111.mr303");
        auto projU8 = projFsPath.u8string();
        std::string projFile(reinterpret_cast<const char*>(projU8.data()), projU8.size());
        check(srcProj.saveProjectToFile(projFile), "saveProjectToFile writes portable .mr303 project with UTF-8 filename");
        check(fs::exists(projFsPath) && fs::file_size(projFsPath) > 1000, "Saved .mr303 project file exists and is non-empty");

        SP303Machine dstProj;
        dstProj.powerOn(true);
        check(!dstProj.sampleSlot(0).hasData, "Fresh machine launches empty before opening project");
        check(dstProj.loadProjectFromFile(projFile), "loadProjectFromFile loads portable .mr303 project cleanly");
        check(dstProj.sampleSlot(0).hasData && dstProj.sampleSlot(0).markActive &&
              dstProj.sampleSlot(0).startFrame == 200 && dstProj.sampleSlot(0).endFrame == 1800,
              "Opened .mr303 project preserves samples and exact MARK Start/End points");
        auto sSnap = dstProj.getSongSnapshot();
        check(sSnap.filledSteps == 2 && sSnap.steps[0] == 0 && sSnap.steps[3] == 0 && !sSnap.loop,
              "Opened .mr303 project preserves 256-step Song Arranger & loop setting");
        auto uiSnap = dstProj.getUiSnapshot();
        check(uiSnap.activeEffect == EffectType::VinylSim && std::fabs(uiSnap.knobValues[ui::KNOB_CTRL1] - 0.77f) < 0.01f,
              "Opened .mr303 project preserves active FX and knob values");
        fs::remove(projFsPath);
    }

    // 13. Automatic Sample Archiving into Dedicated User Samples Folder (Documents\Mr. Recko MR303\Samples)
    {
        fs::path mockDocs = tmpDir / "mr303_mock_docs";
        fs::path mockSamplesDir = mockDocs / "Samples";
        fs::path mockSrcDir = tmpDir / "mr303_mock_src";
        fs::remove_all(mockDocs);
        fs::remove_all(mockSrcDir);
        fs::create_directories(mockSrcDir);

        auto toUtf8Str = [](const fs::path& p) {
            auto u8 = p.u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        };

        // Create a sample WAV outside the Samples folder with Croatian Unicode characters
        fs::path extSample = mockSrcDir / std::u8string(u8"bubanj_\u010D\u0107.wav");
        {
            SampleSlot s;
            s.hasData = true;
            s.isStereo = false;
            s.sampleRate = 44100;
            s.left.assign(4410, 0.25f);
            s.startFrame = 0; s.endFrame = 4410;
            exportSlotToWav(toUtf8Str(extSample), s, false);
        }

        SP303Machine archSp;
        archSp.powerOn(true);
        archSp.setUserSamplesDir(toUtf8Str(mockSamplesDir));
        check(archSp.loadAudioToPad(0, 0, toUtf8Str(extSample)), "Loaded external sample to Pad A1");

        fs::path copiedSample = mockSamplesDir / std::u8string(u8"bubanj_\u010D\u0107.wav");
        check(fs::exists(copiedSample) && fs::file_size(copiedSample) == fs::file_size(extSample),
              "loadAudioToPad automatically copies used sample into Documents\\Mr. Recko MR303\\Samples");

        // Loading the exact same sample again must NOT create a duplicate _2 copy
        check(archSp.loadAudioToPad(0, 1, toUtf8Str(extSample)), "Loaded same sample to Pad A2");
        fs::path dupSample = mockSamplesDir / std::u8string(u8"bubanj_\u010D\u0107_2.wav");
        check(!fs::exists(dupSample), "Identical sample is deduplicated without creating redundant _2 copy");

        // Save a project containing a newly created pad (unarchived) -> auto-exports WAV to Samples!
        archSp.resetFactoryData();
        fs::path mockProj = mockDocs / "Projects" / "TestBeat.mr303";
        check(archSp.saveProjectToFile(toUtf8Str(mockProj)), "Saved project into mock Documents\\Mr. Recko MR303\\Projects");
        check(fs::exists(mockSamplesDir / "TestBeat_Pad_A1.wav"),
              "saveProjectToFile archives unarchived internal/recorded pads into Samples folder");

        fs::remove_all(mockDocs);
        fs::remove_all(mockSrcDir);
    }

    // 14. Unsaved Project Prompt State Tracking (hasUnsavedProjectChanges)
    {
        SP303Machine dirtySp;
        dirtySp.powerOn(true);
        check(!dirtySp.hasUnsavedProjectChanges(), "Fresh empty machine reports no unsaved changes on exit");
        dirtySp.resetFactoryData();
        check(dirtySp.hasUnsavedProjectChanges(), "Loaded pads/patterns without Save Project As report unsaved changes");

        fs::path tmpProj = tmpDir / "dirty_check.mr303";
        auto u8 = tmpProj.u8string();
        std::string tmpProjUtf8(reinterpret_cast<const char*>(u8.data()), u8.size());
        check(dirtySp.saveProjectToFile(tmpProjUtf8), "Save project clears unsaved flag");
        check(!dirtySp.hasUnsavedProjectChanges(), "Saved project reports clean (no prompt on exit)");

        dirtySp.setSongStep(0, 0);
        check(dirtySp.hasUnsavedProjectChanges(), "Editing Song Arranger after Save marks project dirty again");

        check(dirtySp.loadProjectFromFile(tmpProjUtf8), "Reloading saved project marks state clean");
        check(!dirtySp.hasUnsavedProjectChanges(), "Freshly opened project reports clean until edited");

        dirtySp.clearAllData();
        check(!dirtySp.hasUnsavedProjectChanges(), "Cleared empty project reports no unsaved changes");
        fs::remove(tmpProj);
    }

    std::cout << "\nALL RECKO MR. MR303 DSP, SYNC, TEMPO, MARK, AUDITION, SONG ARRANGER, PROJECTS, AUTO-SAMPLES & EXIT-PROMPT TESTS PASSED!\n";
    return 0;
}
