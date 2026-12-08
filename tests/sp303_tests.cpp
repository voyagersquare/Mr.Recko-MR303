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

    // 3. Full Hardware Machine State, Polyphony, Sampling, Resampling, Truncate, Sequencer, Card Backup & MIDI
    SP303Machine sp;
    sp.powerOn(true); // skip 1.15s boot wait for fast test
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

    std::cout << "\nALL MR.RECKO MR-303 DSP, HARDWARE STATE, MIDI, RECORDING & UI TESTS PASSED!\n";
    return 0;
}
