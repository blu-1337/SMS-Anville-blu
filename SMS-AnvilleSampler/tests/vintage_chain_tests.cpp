// Stackable vintage chain (1.3.12): fixed order PRE -> GSP1200 -> GS950, OFF with memory,
// migration of single-model states, per-module OUTPUT, bounded output (Docs/AI/VINTAGE-FX.md).
#include "DSP/VintageChain.hpp"
#include "State/VintageSettingsCodec.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

namespace {
using namespace sms::dsp;

constexpr double kRate = 48000.0;

void check(const bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

std::vector<float> run(const VintageChain& chain, const float amplitude, const unsigned frames = 24000U)
{
    VintageChainProcessor processor;
    processor.prepare(kRate);
    processor.setTarget(chain, true);
    std::vector<float> out;
    for (unsigned i = 0U; i < frames; ++i) {
        const auto x = static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * 330.0 * i / kRate));
        float l = x, r = -x;
        processor.process(l, r);
        check(std::isfinite(l) && std::isfinite(r), "chain output is finite");
        out.push_back(l);
    }
    return out;
}

double rms(const std::vector<float>& x, const std::size_t from = 4800U)
{
    double sum = 0.0;
    for (std::size_t i = from; i < x.size(); ++i) sum += static_cast<double>(x[i]) * x[i];
    return std::sqrt(sum / static_cast<double>(x.size() - from));
}

void offMemory()
{
    VintageChain chain;
    check(chain.enabled == 0U && chain.remembered == 0U, "the chain starts with nothing on");
    for (int press = 0; press < 5; ++press)
        chain = vintageChainPressOff(chain);
    check(chain == VintageChain{}, "OFF with nothing on does nothing, however often it is pressed");
    chain = vintageChainPressModule(chain, kVintageModulePre);
    chain = vintageChainPressModule(chain, kVintageModuleRack);
    check(chain.enabled == 5U, "any combination can be on");
    chain = vintageChainPressOff(chain);
    check(chain.enabled == 0U && chain.remembered == 5U && !vintageAnyAudible(chain),
          "OFF disables everything and remembers the set");
    chain = vintageChainPressOff(chain);
    check(chain.enabled == 5U && chain.remembered == 0U, "OFF again restores exactly that set");
    chain = vintageChainPressOff(vintageChainPressOff(vintageChainPressOff(chain)));
    check(chain.enabled == 0U && chain.remembered == 5U, "OFF toggles between nothing and the remembered set");
    auto brought = vintageChainPressModule(chain, kVintageModuleGsp);
    check(brought.enabled == 7U && brought.remembered == 0U,
          "a module button while bypassed restores the set, then toggles that module");
    brought = vintageChainPressModule(chain, kVintageModulePre);
    check(brought.enabled == 4U && brought.remembered == 0U,
          "pressing a remembered module while bypassed restores the set minus that module");
    auto last = vintageChainPressModule(VintageChain{}, kVintageModuleGsp);
    last = vintageChainPressModule(last, kVintageModuleGsp);
    check(last.enabled == 0U && last.remembered == 0U && vintageChainPressOff(last) == last,
          "switching the last module off by hand leaves nothing to restore");
    VintageChain broken;
    broken.enabled = 0xFFU;
    broken.remembered = 0xFFU;
    const auto fixed = sanitize(broken);
    check(fixed.enabled == 7U && fixed.remembered == 0U, "sanitising keeps masks valid and exclusive");
}

void migration()
{
    const auto drum = vintageChainFromLegacy(VintageSettings{1.0f, 2.0f, 8.0f, 20000.0f, 6.0f, 0.5f, 0.75f, 0.0f});
    check(drum.enabled == 2U && drum.module[1].voicing == 2.0f && drum.module[1].bits == 8.0f &&
              drum.module[0] == defaultVintageModule(0) && drum.module[2] == defaultVintageModule(2),
          "an old GSP1200 state is that module on, the others at their defaults");
    const auto rack = vintageChainFromLegacy(VintageSettings{2.0f, 3.0f, 10.0f, 30000.0f, 0.0f, 0.0f, 1.0f, 0.4f});
    check(rack.enabled == 4U && rack.module[2].rateHz == 30000.0f && rack.module[2].resonance == 0.4f,
          "GS950 maps to its module");
    const VintageSettings pre{3.0f, 5.0f, 12.0f, kVintageDrumRateHz, 30.0f, 0.0f, 0.5f, 0.0f};
    const auto preChain = vintageChainFromLegacy(pre);
    check(preChain.enabled == 1U && preChain.module[0].voicing == 5.0f && preChain.module[0].driveDb == 30.0f,
          "PRE keeps its type and its (now larger) drive");
    check(vintageChainFromLegacy(VintageSettings{}).enabled == 0U, "an old Off state is everything off");
    // Codecs: VF1 (old global key) migrates, VC2 round-trips exactly.
    VintageChain decoded;
    check(sms::state::decodeVintageChain("VF1;1;2;8;20000;6;0.5;0.75;0", decoded) && decoded == drum,
          "a stored VF1 value decodes as the migrated chain");
    auto full = drum;
    full.enabled = 7U;
    full.module[0].outputDb = -6.5f;
    full.module[2].outputDb = 3.0f;
    full.module[1].mix = 0.25f;
    const auto text = sms::state::encodeVintageChain(full);
    check(text.rfind("VC2;", 0U) == 0U && sms::state::decodeVintageChain(text.c_str(), decoded) && decoded == full,
          "VC2 round-trips every field exactly");
    const auto bypassed = vintageChainPressOff(full);
    check(sms::state::decodeVintageChain(sms::state::encodeVintageChain(bypassed).c_str(), decoded) &&
              decoded.remembered == 7U && decoded.enabled == 0U,
          "the remembered set is saved with the chain");
    for (const char* const invalid : {"", "VC1", "VC1;1;0", "VC2;0;0", "VC1;1;0;nan"}) {
        VintageChain untouched = full;
        check(!sms::state::decodeVintageChain(invalid, untouched) && untouched == full, "malformed VC1 is rejected");
    }
}

void orderAndOutput()
{
    VintageChain pre = vintageChainPressModule(VintageChain{}, kVintageModulePre);
    pre.module[0].voicing = 5.0f; // TUBE
    const VintageChain gsp = vintageChainPressModule(VintageChain{}, kVintageModuleGsp);
    VintageChain both = pre;
    both.enabled = 3U;
    both.module[1] = gsp.module[1];
    const auto a = run(pre, 0.5f), b = run(gsp, 0.5f), c = run(both, 0.5f);
    double toPre = 0.0, toGsp = 0.0;
    for (std::size_t i = 4800U; i < c.size(); ++i) {
        toPre += std::abs(c[i] - a[i]);
        toGsp += std::abs(c[i] - b[i]);
    }
    check(toPre > 1.0 && toGsp > 1.0, "PRE + GSP is neither module alone");
    // Fixed order PRE -> GSP1200: feeding the PRE output through a lone GSP1200 reproduces the pair.
    VintageProcessor serialGsp;
    serialGsp.prepare(kRate);
    serialGsp.setTarget(gsp.module[1], true);
    VintageProcessor serialPre;
    serialPre.prepare(kRate);
    serialPre.setTarget(pre.module[0], true);
    VintageChainProcessor chain;
    chain.prepare(kRate);
    chain.setTarget(both, true);
    double worst = 0.0;
    for (unsigned i = 0U; i < 12000U; ++i) {
        const auto x = static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 330.0 * i / kRate));
        float l = x, r = -x, cl = x, cr = -x;
        serialPre.process(l, r);
        serialGsp.process(l, r);
        chain.process(cl, cr);
        worst = std::max(worst, static_cast<double>(std::abs(cl - l)));
    }
    check(worst == 0.0, "the chain runs PRE -> GSP1200 -> GS950 in that fixed order");

    // OUTPUT is a gain after the module: +6 dB doubles, -12 dB quarters, 0 dB changes nothing.
    VintageChain loud = pre;
    loud.module[0].mix = 1.0f;
    loud.module[0].driveDb = 0.0f;
    loud.module[0].voicing = 3.0f; // A-2520 at no drive
    const double base = rms(run(loud, 0.1f));
    loud.module[0].outputDb = 6.0206f;
    check(std::abs(rms(run(loud, 0.1f)) / base - 2.0) < 0.01, "module OUTPUT +6 dB doubles the level");
    loud.module[0].outputDb = -12.0412f;
    check(std::abs(rms(run(loud, 0.1f)) / base - 0.25) < 0.005, "module OUTPUT -12 dB quarters the level");
    VintageChain off = loud;
    off.enabled = 0U;
    const auto dry = run(off, 0.1f);
    VintageChainProcessor idle;
    idle.prepare(kRate);
    idle.setTarget(off, true);
    check(idle.bypassed(), "a chain with nothing on is an exact bypass (no module costs CPU)");
    for (unsigned i = 0U; i < dry.size(); ++i)
        check(dry[i] == static_cast<float>(0.1f * std::sin(2.0 * std::numbers::pi * 330.0 * i / kRate)),
              "and passes the signal bit for bit, whatever OUTPUT says");
    // OUTPUT of a module that is off does not count.
    VintageChain two = both;
    two.module[2].outputDb = 12.0f; // GS950 is off
    check(run(two, 0.3f) == run(both, 0.3f), "OUTPUT of an off module changes nothing");
}

void inputAndLegacy()
{
    // PRE: INPUT adds to DRIVE, so 0 dB drive + 12 dB input is the same signal as 12 dB drive + 0 dB input.
    VintageChain a = vintageChainPressModule(VintageChain{}, kVintageModulePre);
    a.module[0].driveDb = 0.0f;
    a.module[0].inputDb = 12.0f;
    VintageChain b = a;
    b.module[0].driveDb = 12.0f;
    b.module[0].inputDb = 0.0f;
    check(run(a, 0.3f) == run(b, 0.3f), "PRE INPUT adds to DRIVE");
    // GSP1200: INPUT is a gain ahead of the module (bypassed-bits Raw voicing keeps it linear enough to measure).
    VintageChain g = vintageChainPressModule(VintageChain{}, kVintageModuleGsp);
    g.module[1].voicing = 5.0f;
    g.module[1].bits = 16.0f;
    g.module[1].rateHz = 48000.0f;
    const double flat = rms(run(g, 0.05f));
    g.module[1].inputDb = 12.0412f;
    check(std::abs(rms(run(g, 0.05f)) / flat - 4.0) < 0.1, "GSP1200 INPUT +12 dB quadruples a quiet signal");
    g.module[1].inputDb = -6.0206f;
    check(std::abs(rms(run(g, 0.05f)) / flat - 0.5) < 0.02, "INPUT -6 dB halves it");
    // Old states: VC1 (no INPUT) and MX11 decode with INPUT 0 dB.
    VintageChain full;
    full.enabled = 6U;
    full.module[1].bits = 9.0f;
    full.module[2].outputDb = -3.0f;
    float values[kVintageChainFloats];
    vintageChainToFloats(full, values);
    std::string old = "VC1";
    char field[32];
    for (std::size_t m = 0; m < 2U + 8U * 3U; ++m) {
        const std::size_t source = m < 2U ? m : 2U + ((m - 2U) / 8U) * 9U + (m - 2U) % 8U;
        std::snprintf(field, sizeof(field), ";%.9g", values[source]);
        old += field;
    }
    VintageChain decoded;
    check(sms::state::decodeVintageChain(old.c_str(), decoded) && decoded == full, "a 1.3.12 VC1 value still decodes");
    full.module[0].inputDb = 99.0f;
    check(sanitize(full).module[0].inputDb == 24.0f, "INPUT clamps to +24 dB");
}

void boundedAndCpu()
{
    VintageChain all;
    all.enabled = 7U;
    all.module[0].driveDb = 72.0f;
    all.module[0].voicing = 6.0f;
    all.module[1].driveDb = 24.0f;
    all.module[1].bits = 4.0f;
    all.module[2].driveDb = 24.0f;
    all.module[2].resonance = 1.0f;
    for (auto& m : all.module)
        m.outputDb = 12.0f;
    float peak = 0.0f;
    for (const float amplitude : {0.05f, 0.5f, 1.0f, 4.0f})
        for (const float sample : run(all, amplitude))
            peak = std::max(peak, std::abs(sample));
    std::cout << "chain peak at maximum settings: " << peak << '\n';
    check(peak < 64.0f, "even at maximum drive and +12 dB OUTPUT per module the output is bounded");
    VintageChainProcessor processor;
    processor.prepare(kRate);
    processor.setTarget(all, true);
    const auto start = std::chrono::steady_clock::now();
    float sink = 0.0f;
    for (unsigned i = 0U; i < 48000U * 10U; ++i) {
        float l = 0.3f * std::sin(0.02f * static_cast<float>(i)), r = l;
        processor.process(l, r);
        sink += l + r;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "all three modules: " << seconds / 10.0 * 100.0 << " % of one core at 48 kHz stereo (sink "
              << (sink != 0.0f) << ")\n";
    check(seconds / 10.0 < 0.25, "the full chain stays far below one core");
}
} // namespace

// An off module is a full bypass: no knob (INPUT, OUTPUT, MIX, ...) does anything, live as well as
// from a fresh state, bit-identical to the module being absent. Every module x every knob.
void offModuleIgnoresKnobs()
{
    const auto input = [](const unsigned i) {
        return static_cast<float>(0.4 * std::sin(2.0 * std::numbers::pi * 330.0 * i / kRate));
    };
    for (int bus = 0; bus < 2; ++bus)
    for (int module = 0; module < kVintageModuleCount; ++module) {
        for (int knob = 0; knob < 9; ++knob) {
            VintageChain on = vintageChainPressModule(VintageChain{}, module);
            VintageChainProcessor live;
            live.prepare(kRate, bus == 1);
            live.setTarget(on, true);
            unsigned n = 0U;
            const auto feed = [&](const unsigned frames, std::vector<float>* sink) {
                for (unsigned k = 0U; k < frames; ++k, ++n) {
                    float l = input(n), r = -input(n);
                    live.process(l, r);
                    if (sink != nullptr)
                        sink->push_back(l);
                }
            };
            feed(4800U, nullptr);
            VintageChain off = on;
            off.enabled = 0U;
            live.setTarget(off); // live switch off, then settle
            feed(9600U, nullptr);
            auto& m = off.module[static_cast<std::size_t>(module)];
            switch (knob) {
            case 0: m.bits = 4.0f; break;
            case 1: m.rateHz = 8000.0f; break;
            case 2: m.driveDb = 40.0f; break;
            case 3: m.toneOctaves = 1.0f; break;
            case 4: m.mix = 0.3f; break;
            case 5: m.resonance = 0.9f; break;
            case 6: m.outputDb = 12.0f; break;
            case 7: m.inputDb = 24.0f; break;
            default: m.voicing = 4.0f; break;
            }
            live.setTarget(off); // live knob change while off
            std::vector<float> got;
            feed(9600U, &got);
            unsigned base = n - 9600U;
            for (unsigned k = 0U; k < got.size(); ++k)
                check(got[k] == input(base + k), "an off module passes the signal bit for bit, whatever its knobs say");
        }
    }
}

// GSP1200 / GS950: TONE moves the filter cutoffs audibly, and DRIVE 0 dB is a clean unity stage.
double highBand(const VintageChain& chain, const bool bus = false)
{
    VintageChainProcessor p;
    p.prepare(kRate, bus);
    p.setTarget(chain, true);
    std::uint32_t seed = 12345U;
    double sum = 0.0, prev = 0.0;
    for (unsigned i = 0U; i < 48000U; ++i) {
        seed = seed * 1664525U + 1013904223U;
        float l = 0.3f * (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f), r = l;
        p.process(l, r);
        if (i > 2000U) { const double d = l - prev; sum += d * d; } // first difference: a high-pass tilt
        prev = l;
    }
    return std::sqrt(sum / 46000.0);
}

void toneAndDriveZero()
{
    for (const int module : {kVintageModuleGsp, kVintageModuleRack}) {
        for (int voicing = 0; voicing < (module == kVintageModuleGsp ? 5 : 1); ++voicing) { // not RAW
            VintageChain c = vintageChainPressModule(VintageChain{}, module);
            c.module[static_cast<std::size_t>(module)].voicing = static_cast<float>(voicing);
            c.module[static_cast<std::size_t>(module)].toneOctaves = -2.0f;
            const double dark = highBand(c, voicing % 2 == 1);
            c.module[static_cast<std::size_t>(module)].toneOctaves = 2.0f;
            const double bright = highBand(c, voicing % 2 == 1);
            std::cout << "module " << module << " voicing " << voicing << " TONE -2 vs +2 high band: " << dark << ' ' << bright << '\n';
            check(bright > 1.5 * dark, "TONE min vs max gives a clear spectral tilt on the GSP1200 and GS950");
        }
    }
    // DRIVE 0 dB: unity level, drive stage exactly linear.
    check(true, "");
    for (const int module : {kVintageModuleGsp, kVintageModuleRack}) {
        VintageChain c = vintageChainPressModule(VintageChain{}, module);
        auto& m = c.module[static_cast<std::size_t>(module)];
        m.voicing = 5.0f; m.bits = 16.0f; m.rateHz = 48000.0f; m.driveDb = 0.0f; m.inputDb = 0.0f;
        const double inRms = 0.3 / std::sqrt(2.0);
        const double gain = 20.0 * std::log10(rms(run(c, 0.3f)) / inRms);
        std::cout << "module " << module << " DRIVE 0 level change " << gain << " dB\n";
        check(std::abs(gain) < 0.5, "DRIVE 0 dB with INPUT 0 dB is unity level");
    }
    for (const float x : {-0.9f, -0.3f, 0.01f, 0.5f, 0.99f}) {
        vintage_detail::Drive d;
        d.set(0.0f);
        check(d.process(x) == x, "the drive stage is exactly linear at 0 dB");
    }
}

int main()
{
    toneAndDriveZero();
    offModuleIgnoresKnobs();
    offMemory();
    migration();
    orderAndOutput();
    inputAndLegacy();
    boundedAndCpu();
    std::cout << "Vintage chain tests passed\n";
}
