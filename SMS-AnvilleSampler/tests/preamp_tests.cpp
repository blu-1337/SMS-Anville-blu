#include "DSP/Preamp.hpp"
#include "DSP/VintageProcessor.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <vector>

// Monitor preamp (Docs/AI/PREAMP.md): CLEAN is exact, every type stays bounded and finite,
// levels stay close across types, the PRE type is an engine setting on the monitored input.
namespace {
using sms::dsp::Preamp;
using sms::dsp::PreampType;

void check(const bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

constexpr double kRate = 48000.0;

std::vector<float> render(const PreampType type, const float amplitude, const float gainDb,
                          const double hz = 220.0, const unsigned frames = 48000U)
{
    Preamp preamp;
    preamp.prepare(kRate);
    const float gain = std::pow(10.0f, gainDb / 20.0f);
    preamp.configure(type, gain);
    std::vector<float> out(frames);
    for (unsigned i = 0U; i < frames; ++i) {
        const auto x = static_cast<float>(amplitude * std::sin(
            2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate));
        float l = 0.0f, r = 0.0f;
        preamp.process(x, -x, l, r);
        check(std::isfinite(r), "the right channel is finite too");
        out[i] = l;
    }
    return out;
}

double rmsDb(const std::vector<float>& x)
{
    double sum = 0.0;
    for (std::size_t i = 4800U; i < x.size(); ++i)
        sum += static_cast<double>(x[i]) * x[i];
    return 10.0 * std::log10(sum / static_cast<double>(x.size() - 4800U) + 1.0e-20);
}

void cleanIsExact()
{
    Preamp preamp;
    preamp.prepare(kRate);
    preamp.configure(PreampType::clean, 0.37f);
    check(!preamp.active(), "CLEAN is inactive");
    check(!sms::dsp::kPreampLabels[0][0] || std::string(sms::dsp::kPreampLabels[0]) == "CLEAN",
          "the first entry is CLEAN");
    sms::dsp::PreampChannel channel;
    for (const float x : {0.0f, 0.3f, -1.7f, 5.0f})
        check(std::bit_cast<std::uint32_t>(channel.process(PreampType::clean, x, 1.0f, 0.0f, 1.0f)) ==
                  std::bit_cast<std::uint32_t>(x),
              "the CLEAN channel returns its input bit for bit");
    check(sms::dsp::preampTypeFromValue(-3.0f) == PreampType::clean &&
              sms::dsp::preampTypeFromValue(99.0f) == PreampType::clean &&
              sms::dsp::preampTypeFromValue(13.0f) == PreampType::clean && // retired RECT / HALF &&
              sms::dsp::preampTypeFromValue(std::nanf("")) == PreampType::clean &&
              sms::dsp::preampTypeFromValue(4.2f) == PreampType::tape,
          "a stored type is clamped and rounded");
}

void boundedAndFinite()
{
    for (int type = 1; type < sms::dsp::kPreampTypeCount; ++type) {
        for (const float amplitude : {0.001f, 0.25f, 1.0f, 4.0f, 100.0f}) {
            for (const float gainDb : {-24.0f, 0.0f, 12.0f}) {
                const auto out = render(static_cast<PreampType>(type), amplitude, gainDb);
                float peak = 0.0f;
                for (const float v : out) {
                    check(std::isfinite(v), "preamp output is finite");
                    peak = std::max(peak, std::abs(v));
                }
                check(peak < 2.2f, "preamp output stays bounded even for a huge input");
            }
        }
        // Silence decays to exact zero: no denormals linger in the states.
        Preamp preamp;
        preamp.prepare(kRate);
        preamp.configure(static_cast<PreampType>(type), 4.0f);
        float l = 0.0f, r = 0.0f;
        for (unsigned i = 0U; i < 200U; ++i)
            preamp.process(i < 100U ? 0.9f : 0.0f, 0.9f, l, r);
        for (unsigned i = 0U; i < 400000U; ++i)
            preamp.process(0.0f, 0.0f, l, r);
        // TAPE keeps Airwindows ToTape9's head-bump integrator, which settles ~1/sqrt(t): about -200 dB
        // after 8 s, a normal float and no denormal. Every other type is exactly zero.
        const float floor = type == static_cast<int>(PreampType::tape) ? 1.0e-9f : 0.0f;
        check(std::abs(l) <= floor && std::abs(r) <= floor,
              "a silent input flushes to zero (no denormals)");
    }
}

void levelsStayClose()
{
    // Unity small-signal gain; driven levels differ by only a few dB across types.
    for (int type = 1; type < sms::dsp::kPreampTypeCount; ++type) {
        // FUZZ is a compressive effect: its small-signal level is not unity by design.
        const bool rectifier = type == static_cast<int>(PreampType::fuzz);
        const auto quiet = render(static_cast<PreampType>(type), 0.01f, 0.0f);
        std::cout << "quiet " << sms::dsp::kPreampLabels[static_cast<std::size_t>(type)] << ": "
                  << rmsDb(quiet) - rmsDb(render(PreampType::clean, 0.01f, 0.0f)) << " dB\n";
        // Rectifiers are effects: their small-signal level is not unity by design.
        check(rectifier || std::abs(rmsDb(quiet) - rmsDb(render(PreampType::clean, 0.01f, 0.0f))) < 0.5,
              "a quiet signal keeps its level at 0 dB INPUT");
        for (const float amplitude : {0.25f, 0.5f}) {
            const auto tape = rmsDb(render(PreampType::tape, amplitude, 12.0f));
            const auto level = rmsDb(render(static_cast<PreampType>(type), amplitude, 12.0f));
            std::cout << "level " << sms::dsp::kPreampLabels[static_cast<std::size_t>(type)] << " amp " << amplitude
                      << ": " << level - tape << " dB vs TAPE\n";
            // FUZZ (Airwindows Mojo) folds the wave when pushed: it dips further by design.
            check(std::abs(level - tape) < (type == static_cast<int>(PreampType::fuzz) ? 6.0 : 4.0),
                  "driven levels stay within a few dB across types");
        }
    }
    // More drive is louder, never wildly so.
    for (int type = 1; type < sms::dsp::kPreampTypeCount; ++type) {
        const auto low = rmsDb(render(static_cast<PreampType>(type), 0.25f, 0.0f));
        const auto high = rmsDb(render(static_cast<PreampType>(type), 0.25f, 12.0f));
        std::cout << "drive " << sms::dsp::kPreampLabels[static_cast<std::size_t>(type)] << ": " << high - low << " dB\n";
        check(high > low && high - low < 12.5, "INPUT drives the stage without a level jump");
    }
}

void drivenSignalGainsHarmonics()
{
    // A driven 1 kHz tone grows odd (symmetric types) or even (biased types) partials.
    const auto magnitude = [](const std::vector<float>& x, const double hz) {
        double re = 0.0, im = 0.0;
        for (std::size_t i = 4800U; i < x.size(); ++i) {
            const double w = 2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate;
            re += x[i] * std::cos(w);
            im += x[i] * std::sin(w);
        }
        return std::hypot(re, im) / static_cast<double>(x.size() - 4800U);
    };
    const auto tape = render(PreampType::tape, 0.5f, 12.0f, 1000.0);
    check(magnitude(tape, 3000.0) > 0.01 && magnitude(tape, 2000.0) < 0.002,
          "TAPE adds odd harmonics");
    const auto tube = render(PreampType::tube, 0.5f, 12.0f, 1000.0);
    // Airwindows Tube2 is nearly symmetric: strong odd partials, a faint even one from its asymmetric stage.
    check(magnitude(tube, 3000.0) > 0.01 && magnitude(tube, 2000.0) > 0.0001, "TUBE adds harmonics");
    // VALVE sounds different from TUBE: another even/odd balance.
    const auto valve = render(PreampType::valve, 0.5f, 12.0f, 1000.0);
    const double tubeBalance = magnitude(tube, 3000.0) / magnitude(tube, 2000.0);
    const double valveBalance = magnitude(valve, 3000.0) / magnitude(valve, 2000.0);
    std::cout << "3rd/2nd: TUBE " << tubeBalance << ", VALVE " << valveBalance << '\n';
    check(magnitude(valve, 2000.0) > 0.01 && std::abs(tubeBalance - valveBalance) > 0.15 * tubeBalance,
          "VALVE has a clearly different harmonic balance from TUBE");
    const auto clip = render(PreampType::clip, 0.5f, 12.0f, 1000.0);
    check(magnitude(clip, 3000.0) > 0.01 && magnitude(clip, 2000.0) < 0.002, "CLIP adds odd harmonics only");
    float clipPeak = 0.0f;
    for (const float v : clip) clipPeak = std::max(clipPeak, std::abs(v));
    check(clipPeak > 0.95f && clipPeak < 1.02f, "CLIP has a hard ceiling at 1");
    const auto clean = render(PreampType::clean, 0.5f, 12.0f, 1000.0);
    check(magnitude(clean, 3000.0) < 1.0e-4, "CLEAN adds no harmonics");
}

// Airwindows ports (AirwindowsPre.hpp): the three console types differ, huge drive and every sample
// rate stay bounded and finite, and PRE accepts three times the drive of the other models.
void airwindowsPorts()
{
    const auto burst = [](const PreampType type, const double rate, const float gainDb) {
        Preamp preamp;
        preamp.prepare(rate);
        preamp.configure(type, std::pow(10.0f, gainDb / 20.0f));
        std::vector<float> out;
        for (unsigned i = 0U; i < 20000U; ++i) {
            // 6.5 kHz plus a 90 Hz bass: the consoles differ in highpass corner and slew limit
            const auto t = static_cast<double>(i) / rate;
            const auto x = static_cast<float>(0.4 * std::sin(2.0 * std::numbers::pi * 6500.0 * t) +
                                              0.3 * std::sin(2.0 * std::numbers::pi * 90.0 * t));
            float l = 0.0f, r = 0.0f;
            preamp.process(x, x, l, r);
            check(std::isfinite(l) && std::isfinite(r) && std::abs(l) < 4.0f, "port stays bounded and finite");
            out.push_back(l);
        }
        return out;
    };
    const auto neve = burst(PreampType::n73, 44100.0, 6.0f);
    const auto api = burst(PreampType::s4kb, 44100.0, 6.0f);
    const auto ssl = burst(PreampType::a2520, 44100.0, 6.0f);
    const auto distance = [](const std::vector<float>& a, const std::vector<float>& b) {
        double sum = 0.0;
        for (std::size_t i = 2000U; i < a.size(); ++i) sum += std::abs(a[i] - b[i]);
        return sum / static_cast<double>(a.size() - 2000U);
    };
    check(distance(neve, api) > 0.01 && distance(api, ssl) > 0.005 && distance(neve, ssl) > 0.02,
          "Neve, API and SSL console modes are audibly different");
    for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0})
        for (int type = 1; type < sms::dsp::kPreampTypeCount; ++type)
            for (const float gainDb : {0.0f, 24.0f, 72.0f})
                static_cast<void>(burst(static_cast<PreampType>(type), rate, gainDb));
    sms::dsp::VintageSettings pre;
    pre.model = 3.0f;
    pre.driveDb = 200.0f;
    check(sms::dsp::sanitize(pre).driveDb == 48.0f, "PRE drive reaches 48 dB (twice 24 dB)");
    pre.model = 1.0f;
    check(sms::dsp::sanitize(pre).driveDb == 24.0f, "the other models keep the 24 dB limit");
}

// 1.3.14: the consoles are faithful Channel9 modes with no invented EQ, so at low drive every one
// is flat within 1 dB from 50 Hz to 10 kHz (Channel9's own highpass takes 1.2-1.7 dB off 30 Hz).
void consoleCharacter()
{
    const auto level = [](const PreampType type, const double hz, const float gainDb, const float amplitude) {
        return rmsDb(render(type, amplitude, gainDb, hz));
    };
    for (const PreampType type : {PreampType::n73, PreampType::s4kb, PreampType::a2520}) {
        double worst = 0.0;
        std::cout << sms::dsp::kPreampLabels[static_cast<std::size_t>(type)] << " response vs 1 kHz (dB):";
        for (const double hz : {30.0, 40.0, 60.0, 100.0, 250.0, 500.0, 2000.0, 3500.0, 6000.0, 10000.0}) {
            const double d = level(type, hz, 0.0f, 0.05f) - level(type, 1000.0, 0.0f, 0.05f);
            std::cout << ' ' << hz << ':' << d;
            if (hz >= 50.0) worst = std::max(worst, std::abs(d));
            else check(d > -2.0 && d < 0.5, "below 50 Hz only Channel9's own gentle highpass acts (no boost, under 2 dB down at 30 Hz)");
        }
        std::cout << '\n';
        check(worst <= 1.0, "a console type is flat within 1 dB from 50 Hz to 10 kHz at low drive");
    }
    const auto magnitude = [](const std::vector<float>& x, const double hz) {
        double re = 0.0, im = 0.0;
        for (std::size_t i = 4800U; i < x.size(); ++i) {
            const double w = 2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate;
            re += x[i] * std::cos(w);
            im += x[i] * std::sin(w);
        }
        return std::hypot(re, im);
    };
    const auto ratio = [&](const PreampType type) {
        const auto out = render(type, 0.3f, 6.0f, 1000.0);
        return magnitude(out, 2000.0) / magnitude(out, 1000.0);
    };
    std::cout << "2nd/1st at 6 dB drive: S-4KB " << ratio(PreampType::s4kb) << " A-2520 " << ratio(PreampType::a2520) << '\n';
}

void cpuPerType()
{
    for (int type = 1; type < sms::dsp::kPreampTypeCount; ++type) {
        Preamp preamp;
        preamp.prepare(kRate);
        preamp.configure(static_cast<PreampType>(type), 3.0f);
        float l = 0.0f, r = 0.0f, sink = 0.0f;
        constexpr unsigned kFrames = 2000000U;
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0U; i < kFrames; ++i) {
            const float x = 0.6f * std::sin(0.05f * static_cast<float>(i & 1023U));
            preamp.process(x, x, l, r);
            sink += l;
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const double percent = 100.0 * seconds / (static_cast<double>(kFrames) / kRate);
        std::cout << "preamp " << sms::dsp::kPreampLabels[static_cast<std::size_t>(type)]
                  << ": " << percent << " % of one core at 48 kHz stereo (sink " << (sink != 0.0f) << ")\n";
        check(percent < 5.0, "a preamp type costs less than 5% of one core");
    }
}

void insideVintage()
{
    using sms::dsp::VintageModel;
    using sms::dsp::VintageProcessor;
    using sms::dsp::VintageSettings;
    const auto run = [](const VintageSettings& settings, const float amplitude) {
        VintageProcessor processor;
        processor.prepare(kRate);
        processor.setTarget(settings, true);
        std::vector<float> out;
        for (unsigned i = 0U; i < 20000U; ++i) {
            const auto x = static_cast<float>(amplitude * std::sin(0.03 * static_cast<double>(i)));
            float l = x, r = -x;
            processor.process(l, r);
            check(std::isfinite(l) && std::isfinite(r), "PRE inside VINTAGE stays finite");
            out.push_back(l);
        }
        return std::pair{out, processor.bypassed()};
    };
    VintageSettings pre;
    pre.model = 3.0f;
    pre.voicing = 0.0f; // PRE with CLEAN is an exact bypass
    const auto [bypassed, isBypassed] = run(pre, 0.5f);
    check(isBypassed, "PRE with CLEAN bypasses the vintage processor");
    for (unsigned i = 0U; i < bypassed.size(); ++i)
        check(bypassed[i] == static_cast<float>(0.5 * std::sin(0.03 * static_cast<double>(i))),
              "PRE with CLEAN leaves the signal bit for bit");
    pre.voicing = 5.0f; // TUBE
    pre.driveDb = 12.0f;
    const auto [driven, drivenBypassed] = run(pre, 0.5f);
    bool differs = false;
    float peak = 0.0f;
    for (unsigned i = 0U; i < driven.size(); ++i) {
        differs = differs || std::abs(driven[i] - static_cast<float>(0.5 * std::sin(0.03 * static_cast<double>(i)))) > 0.05f;
        peak = std::max(peak, std::abs(driven[i]));
    }
    check(!drivenBypassed && differs && peak < 2.0f, "PRE TUBE saturates inside the vintage chain, bounded");
    pre.mix = 0.0f;
    check(run(pre, 0.5f).second, "PRE with Mix 0 is an exact bypass");
    // Not PRE: the vintage models never touch the preamp. A drum model reached from PRE sounds
    // exactly like the same drum model reached from another model.
    VintageSettings drum;
    drum.model = 1.0f;
    drum.driveDb = 6.0f;
    const auto from = [&](const VintageSettings& before) {
        VintageProcessor processor;
        processor.prepare(kRate);
        processor.setTarget(before, true);
        processor.setTarget(drum, true);
        std::vector<float> out;
        for (unsigned i = 0U; i < 20000U; ++i) {
            const auto x = static_cast<float>(0.4 * std::sin(0.03 * static_cast<double>(i)));
            float l = x, r = -x;
            processor.process(l, r);
            out.push_back(l);
        }
        return out;
    };
    auto other = drum;
    other.model = 2.0f;
    other.mix = 0.0f;
    pre.mix = 0.0f;
    check(from(pre) == from(other), "a drum model after PRE is bit-identical to one after another model");
}
} // namespace

int main()
{
    cleanIsExact();
    boundedAndFinite();
    levelsStayClose();
    drivenSignalGainsHarmonics();
    insideVintage();
    airwindowsPorts();
    consoleCharacter();
    cpuPerType();
    std::cout << "Preamp tests passed\n";
}
