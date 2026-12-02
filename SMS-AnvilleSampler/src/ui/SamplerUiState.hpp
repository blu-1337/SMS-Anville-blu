#pragma once

#include "Audio/WaveformSummary.hpp"
#include "Configuration.hpp"
#include "DSP/SampleMixerSettings.hpp"
#include "DSP/SamplePlaybackSettings.hpp"
#include "EditorAuditionMode.hpp"
#include "../plugin/Parameters.hpp"

#include <array>

namespace midichopper::ui
{

/** Host-reported and optimistic sampler state; interaction state lives elsewhere. */
struct SamplerUiState {
    bool armed = false;
    float captureMode = 0.0f;
    float fixedLength = plugin::parameterRanges::fixedLengthSeconds.defaultValue;
    float playbackMode = 0.0f;
    float monitor = plugin::parameterRanges::inputMonitor.defaultValue;
    int startPad = 0;
    float preRoll = 0.0f;
    int baseNote = static_cast<int>(plugin::parameterRanges::baseMidiNote.defaultValue);
    int midiBankMode = static_cast<int>(kDefaultMidiBankMode);

    float gain = 0.0f;
    float monitorGain = 0.0f;
    float globalPan = 0.0f;
    float globalTune = 0.0f;
    float globalLowpass = 0.0f;
    float globalHighpass = 0.0f;
    float globalFilterSlope = 0.0f;
    float globalDirty = 0.0f;
    bool globalReverse = false;
    bool globalGsp = false; // durable global GSP flag (state key global_gsp)
    float globalEntropy = 0.25f; // durable global ENTROPY 0..1 (state key global_entropy)
    sms::dsp::VintageChain globalVintage{}; // durable (state key global_vintage)
    int vintagePopup = -1; // -1 closed, 0-63 pad, 64 global
    int vintageModule = 0; // module whose controls the popup shows (0 PRE, 1 GSP1200, 2 GS950); UI only
    int maxVoices = static_cast<int>(plugin::parameterRanges::maxVoices.defaultValue);

    int bank = 0;
    int layout = 0;
    int selectedPad = -1;
    int undoDepth = 0;
    int redoDepth = 0;
    int lastPlayedPad = -1;
    int currentPad = -1;
    bool editorMode = false;
    bool mainSampleMode = false; // Below the chop and Sample Editor views.
    EditorAuditionMode editorAuditionMode = EditorAuditionMode::Play;
    bool anyPlaybackActive = false;

    bool hasWaveform = false;
    sms::dsp::SamplePlaybackSettings editorSettings{};
    int editorSettingsPad = -1;
    sms::dsp::SampleMixerSettings mixerSettings{};
    int mixerSettingsPad = -1;
    sms::audio::WaveformSummary waveform{};

    std::array<float, 2> inputLevels{};
    std::array<float, 2> outputLevels{};
    std::array<char, kPadsPerBank> padState{};
    std::array<char, kPadsPerBank> padStatus{};
    std::array<int, kPadCount> padColors{};
    std::array<bool, kPadCount> padFavorites{}; // protected from auto-chop and overwrite
    std::array<bool, kPadCount> padGsp{};       // pad GSP flags as last reported (GS1 / MX)
    char status[160]{};
};

} // namespace midichopper::ui
