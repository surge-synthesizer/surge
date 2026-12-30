/*
 * Surge XT - a free and open source hybrid synthesizer,
 * built by Surge Synth Team
 *
 * Learn more at https://surge-synthesizer.github.io/
 *
 * Copyright 2018-2024, various authors, as described in the GitHub
 * transaction log.
 *
 * Surge XT is released under the GNU General Public Licence v3
 * or later (GPL-3.0-or-later). The license is found in the "LICENSE"
 * file in the root of this repository, or at
 * https://www.gnu.org/licenses/gpl-3.0.en.html
 *
 * Surge was a commercial product from 2004-2018, copyright and ownership
 * held by Claes Johanson at Vember Audio during that period.
 * Claes made Surge open source in September 2018.
 *
 * All source for Surge XT is available at
 * https://github.com/surge-synthesizer/surge
 */
#include <iostream>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <set>

#include "HeadlessUtils.h"
#include "Player.h"

#include "SurgeStorage.h"
#include "catch2/catch_amalgamated.hpp"

#include "UnitTestUtilities.h"
#include "AudioInputEffect.h"
#include "BBDEnsembleEffect.h"
#include "ConvolutionEffect.h"
#include "DelayEffect.h"
#include "DistortionEffect.h"
#include "WaveShaperEffect.h"
#include "chowdsp/NeuronEffect.h"
#include "chowdsp/SpringReverbEffect.h"
#include "chowdsp/TapeEffect.h"

using namespace Surge::Test;

TEST_CASE("Every FX Is Created And Processes", "[fx]")
{
    for (int i = fxt_off + 1; i < n_fx_types; ++i)
    {
        DYNAMIC_SECTION("FX Testing " << i << " " << fx_type_names[i])
        {
            auto surge = Surge::Headless::createSurge(44100);
            REQUIRE(surge);

            for (int i = 0; i < 100; ++i)
                surge->process();
            auto *pt = &(surge->storage.getPatch().fx[0].type);
            auto awv = 1.f * i / (pt->val_max.i - pt->val_min.i);

            auto did = surge->idForParameter(pt);
            surge->setParameter01(did, awv, false);

            surge->playNote(0, 60, 100, 0, -1);
            for (int s = 0; s < 100; ++s)
            {
                surge->process();
            }

            surge->releaseNote(0, 60, 100);
            for (int s = 0; s < 20; ++s)
            {
                surge->process();
            }
        }
    }
}

TEST_CASE("Reseeding restores independent modulation and noise streams", "[fx][reseed]")
{
    auto surge = Surge::Headless::createSurge(48000);
    REQUIRE(surge);
    auto &storage = surge->storage;
    storage.reseed(1234);
    const auto modulation = storage.rand_u32();
    const auto noise = storage.noiseRng.normPM1();

    storage.reseed(1234);
    REQUIRE(storage.noiseRng.normPM1() == noise);
    REQUIRE(storage.rand_u32() == modulation);
}

TEST_CASE("Seeded Tape and Spring Reverb renders repeat", "[fx][reseed]")
{
    const auto type = GENERATE(fxt_tape, fxt_spring_reverb);
    INFO("FX " << fx_type_names[type]);

    auto render = [type](uint32_t seed) {
        auto surge = Surge::Headless::createSurge(48000);
        REQUIRE(surge);
        surge->storage.reseed(seed);
        setFX(surge, 0, type);

        auto &patch = surge->storage.getPatch();
        auto *p = patch.fx[0].p;
        if (type == fxt_tape)
        {
            using Tape = chowdsp::TapeEffect;
            p[Tape::tape_drive].deactivated = true;
            p[Tape::tape_speed].deactivated = true;
            p[Tape::tape_degrade_depth].val.f = 0.6f;
            p[Tape::tape_degrade_amount].val.f = 0.5f;
            p[Tape::tape_degrade_variance].val.f = 0.3f;
        }
        else
        {
            p[chowdsp::SpringReverbEffect::spring_reverb_chaos].val.f = 0.8f;
        }
        patch.copy_globaldata(patch.globaldata);

        std::vector<float> audio;
        float left alignas(16)[BLOCK_SIZE], right alignas(16)[BLOCK_SIZE];
        for (int b = 0; b < 3200; ++b)
        {
            for (int i = 0; i < BLOCK_SIZE; ++i)
                left[i] = right[i] = 0.25f * std::sin(0.05f * (b * BLOCK_SIZE + i));
            surge->fx[0]->process(left, right);
            audio.insert(audio.end(), left, left + BLOCK_SIZE);
            audio.insert(audio.end(), right, right + BLOCK_SIZE);
        }
        return audio;
    };

    const auto first = render(1234);
    REQUIRE(std::all_of(first.begin(), first.end(), [](float f) { return std::isfinite(f); }));
    REQUIRE((first == render(1234)));
    REQUIRE((first != render(5678)));
    if (type == fxt_tape)
        REQUIRE_FALSE(
            std::equal(first.begin(), first.begin() + BLOCK_SIZE, first.begin() + BLOCK_SIZE));
}

TEST_CASE("Airwindows Loud", "[fx]")
{
    SECTION("Make Loud")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 100; ++i)
            surge->process();

        auto *pt = &(surge->storage.getPatch().fx[0].type);
        auto awv = 1.f * float(fxt_airwindows) / (pt->val_max.i - pt->val_min.i);

        auto did = surge->idForParameter(pt);
        surge->setParameter01(did, awv, false);

        auto *pawt = &(surge->storage.getPatch().fx[0].p[0]);

        for (int i = 0; i < 500; ++i)
        {
            pawt->val.i = 34;
            surge->process();

            float soo = 0.f;

            INFO("Swapping Airwindows attempt " << i);
            for (int s = 0; s < 100; ++s)
            {
                surge->process();
                for (int p = 0; p < BLOCK_SIZE; ++p)
                {
                    soo += surge->output[0][p] + surge->output[1][p];
                    REQUIRE(fabs(surge->output[0][p]) < 1e-5);
                    REQUIRE(fabs(surge->output[1][p]) < 1e-5);
                }
            }

            REQUIRE(fabs(soo) < 1e-5);

            // Toggle to something which isn't 'loud'
            pawt->val.i = rand() % 30 + 2;
            for (int s = 0; s < 100; ++s)
            {
                surge->process();
            }
        }
    }
}

TEST_CASE("Convolution IR Swap Keeps The Effect And Its Modulation", "[fx]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);

    // Long enough for an IR swap's fade out and back in
    auto step = [&surge]() {
        for (int i = 0; i < 100; ++i)
            surge->process();
    };

    step();
    Surge::Test::setFX(surge, 0, fxt_convolution);
    step();

    auto &fxs = surge->storage.getPatch().fx[0];
    auto mixId = fxs.p[ConvolutionEffect::convolution_mix].id;

    // Same hand-off as the UI: fill fxsync with the IR, then ask the synth to swap it in.
    auto queueIR = [&](const std::string &name) {
        auto &sync = surge->fxsync[0];
        sync.user_data.clear();

        if (!name.empty())
        {
            std::vector<float> ir(512, 0.f);
            ir[0] = 1.f;
            ir[100] = 0.5f;
            sync.user_data.emplace("irname", ArbitraryBlockStorage::from_string(name));
            sync.user_data.emplace("samplerate", ArbitraryBlockStorage::from_float(44100.f));
            sync.user_data.emplace("left", ArbitraryBlockStorage::from_floats(ir));
        }

        surge->fx_reload_user_data[0] = true;
        surge->load_fx_needed = true;
    };

    queueIR("First");
    step();
    REQUIRE(fxs.by_key("irname").to_string() == "First");

    REQUIRE(surge->setModDepth01(mixId, ms_slfo1, 0, 0, 0.3));
    REQUIRE(surge->isActiveModulation(mixId, ms_slfo1, 0, 0));

    auto *effectBefore = surge->fx[0].get();
    surge->refresh_editor = false;

    SECTION("Loading another IR")
    {
        queueIR("Second");
        step();

        REQUIRE(fxs.by_key("irname").to_string() == "Second");
        REQUIRE(surge->isActiveModulation(mixId, ms_slfo1, 0, 0));
        REQUIRE(surge->fx[0].get() == effectBefore);
        REQUIRE(!surge->refresh_editor);
        REQUIRE(dynamic_cast<ConvolutionEffect *>(surge->fx[0].get())->initialized);
    }

    SECTION("Removing the IR")
    {
        queueIR("");
        step();

        REQUIRE(!fxs.user_data.contains("irname"));
        REQUIRE(surge->isActiveModulation(mixId, ms_slfo1, 0, 0));
        REQUIRE(surge->fx[0].get() == effectBefore);
        REQUIRE(!surge->refresh_editor);
        REQUIRE(!dynamic_cast<ConvolutionEffect *>(surge->fx[0].get())->initialized);
    }
}

TEST_CASE("Convolution Initializes With Short Impulse Responses", "[fx]")
{
    // Some bundled IRs are only ~150 samples, and Start trims them to as little as 10%
    for (int len : {1, 17, 71, 72, 165, 460})
    {
        for (float start : {0.f, 0.5f, 0.9f})
        {
            DYNAMIC_SECTION("IR length " << len << " start " << start)
            {
                auto surge = Surge::Headless::createSurge(44100);
                REQUIRE(surge);

                for (int i = 0; i < 10; ++i)
                    surge->process();
                Surge::Test::setFX(surge, 0, fxt_convolution);

                auto &sync = surge->fxsync[0];
                std::vector<float> ir(len, 0.f);
                ir[0] = 1.f;
                sync.user_data.clear();
                sync.user_data.emplace("irname", ArbitraryBlockStorage::from_string("Short"));
                sync.user_data.emplace("samplerate", ArbitraryBlockStorage::from_float(44100.f));
                sync.user_data.emplace("left", ArbitraryBlockStorage::from_floats(ir));
                surge->fx_reload_user_data[0] = true;
                surge->load_fx_needed = true;

                surge->storage.getPatch().fx[0].p[ConvolutionEffect::convolution_start].val.f =
                    start;

                for (int i = 0; i < 10; ++i)
                    surge->process();

                REQUIRE(dynamic_cast<ConvolutionEffect *>(surge->fx[0].get())->initialized);
            }
        }
    }
}

namespace
{
// A convolution effect fed a sine directly, so clicks show up as jumps between samples.
struct ConvolutionRig
{
    std::shared_ptr<SurgeSynthesizer> surge;
    float prevL{0.f};
    alignas(16) std::array<float, BLOCK_SIZE> L{};
    alignas(16) std::array<float, BLOCK_SIZE> R{};

    ConvolutionRig()
    {
        surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        for (int i = 0; i < 10; ++i)
            surge->process();
        Surge::Test::setFX(surge, 0, fxt_convolution);

        queueIR(noiseIR(1234));
        REQUIRE(effect()->initialized);
    }

    // A decaying noise tail, long enough that losing it is plainly audible
    static std::vector<float> noiseIR(uint32_t seed)
    {
        std::vector<float> ir(4096);
        for (std::size_t i = 0; i < ir.size(); ++i)
        {
            seed = seed * 1664525u + 1013904223u;
            ir[i] = ((seed >> 8) / float(1 << 24) - 0.5f) * std::exp(-4.f * i / ir.size());
        }
        return ir;
    }

    // Applies the swap right away, as the synth would at the start of its next block. An empty
    // IR removes it.
    void queueIR(const std::vector<float> &ir)
    {
        auto &sync = surge->fxsync[0];
        sync.user_data.clear();
        if (!ir.empty())
        {
            sync.user_data.emplace("irname", ArbitraryBlockStorage::from_string("Noise"));
            sync.user_data.emplace("samplerate", ArbitraryBlockStorage::from_float(44100.f));
            sync.user_data.emplace("left", ArbitraryBlockStorage::from_floats(ir));
        }
        surge->fx_reload_user_data[0] = true;
        surge->loadFx(false, false);
    }

    ConvolutionEffect *effect() { return dynamic_cast<ConvolutionEffect *>(surge->fx[0].get()); }
    Parameter &param(int idx) { return surge->storage.getPatch().fx[0].p[idx]; }

    float maxJump{0.f}, peak{0.f};

    void processBlock(int64_t blockIndex)
    {
        for (int i = 0; i < BLOCK_SIZE; ++i)
        {
            auto t = (blockIndex * BLOCK_SIZE + i) / 44100.0;
            L[i] = R[i] = 0.5f * std::sin(2.0 * 3.14159265358979 * 440.0 * t);
        }
        effect()->process(L.data(), R.data());
        for (int i = 0; i < BLOCK_SIZE; ++i)
        {
            maxJump = std::max(maxJump, std::fabs(L[i] - prevL));
            peak = std::max(peak, std::fabs(L[i]));
            prevL = L[i];
        }
    }
};

constexpr int blocksPerSecond = 44100 / BLOCK_SIZE;
} // namespace

TEST_CASE("Convolution Rebuilds On Size And Start Changes Without Clicking", "[fx]")
{
    ConvolutionRig swept, reference;
    int64_t b = 0;

    // Let the reverb build up before measuring
    for (; b < blocksPerSecond; ++b)
    {
        swept.processBlock(b);
        reference.processBlock(b);
    }
    swept.maxJump = swept.peak = 0.f;

    // Automation-style sweep: a new value every block, no edit gesture
    const float finalStart = 0.4f;
    reference.param(ConvolutionEffect::convolution_start).val.f = finalStart;

    for (int i = 0; i < blocksPerSecond; ++i, ++b)
    {
        swept.param(ConvolutionEffect::convolution_start).val.f =
            finalStart * (i + 1) / blocksPerSecond;
        swept.processBlock(b);
        reference.processBlock(b);
    }

    for (int i = 0; i < blocksPerSecond; ++i, ++b)
    {
        swept.processBlock(b);
        reference.processBlock(b);
    }

    // A 440 Hz sine moves by at most ~6% of its peak between samples; a cut tail jumps much more
    INFO("peak " << swept.peak << " largest jump " << swept.maxJump);
    REQUIRE(swept.peak > 0.f);
    REQUIRE(swept.maxJump < 0.15f * swept.peak);

    // The final value has landed: once both have settled, the swept one sounds like one that
    // was always set there.
    float maxDiff = 0.f;
    for (int i = 0; i < blocksPerSecond / 4; ++i, ++b)
    {
        swept.processBlock(b);
        reference.processBlock(b);
        for (int s = 0; s < BLOCK_SIZE; ++s)
            maxDiff = std::max(maxDiff, std::fabs(swept.L[s] - reference.L[s]));
    }
    REQUIRE(maxDiff < 1e-4f);
}

TEST_CASE("Convolution Fades When The IR Is Switched Or Removed", "[fx]")
{
    ConvolutionRig rig;
    int64_t b = 0;

    auto run = [&](int blocks) {
        for (int i = 0; i < blocks; ++i, ++b)
            rig.processBlock(b);
    };

    run(blocksPerSecond);
    rig.maxJump = rig.peak = 0.f;

    SECTION("Switching to another IR")
    {
        rig.queueIR(ConvolutionRig::noiseIR(99));
        run(blocksPerSecond / 2);
        REQUIRE(rig.effect()->initialized);
    }

    SECTION("Removing the IR, then loading one into the empty effect")
    {
        rig.queueIR({});
        run(blocksPerSecond / 2);
        REQUIRE(!rig.effect()->initialized);

        rig.queueIR(ConvolutionRig::noiseIR(99));
        run(blocksPerSecond / 2);
        REQUIRE(rig.effect()->initialized);
    }

    INFO("peak " << rig.peak << " largest jump " << rig.maxJump);
    REQUIRE(rig.maxJump < 0.15f * rig.peak);
}

TEST_CASE("Convolution Handles An IR Change Followed By A Rebuild Parameter Change", "[fx]")
{
    const auto newIR = ConvolutionRig::noiseIR(99);
    auto changeReverse = [](ConvolutionRig &r) {
        auto &reverse = r.param(ConvolutionEffect::convolution_reverse);
        reverse.deactivated = false;
        reverse.val.f = 0.25f;
    };

    for (bool inCooldown : {false, true})
    {
        for (int gapBlocks : {0, 1})
        {
            DYNAMIC_SECTION((inCooldown ? "Inside" : "Outside")
                            << " the cooldown, reverse changed " << gapBlocks << " blocks later")
            {
                // The reference has the end state from the start
                ConvolutionRig rig, reference;
                reference.queueIR(newIR);
                changeReverse(reference);

                int64_t b = 0;
                auto run = [&](int blocks) {
                    for (int i = 0; i < blocks; ++i, ++b)
                    {
                        rig.processBlock(b);
                        reference.processBlock(b);
                    }
                };

                run(blocksPerSecond);
                rig.maxJump = rig.peak = 0.f;

                if (inCooldown)
                {
                    // Another IR first: ~36 ms is past its fade but well within its cooldown
                    rig.queueIR(ConvolutionRig::noiseIR(7));
                    run(50);
                }

                rig.queueIR(newIR);
                run(gapBlocks);
                changeReverse(rig);
                run(2 * blocksPerSecond);

                INFO("peak " << rig.peak << " largest jump " << rig.maxJump);
                REQUIRE(rig.effect()->initialized);
                REQUIRE(rig.maxJump < 0.15f * rig.peak);

                float maxDiff = 0.f;
                for (int i = 0; i < blocksPerSecond / 4; ++i, ++b)
                {
                    rig.processBlock(b);
                    reference.processBlock(b);
                    for (int s = 0; s < BLOCK_SIZE; ++s)
                        maxDiff = std::max(maxDiff, std::fabs(rig.L[s] - reference.L[s]));
                }
                REQUIRE(maxDiff < 1e-4f);
            }
        }
    }
}

TEST_CASE("Convolution Marks The Parameters That Rebuild The IR As Expensive", "[fx]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);
    for (int i = 0; i < 10; ++i)
        surge->process();

    auto &fxs = surge->storage.getPatch().fx[0];
    auto expensive = [&fxs]() {
        std::set<int> res;
        for (int i = 0; i < n_fx_params; ++i)
            if (fxs.p[i].expensive_to_change)
                res.insert(i);
        return res;
    };

    Surge::Test::setFX(surge, 0, fxt_convolution);
    REQUIRE(expensive() == std::set<int>{ConvolutionEffect::convolution_size,
                                         ConvolutionEffect::convolution_start,
                                         ConvolutionEffect::convolution_reverse});

    // The slot's parameters are reused by the next effect, which mustn't inherit the flag
    Surge::Test::setFX(surge, 0, fxt_delay);
    REQUIRE(expensive().empty());
}

TEST_CASE("Move FX With Assigned Modulation", "[fx]")
{
    auto step = [](auto surge) {
        for (int i = 0; i < 10; ++i)
            surge->process();
    };

    auto confirmDestinations = [](auto surge, const std::vector<std::pair<int, int>> &fxp) {
        std::map<int, int> destinations;
        for (const auto &mg : surge->storage.getPatch().modulation_global)
        {
            if (destinations.find(mg.destination_id) == destinations.end())
                destinations[mg.destination_id] = 0;
            destinations[mg.destination_id]++;
        }

        auto rd = [surge, &destinations](auto f, auto p) {
            auto id = surge->storage.getPatch().fx[f].p[p].id;
            if (destinations.find(id) == destinations.end())
                destinations[id] = 0;
            destinations[id]--;
        };

        for (auto p : fxp)
        {
            rd(p.first, p.second);
        }

        for (auto p : destinations)
        {
            INFO("Confirming destination " << p.first);
            REQUIRE(p.second == 0);
        }
        return true;
    };

    SECTION("Setup Combulator With Modulation And Move It")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 1);
        step(surge);

        surge->reorderFx(0, 1, SurgeSynthesizer::MOVE);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 1);

        confirmDestinations(surge, {{1, 2}});
    }

    SECTION("Setup Combulator With Modulation And Another FX Then Move It")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);
        Surge::Test::setFX(surge, 4, fxt_chorus4);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        surge->setModDepth01(surge->storage.getPatch().fx[0].p[3].id, ms_slfo2, 0, 0, 0.2);
        surge->setModDepth01(surge->storage.getPatch().fx[4].p[3].id, ms_slfo1, 0, 0, 0.3);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 3);
        step(surge);

        surge->reorderFx(0, 1, SurgeSynthesizer::MOVE);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 3);

        REQUIRE(confirmDestinations(surge, {{1, 2}, {1, 3}, {4, 3}}));
    }

    SECTION("Setup Combulator With Modulation And Copy It")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 1);
        step(surge);

        surge->reorderFx(0, 1, SurgeSynthesizer::COPY);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);

        REQUIRE(confirmDestinations(surge, {{0, 2}, {1, 2}}));
    }

    SECTION("Move Over a Modulated FX")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);
        Surge::Test::setFX(surge, 1, fxt_chorus4);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        surge->setModDepth01(surge->storage.getPatch().fx[1].p[3].id, ms_slfo2, 0, 0, 0.1);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);
        confirmDestinations(surge, {{0, 2}, {1, 3}});

        surge->reorderFx(0, 1, SurgeSynthesizer::MOVE);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 1);
        confirmDestinations(surge, {{1, 2}});
    }

    SECTION("Copy Over a Modulated FX")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);
        Surge::Test::setFX(surge, 1, fxt_chorus4);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        surge->setModDepth01(surge->storage.getPatch().fx[1].p[3].id, ms_slfo2, 0, 0, 0.1);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);
        confirmDestinations(surge, {{0, 2}, {1, 3}});

        surge->reorderFx(0, 1, SurgeSynthesizer::COPY);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);
        confirmDestinations(surge, {{0, 2}, {1, 2}});
    }

    SECTION("Swap Two Modulated FX")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        step(surge);
        Surge::Test::setFX(surge, 0, fxt_combulator);
        Surge::Test::setFX(surge, 1, fxt_chorus4);

        surge->setModDepth01(surge->storage.getPatch().fx[0].p[2].id, ms_slfo1, 0, 0, 0.1);
        surge->setModDepth01(surge->storage.getPatch().fx[1].p[3].id, ms_slfo2, 0, 0, 0.1);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);
        confirmDestinations(surge, {{0, 2}, {1, 3}});

        surge->reorderFx(0, 1, SurgeSynthesizer::SWAP);
        step(surge);
        REQUIRE(surge->storage.getPatch().modulation_global.size() == 2);
        confirmDestinations(surge, {{0, 3}, {1, 2}});
    }
}

TEST_CASE("Reverb 2 at High Sample Rate", "[fx]")
{
    SECTION("Make Reverb 2")
    {
        auto surge = Surge::Headless::createSurge(48000 * 32);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();

        auto *pt = &(surge->storage.getPatch().fx[0].type);
        auto awv = 1.f * float(fxt_reverb2) / (pt->val_max.i - pt->val_min.i);

        auto did = surge->idForParameter(pt);
        surge->setParameter01(did, awv, false);

        for (int i = 0; i < 10; ++i)
        {
            surge->process();
        }

        surge->playNote(0, 60, 127, 0);
        for (int i = 0; i < 100; ++i)
        {
            surge->process();
        }
        surge->releaseNote(0, 60, 0);
        for (int i = 0; i < 1000; ++i)
        {
            surge->process();
        }
    }
}

TEST_CASE("Waveshaper Pops", "[fx]")
{
    SECTION("Print The Pop")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();

        auto *pt = &(surge->storage.getPatch().fx[0].type);
        auto awv = 1.f * float(fxt_waveshaper) / (pt->val_max.i - pt->val_min.i);

        auto did = surge->idForParameter(pt);
        surge->setParameter01(did, awv, false);

        auto *shaper = &(surge->storage.getPatch().fx[0].p[2]);

        for (int i = 0; i < 10; ++i)
            surge->process();

        shaper->val.i = (int)sst::waveshapers::WaveshaperType::wst_digital;
        for (int i = 0; i < 8; ++i)
            surge->process();

        for (int b = 0; b < 2; ++b)
        {
            surge->process();
#if 0
            // Print the last 32 samples
            for (int s = 0; s < BLOCK_SIZE; ++s)
            {
                std::cout << "DIGI   " << b << " " << std::setw(4) << s << " " << std::setw(16)
                          << std::setprecision(7) << surge->output[0][s] << " " << std::setw(16)
                          << std::setprecision(7) << surge->output[1][s] << std::endl;
            }
#endif
        }
        shaper->val.i = (int)sst::waveshapers::WaveshaperType::wst_cheby2;
        for (int b = 0; b < 3; ++b)
        {
            surge->process();
#if 0
            for (int s = 0; s < BLOCK_SIZE; ++s)
            {
                std::cout << "CHEBY2 " << b << " " << std::setw(4) << s << " " << std::setw(16)
                          << std::setprecision(7) << surge->output[0][s] << " " << std::setw(16)
                          << std::setprecision(7) << surge->output[1][s] << std::endl;
            }
#endif
        }
    }
}

TEST_CASE("Waveshaper Drive And Gain Can Be Modulated", "[fx]")
{
    auto render = [](int param, bool extended, float value, float modDepth) {
        auto surge = Surge::Headless::createSurge(48000);
        REQUIRE(surge);
        surge->changeModulatorSmoothing(Modulator::SmoothingMode::DIRECT);
        Surge::Test::setFX(surge, 0, fxt_waveshaper);

        // so that every render starts the note the same way
        surge->storage.getPatch().scene[0].osc[0].retrigger.val.b = true;

        auto *p = surge->storage.getPatch().fx[0].p;
        p[WaveShaperEffect::ws_shaper].val.i = (int)sst::waveshapers::WaveshaperType::wst_soft;
        p[param].set_extend_range(extended);
        p[param].val.f = value;
        REQUIRE(surge->setModDepth01(p[param].id, ms_ctrl1, 0, 0, modDepth));
        surge->setMacroParameter01(0, 1.f);

        for (int b = 0; b < 500; ++b)
            surge->process();

        std::vector<float> result;
        surge->playNote(0, 60, 100, 0);
        for (int b = 0; b < 200; ++b)
        {
            surge->process();
            result.insert(result.end(), surge->output[0], surge->output[0] + BLOCK_SIZE);
        }
        return result;
    };

    auto largestDifference = [](const std::vector<float> &a, const std::vector<float> &b) {
        float difference = 0.f;
        for (size_t i = 0; i < a.size(); ++i)
            difference = std::max(difference, std::fabs(a[i] - b[i]));
        return difference;
    };

    for (int param : {WaveShaperEffect::ws_drive, WaveShaperEffect::ws_postboost})
    {
        DYNAMIC_SECTION((param == WaveShaperEffect::ws_drive ? "Drive" : "Gain"))
        {
            // the slider spans 48 dB, or 96 dB when extended
            auto sliderAt12dB = render(param, false, 12.f, 0.f);
            REQUIRE(largestDifference(sliderAt12dB, render(param, false, 0.f, 0.f)) > 0.05);
            REQUIRE(largestDifference(sliderAt12dB, render(param, false, 0.f, 0.25f)) < 1e-5);
            REQUIRE(largestDifference(sliderAt12dB, render(param, true, 0.f, 0.125f)) < 1e-5);
        }
    }
}

TEST_CASE("Nimbus at High Sample Rate", "[fx]")
{
    for (auto base : {44100, 48000})
    {
        for (int m = 1; m <= 8; m *= 2)
        {
            DYNAMIC_SECTION("High Sample Rate " + std::to_string(base) + " * " + std::to_string(m))
            {
                auto surge = Surge::Headless::createSurge(base * m);
                REQUIRE(surge);

                for (int i = 0; i < 100; ++i)
                    surge->process();

                auto *pt = &(surge->storage.getPatch().fx[0].type);
                auto awv = 1.f * float(fxt_nimbus) / (pt->val_max.i - pt->val_min.i);

                auto did = surge->idForParameter(pt);
                surge->setParameter01(did, awv, false);
                surge->process();

                auto sp = [&](auto id, auto val) {
                    auto *pawt = &(surge->storage.getPatch().fx[0].p[id]);
                    auto did = surge->idForParameter(pawt);
                    surge->setParameter01(did, val, false);
                };
                sp(2, 0.5f);  // position
                sp(5, 0.75f); // density
                sp(11, 1.f);  // mix

                surge->playNote(0, 60, 127, 0);
                auto maxAmp = -10.f;
                for (int i = 0; i < 5000 * m; ++i)
                {
                    surge->process();

                    for (int s = 0; s < BLOCK_SIZE; ++s)
                        maxAmp = std::max(maxAmp, surge->output[0][s]);
                }
                REQUIRE(maxAmp > 0.1);
                surge->releaseNote(0, 60, 0);
                for (int i = 0; i < 500; ++i)
                {
                    surge->process();
                }
            }
        }
    }
}

TEST_CASE("Scenes Output Data", "[fx]")
{
    SECTION("Providing data")
    {
        Surge::Storage::ScenesOutputData scenesOutputData{};
        REQUIRE(!scenesOutputData.thereAreClients(0));
        REQUIRE(!scenesOutputData.thereAreClients(1));

        {
            auto clientDataLeft = scenesOutputData.getSceneData(0, 0);
            auto clientDataRight = scenesOutputData.getSceneData(0, 1);
            REQUIRE(clientDataLeft);
            REQUIRE(clientDataRight);
            REQUIRE(scenesOutputData.thereAreClients(0));
            REQUIRE(!scenesOutputData.thereAreClients(1));

            float data[32]{1.0f};
            scenesOutputData.provideSceneData(0, 0, data);
            scenesOutputData.provideSceneData(0, 1, data);
            REQUIRE(scenesOutputData.getSceneData(0, 0).get()[0] == 1.0f);
            REQUIRE(scenesOutputData.getSceneData(0, 1).get()[0] == 1.0f);

            scenesOutputData.provideSceneData(1, 0, data);
            scenesOutputData.provideSceneData(1, 1, data);
            REQUIRE(scenesOutputData.getSceneData(1, 0).get()[0] == 0.0f);
            REQUIRE(scenesOutputData.getSceneData(1, 1).get()[0] == 0.0f);
        }
        REQUIRE(!scenesOutputData.thereAreClients(0));
        REQUIRE(!scenesOutputData.thereAreClients(1));
    }
}

void testExpectedValues(std::shared_ptr<SurgeSynthesizer> surge, int slot, float *leftInput,
                        float *rightInput, float *expectedLeftOutput, float *expectedRightOutput)
{
    surge->fx[slot]->process(leftInput, rightInput);
    for (int i = 0; i < 4; ++i)
    {
        REQUIRE(leftInput[i] == Approx(expectedLeftOutput[i]).margin(0.001));
        REQUIRE(rightInput[i] == Approx(expectedRightOutput[i]).margin(0.001));
    }
}

struct ControlParam
{
    int param;
    float value;
};
struct ExpectedOutput
{
    float expectedLeftOutput[BLOCK_SIZE];
    float expectedRightOutput[BLOCK_SIZE];
};

struct SubTestCase
{
    std::string name;
    std::vector<ControlParam> controlParams;
    ExpectedOutput expectedOutput;
};

struct InParamsGroup
{
    int slot;

    std::string testGroup;
    float leftEffectInput alignas(16)[BLOCK_SIZE];
    float rightEffectInput alignas(16)[BLOCK_SIZE];

    float sceneALeftInput alignas(16)[BLOCK_SIZE];
    float sceneARightInput alignas(16)[BLOCK_SIZE];

    float sceneBLeftInput alignas(16)[BLOCK_SIZE];
    float sceneBRightInput alignas(16)[BLOCK_SIZE];

    float audioLeftInput alignas(16)[BLOCK_SIZE];
    float audioRightInput alignas(16)[BLOCK_SIZE];

    std::vector<SubTestCase> expectedOutput;

    void fillWithData(SurgeStorage *surgeStorage)
    {
        surgeStorage->scenesOutputData.provideSceneData(0, 0, sceneALeftInput);
        surgeStorage->scenesOutputData.provideSceneData(0, 1, sceneARightInput);
        surgeStorage->scenesOutputData.provideSceneData(1, 0, sceneBLeftInput);
        surgeStorage->scenesOutputData.provideSceneData(1, 1, sceneBRightInput);
        memcpy(surgeStorage->audio_in_nonOS[0], audioLeftInput, BLOCK_SIZE * sizeof(float));
        memcpy(surgeStorage->audio_in_nonOS[1], audioRightInput, BLOCK_SIZE * sizeof(float));
    }
};

TEST_CASE("Storage Starts With Silent Audio Inputs", "[fx]")
{
    // dirty memory, so that anything the constructor leaves alone shows up
    std::vector<unsigned char> memory(sizeof(SurgeStorage) + alignof(SurgeStorage), 0x3F);
    void *place = memory.data();
    auto space = memory.size();
    REQUIRE(std::align(alignof(SurgeStorage), sizeof(SurgeStorage), place, space));

    auto config = SurgeStorage::SurgeStorageConfig::fromDataPath("");
    config.createUserDirectory = false;
    config.scanWavetableAndPatches = false;
    auto *storage = ::new (place) SurgeStorage(config);

    float loudest = 0.f;
    for (int c = 0; c < 2; ++c)
    {
        for (int s = 0; s < BLOCK_SIZE_OS; ++s)
            loudest = std::max(loudest, std::fabs(storage->audio_in[c][s]));
        for (int s = 0; s < BLOCK_SIZE; ++s)
            loudest = std::max(loudest, std::fabs(storage->audio_in_nonOS[c][s]));
    }
    storage->~SurgeStorage();
    REQUIRE(loudest == 0.f);
}

TEST_CASE("Audio Input Effect", "[fx]")
{

    std::map<int, std::vector<int>> slots{
        {AudioInputEffect::a_insert_slot, {fxslot_ains1, fxslot_ains2, fxslot_ains3, fxslot_ains4}},
        {AudioInputEffect::b_insert_slot, {fxslot_bins1, fxslot_bins2, fxslot_bins3, fxslot_bins4}},
        {AudioInputEffect::send_slot, {fxslot_send1, fxslot_send2, fxslot_send3, fxslot_send4}},
        {AudioInputEffect::global_slot,
         {fxslot_global1, fxslot_global2, fxslot_global3, fxslot_global4}},
    };

    std::vector<InParamsGroup> inParamsGroups{
        {
            AudioInputEffect::a_insert_slot,
            "A Insert",
            {0.1f, 0.1f, 0.1f, 0.1f},     // leftEffectInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // rightEffectInput (half of leftEffectInput)
            {0.2f, 0.2f, 0.2f, 0.2f},     // sceneALeftInput
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneARightInput (half of sceneALeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneBLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // sceneBRightInput (half of sceneBLeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // audioLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // audioRightInput (half of audioLeftInput)
            {
                {"Stereo Output",
                 {{AudioInputEffect::in_output_mix, 1.0f},
                  {AudioInputEffect::in_output_width, 1.0f}},
                 {
                     // ExpectedOutput
                     {0.3f, 0.3f, 0.3f,
                      0.3f}, // expectedLeftOutput (sum of
                             // leftEffectInput, sceneBLeftInput, and audioLeftInput)
                     {0.15f, 0.15f, 0.15f, 0.15f}, // expectedRightOutput (sum of
                                                   // rightEffectInput,
                                                   // sceneBRightInput, and audioRightInput)
                 }},
                {"Switching Left And Right",
                 {{AudioInputEffect::in_output_mix, 1.0f},
                  {AudioInputEffect::in_output_width, -1.0f}},
                 {
                     // ExpectedOutput
                     {0.15f, 0.15f, 0.15f, 0.15f}, // expectedRightOutput (sum of
                                                   // rightEffectInput,
                                                   // sceneBRightInput, and audioRightInput)
                     {0.3f, 0.3f, 0.3f,
                      0.3f}, // expectedLeftOutput (sum of
                             // leftEffectInput, sceneBLeftInput, and audioLeftInput)

                 }},
                {"Mono Output",
                 {
                     {AudioInputEffect::in_output_mix, 1.0f},
                     {AudioInputEffect::in_output_width, 0.0f} // mono
                 },
                 {
                     // ExpectedOutput
                     {0.225f, 0.225f, 0.225f,
                      0.225f}, // expectedLeftOutput (sum of
                               // leftEffectInput, sceneBLeftInput, and audioLeftInput)
                     {0.225f, 0.225f, 0.225f, 0.225f}, // expectedRightOutput (sum of
                                                       // rightEffectInput,
                                                       // sceneBRightInput, and audioRightInput)
                 }},
                {"Only Dry Signal, Width = 1",
                 {
                     {AudioInputEffect::in_output_mix, 0.0f},
                     {AudioInputEffect::in_output_width, 1.0f} // stereo
                 },
                 {
                     // ExpectedOutput stays attached
                     {0.1f, 0.1f, 0.1f, 0.1f}, //
                     {0.05f, 0.05f, 0.05f, 0.05f},
                 }

                },
                {"Only Dry Signal, Width = 0",
                 {
                     {AudioInputEffect::in_output_mix, 0.0f},
                     {AudioInputEffect::in_output_width, 0.0f} // stereo
                 },
                 {
                     // ExpectedOutput stays attached
                     {0.1f, 0.1f, 0.1f, 0.1f}, //
                     {0.05f, 0.05f, 0.05f, 0.05f},
                 }

                },
            },

        },
        {
            AudioInputEffect::b_insert_slot,
            "B Insert",
            {0.1f, 0.1f, 0.1f, 0.1f},     // leftEffectInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // rightEffectInput (half of leftEffectInput)
            {0.2f, 0.2f, 0.2f, 0.2f},     // sceneALeftInput
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneARightInput (half of sceneALeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneBLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // sceneBRightInput (half of sceneBLeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // audioLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // audioRightInput (half of audioLeftInput)
            {{"Stereo Output",
              {{AudioInputEffect::in_output_mix, 1.0f}, {AudioInputEffect::in_output_width, 1.0f}},
              {
                  {0.4f, 0.4f, 0.4f, 0.4f}, // expectedLeftOutput (sum of leftEffectInput,
                                            //  sceneALeftInput, and audioLeftInput)
                  {0.2f, 0.2f, 0.2f, 0.2f}, // expectedRightOutput (sum of rightEffectInput,
                                            // sceneARightInput, and audioRightInput)
              }}},
        },

        {
            AudioInputEffect::send_slot,
            "Send",
            {0.1f, 0.1f, 0.1f, 0.1f},     // leftEffectInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // rightEffectInput (half of leftEffectInput)
            {0.2f, 0.2f, 0.2f, 0.2f},     // sceneALeftInput
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneARightInput (half of sceneALeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneBLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // sceneBRightInput (half of sceneBLeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // audioLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // audioRightInput (half of audioLeftInput)
            {{"Stereo Output",
              {{AudioInputEffect::in_output_mix, 1.0f}, {AudioInputEffect::in_output_width, 1.0f}},
              {
                  // ExpectedOutput
                  {0.2f, 0.2f, 0.2f,
                   0.2f}, // expectedLeftOutput (sum of leftEffectInput and audioLeftInput)
                  {0.1f, 0.1f, 0.1f, 0.1f}, // expectedRightOutput (sum of rightEffectInput and
                                            // audioRightInput)
              }}},
        },
        {
            AudioInputEffect::global_slot,
            "Global",
            {0.1f, 0.1f, 0.1f, 0.1f},     // leftEffectInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // rightEffectInput (half of leftEffectInput)
            {0.2f, 0.2f, 0.2f, 0.2f},     // sceneALeftInput
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneARightInput (half of sceneALeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // sceneBLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // sceneBRightInput (half of sceneBLeftInput)
            {0.1f, 0.1f, 0.1f, 0.1f},     // audioLeftInput
            {0.05f, 0.05f, 0.05f, 0.05f}, // audioRightInput (half of audioLeftInput)
            {{"Stereo Output",
              {{AudioInputEffect::in_output_mix, 1.0f}, {AudioInputEffect::in_output_width, 1.0f}},
              {
                  // ExpectedOutput
                  {0.2f, 0.2f, 0.2f,
                   0.2f}, // expectedLeftOutput (sum of leftEffectInput and audioLeftInput)
                  {0.1f, 0.1f, 0.1f, 0.1f}, // expectedRightOutput (sum of rightEffectInput and
                                            // audioRightInput)
              }}},
        },

    };
    std::vector<InParamsGroup> panningTestCases = {
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, Default Params",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBLeftInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Result Should Be Unchanged",
              {
                  {AudioInputEffect::in_scene_input_channel, 0.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 0.0f},
              },
              {
                  // ExpectedOutput
                  {0.4f, 0.2f, 0.4f,
                   0.2f}, // expectedLeftOutput (sum of leftEffectInput and audioLeftInput)
                  {0.2f, 0.4f, 0.2f,
                   0.4f}, // expectedRightOutput (sum of rightEffectInput and audioRightInput)
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_channel = -1",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBLeftInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Only Left Channel Should Be Accepted",
              {
                  {AudioInputEffect::in_scene_input_channel, -1.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 0.0f},
              },
              {
                  // ExpectedOutput
                  {0.4f, 0.2f, 0.4f, 0.2f}, // expectedLeftOutput
                  {0.0f, 0.0f, 0.0f, 0.0f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_channel = 0.25",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBLeftInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Accepts 50% Left Channel, 100% Right Channel",
              {
                  {AudioInputEffect::in_scene_input_channel, 0.25f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 0.0f},
              },
              {
                  // ExpectedOutput
                  {0.3f, 0.15f, 0.3f, 0.15f}, // expectedLeftOutput
                  {0.2f, 0.4f, 0.2f, 0.4f},   // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_channel = -0.50",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBLeftInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Accepts 100% Left Channel, 50% Right Channel",
              {
                  {AudioInputEffect::in_scene_input_channel, -0.50f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 0.0f},
              },
              {
                  // ExpectedOutput
                  {0.4f, 0.2f, 0.4f, 0.2f}, // expectedLeftOutput
                  {0.1f, 0.2f, 0.1f, 0.2f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_channel = -0.50, Input "
            "Level = -5.995",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBLeftInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Accepts 100% Left Channel, 50% Right Channel, 50% Input Level",
              {
                  {AudioInputEffect::in_scene_input_channel, -0.50f},
                  {AudioInputEffect::in_scene_input_level, -5.995f},
                  {AudioInputEffect::in_scene_input_pan, 0.0f},
              },
              {
                  // ExpectedOutput
                  {0.2f, 0.1f, 0.2f, 0.1f},   // expectedLeftOutput
                  {0.05f, 0.1f, 0.05f, 0.1f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_pan = -1.0",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBRightInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Channels Should Move to Left",
              {
                  {AudioInputEffect::in_scene_input_channel, 0.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, -1.0f},
              },
              {
                  // ExpectedOutput
                  {0.6f, 0.6f, 0.6f, 0.6f}, // expectedLeftOutput
                  {0.0f, 0.0f, 0.0f, 0.0f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_pan = 1.0",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBRightInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Channels Should Move to Right",
              {
                  {AudioInputEffect::in_scene_input_channel, 0.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 1.0f},
              },
              {
                  // ExpectedOutput
                  {0.0f, 0.0f, 0.0f, 0.0f}, // expectedLeftOutput
                  {0.6f, 0.6f, 0.6f, 0.6f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_pan = 0.5",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARight Input
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBRightInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Channels Should Move to 50% Right",
              {
                  {AudioInputEffect::in_scene_input_channel, 0.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 0.5f},
              },
              {
                  // ExpectedOutput
                  {0.2f, 0.1f, 0.2f, 0.1f}, // expectedLeftOutput
                  {0.4f, 0.5f, 0.4f, 0.5f}, // expectedRightOutput
              }}},
        },
        {
            AudioInputEffect::a_insert_slot,
            "Apply Pan to Audio Input, in_scene_input_channel = -1, "
            "in_scene_input_pan = 1.0",
            {0.0f}, // leftEffectInput
            {0.0f}, // rightEffectInput
            {},
            {}, // sceneALeftInput and sceneARightInput
            {
                0.4f,
                0.2f,
                0.4f,
                0.2f,
            }, // sceneBLeftInput
            {
                0.2f,
                0.4f,
                0.2f,
                0.4f,
            }, // sceneBRightInput
            {},
            {}, // audioLeftInput and audioRightInput
            {{"Left Channels Should Move to Right, Right Channel Should Be Deleted",
              {
                  {AudioInputEffect::in_scene_input_channel, -1.0f},
                  {AudioInputEffect::in_scene_input_level, 0.0f},
                  {AudioInputEffect::in_scene_input_pan, 1.0f},
              },
              {
                  // ExpectedOutput
                  {0.0f, 0.0f, 0.0f, 0.0f}, // expectedLeftOutput
                  {0.4f, 0.2f, 0.4f, 0.2f}, // expectedRightOutput
              }}},
        },

    };
    for (InParamsGroup &panningTestCase : panningTestCases)
    {
        /// ==================== Test with audio input from scene B ====================
        std::string testGroup = panningTestCase.testGroup;
        panningTestCase.testGroup = testGroup + " (audio input from scene B)";
        inParamsGroups.push_back(panningTestCase);

        /// ==================== Test with audio input from scene A ====================
        panningTestCase.slot = AudioInputEffect::b_insert_slot;
        memcpy(panningTestCase.sceneALeftInput, panningTestCase.sceneBLeftInput,
               BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.sceneARightInput, panningTestCase.sceneBRightInput,
               BLOCK_SIZE * sizeof(float));
        panningTestCase.testGroup = testGroup + " (audio input from scene A)";
        inParamsGroups.push_back(panningTestCase);

        /// ==================== Test with audio input from a mic ====================
        panningTestCase.testGroup = testGroup + " (audio input is from a mic)";
        panningTestCase.slot = AudioInputEffect::a_insert_slot;
        memcpy(panningTestCase.audioLeftInput, panningTestCase.sceneBLeftInput,
               BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.audioRightInput, panningTestCase.sceneBRightInput,
               BLOCK_SIZE * sizeof(float));
        panningTestCase.expectedOutput[0].controlParams[0].param =
            AudioInputEffect::in_audio_input_channel;
        panningTestCase.expectedOutput[0].controlParams[1].param =
            AudioInputEffect::in_audio_input_level;
        panningTestCase.expectedOutput[0].controlParams[2].param =
            AudioInputEffect::in_audio_input_pan;
        float zeros[BLOCK_SIZE]{0.0f};
        memcpy(panningTestCase.sceneALeftInput, zeros, BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.sceneARightInput, zeros, BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.sceneBLeftInput, zeros, BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.sceneBRightInput, zeros, BLOCK_SIZE * sizeof(float));
        inParamsGroups.push_back(panningTestCase);

        /// ==================== Test with audio effect input  ====================
        panningTestCase.testGroup = testGroup + " (audio input is from an audio effect)";
        panningTestCase.slot = AudioInputEffect::a_insert_slot;
        memcpy(panningTestCase.leftEffectInput, panningTestCase.audioLeftInput,
               BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.rightEffectInput, panningTestCase.audioRightInput,
               BLOCK_SIZE * sizeof(float));
        panningTestCase.expectedOutput[0].controlParams[0].param =
            AudioInputEffect::in_effect_input_channel;
        panningTestCase.expectedOutput[0].controlParams[1].param =
            AudioInputEffect::in_effect_input_level;
        panningTestCase.expectedOutput[0].controlParams[2].param =
            AudioInputEffect::in_effect_input_pan;
        memcpy(panningTestCase.audioLeftInput, zeros, BLOCK_SIZE * sizeof(float));
        memcpy(panningTestCase.audioRightInput, zeros, BLOCK_SIZE * sizeof(float));

        inParamsGroups.push_back(panningTestCase);
    }

    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);
    SurgeStorage *surgeStorage = &surge->storage;

    for (InParamsGroup &inParamsGroup : inParamsGroups)
    {
        SECTION(inParamsGroup.testGroup)
        {
            for (int slot : slots[inParamsGroup.slot])
            {
                Surge::Test::setFX(surge, slot, fxt_audio_input);
                FxStorage *fxStorage = &surgeStorage->getPatch().fx[slot];
                fxStorage->p[AudioInputEffect::in_audio_input_channel].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_audio_input_level].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_audio_input_pan].val.f = 0.0f;

                fxStorage->p[AudioInputEffect::in_scene_input_channel].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_scene_input_level].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_scene_input_pan].val.f = 0.0f;

                fxStorage->p[AudioInputEffect::in_effect_input_channel].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_effect_input_level].val.f = 0.0f;
                fxStorage->p[AudioInputEffect::in_effect_input_pan].val.f = 0.0f;

                fxStorage->p[AudioInputEffect::in_output_width].val.f = 1.0f;
                fxStorage->p[AudioInputEffect::in_output_mix].val.f = 1.0f;
                REQUIRE(fxStorage->type.val.i == fxt_audio_input);

                for (SubTestCase &subTestCase : inParamsGroup.expectedOutput)
                {
                    SECTION(inParamsGroup.testGroup + ", slot " + std::to_string(slot) + ", " +
                            subTestCase.name)
                    {
                        ExpectedOutput &expectedOutput = subTestCase.expectedOutput;
                        for (ControlParam &controlParam : subTestCase.controlParams)
                        {
                            fxStorage->p[controlParam.param].val.f = controlParam.value;
                        }
                        inParamsGroup.fillWithData(surgeStorage);

                        // This call simulated loading the modulation stack from surge->process
                        // while still allowing direct fx->process to work
                        surge->storage.getPatch().copy_globaldata(
                            surge->storage.getPatch().globaldata);

                        surge->fx[slot]->init();
                        surge->fx[slot]->process(inParamsGroup.leftEffectInput,
                                                 inParamsGroup.rightEffectInput);

                        for (int i = 0; i < 4; ++i)
                        {
                            REQUIRE(inParamsGroup.leftEffectInput[i] ==
                                    Approx(expectedOutput.expectedLeftOutput[i]).margin(0.001));
                            REQUIRE(expectedOutput.expectedRightOutput[i] ==
                                    Approx(expectedOutput.expectedRightOutput[i]).margin(0.001));
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("Distortion Digital Waveshaper Does Not Diverge", "[fx]")
{
    // Regression test for the distortion effect blowing up when:
    // 1. The DIGITAL waveshaper is selected (it maps near-zero input to non-zero output)
    // 2. Drive is very low (making the drive^-1 scaling factor enormous)
    // 3. Feedback is large and negative
    //
    // The bug: drive.multiply_2_blocks scales the input down by a small drive factor,
    // then for SSE shapers the code scales back up by dInv = 1/drive (huge for low drive).
    // DIGITAL's non-zero output at zero input, multiplied through this large dInv, combined
    // with strong negative feedback causes the feedback state L,R to diverge to ~1e7.
    //
    // Both sections below should pass after the fix. They will FAIL with the current code.

    SECTION("Trance Pluck Patch Does Not Blow Out")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();

        auto patchPath = fs::path{"resources/data/patches_3rdparty"} / "Damon Armani" / "Plucks" /
                         "Trance Pluck.fxp";
        INFO("Patch path: " << path_to_string(patchPath));
        REQUIRE(fs::exists(patchPath));
        surge->loadPatchByPath(path_to_string(patchPath).c_str(), -1, "Damon Armani");

        for (int i = 0; i < 10; ++i)
            surge->process();

        surge->playNote(0, 60, 100, 0);

        float maxOut = 0.f;
        for (int i = 0; i < 500; ++i)
        {
            surge->process();
            for (int s = 0; s < BLOCK_SIZE; ++s)
            {
                maxOut = std::max(maxOut, std::fabs(surge->output[0][s]));
                maxOut = std::max(maxOut, std::fabs(surge->output[1][s]));
            }
            std::cout << "block " << i << " maxout = " << maxOut << std::endl;
        }

        // Normal audio output should be well under 10; divergence reaches ~1e7
        INFO("Max output amplitude: " << maxOut);
        REQUIRE(maxOut < 7.9f);
    }

    SECTION("Manual Config: Digital Waveshaper, Low Drive, Negative Feedback")
    {
        // Same conditions replicated programmatically so the test works without
        // the 3rd-party patch file.
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();

        Surge::Test::setFX(surge, 0, fxt_distortion);

        auto &fxp = surge->storage.getPatch().fx[0];

        // DIGITAL is index 4 in FXWaveShapers (wst_soft=0, wst_hard=1, wst_asym=2,
        // wst_sine=3, wst_digital=4)
        auto *modelParam = &fxp.p[DistortionEffect::dist_model];
        surge->setParameter01(surge->idForParameter(modelParam),
                              4.f / (modelParam->val_max.i - modelParam->val_min.i), false);

        // Drive at minimum (-24 dB) so dInv = 1/drive is very large
        auto *driveParam = &fxp.p[DistortionEffect::dist_drive];
        surge->setParameter01(surge->idForParameter(driveParam), 0.0f, false);

        // Large negative feedback: -0.9 maps to 01-value = (-0.9 - (-1)) / (1 - (-1)) = 0.05
        auto *fbParam = &fxp.p[DistortionEffect::dist_feedback];
        surge->setParameter01(surge->idForParameter(fbParam), 0.05f, false);

        for (int i = 0; i < 20; ++i)
            surge->process();

        surge->playNote(0, 60, 100, 0);

        float maxOut = 0.f;
        for (int i = 0; i < 500; ++i)
        {
            surge->process();
            for (int s = 0; s < BLOCK_SIZE; ++s)
            {
                maxOut = std::max(maxOut, std::fabs(surge->output[0][s]));
                maxOut = std::max(maxOut, std::fabs(surge->output[1][s]));
                std::cout << "SO " << surge->output[0][s] << " " << surge->output[1][s]
                          << std::endl;
            }
        }

        // Normal output should stay well under 10; divergence reaches ~1e7
        INFO("Max output amplitude: " << maxOut);
        REQUIRE(maxOut < 7.9f);
    }
}

TEST_CASE("Neuron Modulation Is Smooth Across Blocks", "[fx]")
{
    using chowdsp::NeuronEffect;
    auto surge = Surge::Headless::createSurge(48000);
    REQUIRE(surge);
    Surge::Test::setFX(surge, 0, fxt_neuron);

    auto &patch = surge->storage.getPatch();
    auto *p = patch.fx[0].p;
    p[NeuronEffect::neuron_comb_freq].val.f = -12.f;
    p[NeuronEffect::neuron_lfo_wave].val.i = 0; // Sine
    p[NeuronEffect::neuron_lfo_rate].val.f = 5.f;
    p[NeuronEffect::neuron_lfo_depth].val.f = 0.25f;
    patch.copy_globaldata(patch.globaldata);

    // Add up how sharply the output bends at each position in the block. If the modulation
    // jumps between blocks, one position stands out.
    double bend[BLOCK_SIZE]{}, total = 0;
    float before = 0, last = 0;
    float L alignas(16)[BLOCK_SIZE], R alignas(16)[BLOCK_SIZE];
    for (int b = 0; b < 1000; ++b)
    {
        for (int s = 0; s < BLOCK_SIZE; ++s)
            L[s] = R[s] = 0.25f * std::sin(0.05f * (b * BLOCK_SIZE + s));
        surge->fx[0]->process(L, R);
        for (int s = 0; s < BLOCK_SIZE; ++s)
        {
            if (b >= 100)
            {
                auto amount = std::fabs(L[s] - 2 * last + before);
                bend[s] += amount;
                total += amount;
            }
            before = last;
            last = L[s];
        }
    }
    auto sharpest = *std::max_element(bend, bend + BLOCK_SIZE) * BLOCK_SIZE / total;
    INFO("The sharpest position bends " << sharpest << " times the average");
    REQUIRE(total > 0);
    REQUIRE(sharpest < 1.5);
}

TEST_CASE("Stopping Sound Clears Poisoned FX State", "[fx]") // See issue 8240
{
    // A single non-finite sample that reaches an effect's internal state must not survive
    // stopSound(). Otherwise it recirculates forever, and the output hard clipper turns it
    // into a sustained full scale signal that no volume control can attenuate.
    for (int t = fxt_off + 1; t < n_fx_types; ++t)
    {
        DYNAMIC_SECTION("FX " << t << " " << fx_type_names[t])
        {
            auto surge = Surge::Headless::createSurge(48000);
            REQUIRE(surge);

            Surge::Test::setFX(surge, 0, (fx_type)t);
            REQUIRE(surge->fx[0]);

            float L alignas(16)[BLOCK_SIZE], R alignas(16)[BLOCK_SIZE];

            std::fill(L, L + BLOCK_SIZE, std::numeric_limits<float>::quiet_NaN());
            std::fill(R, R + BLOCK_SIZE, std::numeric_limits<float>::quiet_NaN());
            surge->fx[0]->process(L, R);

            surge->stopSound();

            for (int b = 0; b < 100; ++b)
            {
                std::fill(L, L + BLOCK_SIZE, 0.f);
                std::fill(R, R + BLOCK_SIZE, 0.f);
                surge->fx[0]->process(L, R);

                INFO("Block " << b);
                for (int s = 0; s < BLOCK_SIZE; ++s)
                {
                    REQUIRE(std::isfinite(L[s]));
                    REQUIRE(std::isfinite(R[s]));
                }
            }
        }
    }
}

TEST_CASE("Combulator And Resonator Are Silent After A Reset", "[fx]")
{
    auto type = GENERATE(fxt_combulator, fxt_resonator);
    INFO("FX " << fx_type_names[type]);

    auto surge = Surge::Headless::createSurge(48000);
    REQUIRE(surge);
    Surge::Test::setFX(surge, 0, type);

    float L alignas(16)[BLOCK_SIZE], R alignas(16)[BLOCK_SIZE];
    float peak = 0.f;

    for (int b = 0; b < 500; ++b)
    {
        for (int s = 0; s < BLOCK_SIZE; ++s)
            L[s] = R[s] = 0.5f * std::sin(0.01f * (b * BLOCK_SIZE + s));
        surge->fx[0]->process(L, R);
        for (int s = 0; s < BLOCK_SIZE; ++s)
            peak = std::max({peak, std::fabs(L[s]), std::fabs(R[s])});
    }
    REQUIRE(peak > 0.01f);

    surge->fx[0]->suspend();

    peak = 0.f;
    for (int b = 0; b < 100; ++b)
    {
        std::fill(L, L + BLOCK_SIZE, 0.f);
        std::fill(R, R + BLOCK_SIZE, 0.f);
        surge->fx[0]->process(L, R);
        for (int s = 0; s < BLOCK_SIZE; ++s)
            peak = std::max({peak, std::fabs(L[s]), std::fabs(R[s])});
    }
    INFO("Peak after the reset " << peak);
    REQUIRE(peak < 1e-6f);
}

TEST_CASE("Ensemble Is Silent After A Reset", "[fx]")
{
    auto stages = GENERATE(BBDEnsembleEffect::ens_sinc, BBDEnsembleEffect::ens_128,
                           BBDEnsembleEffect::ens_256, BBDEnsembleEffect::ens_512,
                           BBDEnsembleEffect::ens_1024, BBDEnsembleEffect::ens_2048,
                           BBDEnsembleEffect::ens_4096);
    auto saturation = GENERATE(0.f, 1.f);
    INFO("Delay type " << stages << " with saturation " << saturation);

    auto surge = Surge::Headless::createSurge(48000);
    REQUIRE(surge);
    Surge::Test::setFX(surge, 0, fxt_ensemble);
    auto &fx = surge->storage.getPatch().fx[0];
    fx.p[BBDEnsembleEffect::ens_delay_type].val.i = stages;
    fx.p[BBDEnsembleEffect::ens_delay_sat].val.f = saturation;
    surge->process();

    auto peakOver = [&](int blocks, float amplitude) {
        float L alignas(16)[BLOCK_SIZE], R alignas(16)[BLOCK_SIZE];
        float peak = 0.f;

        for (int b = 0; b < blocks; ++b)
        {
            for (int s = 0; s < BLOCK_SIZE; ++s)
                L[s] = R[s] = amplitude * std::sin(0.05f * (b * BLOCK_SIZE + s));
            surge->fx[0]->process(L, R);

            for (int s = 0; s < BLOCK_SIZE; ++s)
                peak = std::max({peak, std::fabs(L[s]), std::fabs(R[s])});
        }
        return peak;
    };

    auto idle = peakOver(1000, 0.f);
    REQUIRE(peakOver(1000, 0.5f) > 0.01f);

    surge->fx[0]->suspend();

    auto after = peakOver(1000, 0.f);
    INFO("Peak when idle " << idle << ", after the reset " << after);
    REQUIRE(after < idle + 1e-6f);
}

TEST_CASE("Ensemble Survives A Sample Rate Reset", "[fx]") // See issue 8211
{
    auto stages = GENERATE(BBDEnsembleEffect::ens_sinc, BBDEnsembleEffect::ens_128,
                           BBDEnsembleEffect::ens_256, BBDEnsembleEffect::ens_512,
                           BBDEnsembleEffect::ens_1024, BBDEnsembleEffect::ens_2048,
                           BBDEnsembleEffect::ens_4096);
    auto sampleRate = GENERATE(44100, 48000, 96000);
    INFO("Delay type " << stages << " at " << sampleRate);

    auto surge = Surge::Headless::createSurge(48000);
    REQUIRE(surge);
    Surge::Test::setFX(surge, 0, fxt_ensemble);
    surge->storage.getPatch().fx[0].p[BBDEnsembleEffect::ens_delay_type].val.i = stages;
    surge->process();

    bool finite = true;
    auto peakOver = [&](int blocks) {
        float L alignas(16)[BLOCK_SIZE], R alignas(16)[BLOCK_SIZE];
        float peak = 0.f;

        for (int b = 0; b < blocks; ++b)
        {
            for (int s = 0; s < BLOCK_SIZE; ++s)
                L[s] = R[s] = 0.5f * std::sin(0.05f * (b * BLOCK_SIZE + s));
            surge->fx[0]->process(L, R);

            for (int s = 0; s < BLOCK_SIZE; ++s)
            {
                finite = finite && std::isfinite(L[s]) && std::isfinite(R[s]);
                peak = std::max({peak, std::fabs(L[s]), std::fabs(R[s])});
            }
        }
        return peak;
    };

    auto before = peakOver(1000);
    REQUIRE(before > 0.01f);

    surge->setSamplerate(sampleRate);

    auto after = peakOver(1000);
    INFO("Peak before the reset " << before << ", after " << after);
    REQUIRE(finite);
    REQUIRE(after > 0.01f);
    REQUIRE(after < 1.5f * before);
}

namespace
{
struct DelayLineModeProbe
{
    int lineModeLeft{0};
    int lineModeRight{0};
    bool linkRight{false};
    float startSeconds{0.1f};
    float endSeconds{0.2f};
    float modRate{0.f};
    float modDepth{0.f};
    int channel{0};

    static constexpr int sampleRate{44100};

    std::shared_ptr<SurgeSynthesizer> makeDelay() const
    {
        auto surge = Surge::Headless::createSurge(sampleRate);
        REQUIRE(surge);

        Surge::Test::setFX(surge, 0, fxt_delay);

        auto &patch = surge->storage.getPatch();
        auto *fx = &(patch.fx[0]);

        fx->p[DelayEffect::dly_time_left].val.f = std::log2(startSeconds);
        fx->p[DelayEffect::dly_time_right].val.f = std::log2(startSeconds);
        fx->p[DelayEffect::dly_time_right].deactivated = linkRight;
        fx->p[DelayEffect::dly_time_left].deform_type = lineModeLeft;
        fx->p[DelayEffect::dly_time_right].deform_type = lineModeRight;
        fx->p[DelayEffect::dly_feedback].val.f = 0.f;
        fx->p[DelayEffect::dly_crossfeed].val.f = 0.f;
        fx->p[DelayEffect::dly_mod_rate].val.f = modRate;
        fx->p[DelayEffect::dly_mod_depth].val.f = modDepth;
        fx->p[DelayEffect::dly_input_channel].val.f = 0.f;
        fx->p[DelayEffect::dly_mix].val.f = 1.f;
        fx->p[DelayEffect::dly_width].val.f = 0.f;
        fx->p[DelayEffect::dly_lowcut].deactivated = true;
        fx->p[DelayEffect::dly_highcut].deactivated = true;

        patch.copy_globaldata(patch.globaldata);
        surge->fx[0]->init();

        return surge;
    }

    /*
     * Render an impulse through a 100% wet, feedback free Dual Delay whose delay time
     * changes from startSeconds to endSeconds in the same block the impulse arrives in,
     * and report the sample index at which the delayed impulse comes back out.
     */
    int impulseReturnIndex() const
    {
        auto surge = makeDelay();
        auto &patch = surge->storage.getPatch();
        auto *fx = &(patch.fx[0]);

        float dataL alignas(16)[BLOCK_SIZE], dataR alignas(16)[BLOCK_SIZE];

        auto runBlock = [&](bool impulse) {
            std::fill(dataL, dataL + BLOCK_SIZE, 0.f);
            std::fill(dataR, dataR + BLOCK_SIZE, 0.f);

            if (impulse)
            {
                dataL[0] = 1.f;
                dataR[0] = 1.f;
            }

            surge->fx[0]->process(dataL, dataR);
        };

        for (int b = 0; b < 100; ++b)
        {
            runBlock(false);
        }

        fx->p[DelayEffect::dly_time_left].val.f = std::log2(endSeconds);
        fx->p[DelayEffect::dly_time_right].val.f = std::log2(endSeconds);
        patch.copy_globaldata(patch.globaldata);

        int peakIndex = -1;
        float peakValue = 0.f;

        for (int b = 0, n = 0; b < sampleRate / BLOCK_SIZE; ++b)
        {
            runBlock(b == 0);

            for (int k = 0; k < BLOCK_SIZE; ++k, ++n)
            {
                auto v = std::fabs(channel == 0 ? dataL[k] : dataR[k]);

                if (v > peakValue)
                {
                    peakValue = v;
                    peakIndex = n;
                }
            }
        }

        INFO("Delayed impulse peaked at " << peakValue);
        REQUIRE(peakValue > 0.05f);

        return peakIndex;
    }

    /*
     * Feed a steady sine through the same delay and report the largest sample to sample
     * step in the output, once while the delay time is held and once across the change
     * from startSeconds to endSeconds. A tap that is repositioned without a crossfade
     * splices two unrelated phases of the sine together, which shows up here as a step
     * far larger than the sine's own slope.
     */
    std::pair<float, float> sineStepDiscontinuity() const
    {
        auto surge = makeDelay();
        auto &patch = surge->storage.getPatch();
        auto *fx = &(patch.fx[0]);

        // deliberately not a whole number of cycles per delay time, so that the two taps
        // are out of phase with each other
        constexpr double twoPi{6.283185307179586};
        const double dPhase = twoPi * 437.0 / sampleRate;
        double phase = 0.0;

        float dataL alignas(16)[BLOCK_SIZE], dataR alignas(16)[BLOCK_SIZE];
        float previous = 0.f;
        bool havePrevious = false;

        auto runBlock = [&](float *maxDelta) {
            for (int k = 0; k < BLOCK_SIZE; ++k)
            {
                dataL[k] = (float)std::sin(phase);
                dataR[k] = dataL[k];
                phase += dPhase;
            }

            surge->fx[0]->process(dataL, dataR);

            for (int k = 0; k < BLOCK_SIZE; ++k)
            {
                if (havePrevious && maxDelta)
                {
                    *maxDelta = std::max(*maxDelta, std::fabs(dataL[k] - previous));
                }

                previous = dataL[k];
                havePrevious = true;
            }
        };

        for (int b = 0; b < 400; ++b)
        {
            runBlock(nullptr);
        }

        float held = 0.f;

        for (int b = 0; b < 200; ++b)
        {
            runBlock(&held);
        }

        fx->p[DelayEffect::dly_time_left].val.f = std::log2(endSeconds);
        fx->p[DelayEffect::dly_time_right].val.f = std::log2(endSeconds);
        patch.copy_globaldata(patch.globaldata);

        float changing = 0.f;

        for (int b = 0; b < 200; ++b)
        {
            runBlock(&changing);
        }

        return {held, changing};
    }

    /*
     * A crossfade between two taps holding correlated material cannot be made
     * transparent: the taps can land in antiphase and cancel at the midpoint whatever
     * the fade length. So the thing Clean mode controls is how OFTEN it pays that cost.
     *
     * Sweep the delay time continuously the way host automation would, through a 100%
     * wet, feedback free delay carrying a steady tone, and count the resulting dropouts.
     * Each retime shows up as a dip in the tone's level; a delay that chases the
     * automation block by block produces one every fade length, which is what gets heard
     * as the time being chewed rather than swept.
     */
    int retimeEventsDuringSweep(float toneHz, float fromSeconds, float toSeconds,
                                float sweepSeconds) const
    {
        auto surge = makeDelay();
        auto &patch = surge->storage.getPatch();
        auto *fx = &(patch.fx[0]);

        constexpr double twoPi{6.283185307179586};
        const double dPhase = twoPi * toneHz / sampleRate;
        double phase = 0.0;

        float dataL alignas(16)[BLOCK_SIZE], dataR alignas(16)[BLOCK_SIZE];
        std::vector<float> captured;

        auto runBlock = [&](bool keep) {
            for (int k = 0; k < BLOCK_SIZE; ++k)
            {
                dataL[k] = (float)std::sin(phase);
                dataR[k] = dataL[k];
                phase += dPhase;
            }

            surge->fx[0]->process(dataL, dataR);

            if (keep)
            {
                captured.insert(captured.end(), dataL, dataL + BLOCK_SIZE);
            }
        };

        // fill the line and settle
        for (int b = 0; b < (int)(2.5 * sampleRate / BLOCK_SIZE); ++b)
        {
            runBlock(false);
        }

        auto blocks = (int)(sweepSeconds * sampleRate / BLOCK_SIZE);
        auto from = std::log2(fromSeconds), to = std::log2(toSeconds);

        for (int b = 0; b < blocks; ++b)
        {
            auto v = (float)(from + (to - from) * b / (double)blocks);

            fx->p[DelayEffect::dly_time_left].val.f = v;
            fx->p[DelayEffect::dly_time_right].val.f = v;
            patch.copy_globaldata(patch.globaldata);

            runBlock(true);
        }

        // level per period of the tone, so the tone's own ripple is averaged away
        auto frame = (int)std::round(sampleRate / toneHz);
        std::vector<float> level;

        for (size_t i = 0; i + frame <= captured.size(); i += frame)
        {
            double s = 0;

            for (int k = 0; k < frame; ++k)
            {
                s += (double)captured[i + k] * captured[i + k];
            }

            level.push_back((float)std::sqrt(s / frame));
        }

        REQUIRE(level.size() > 50);

        std::vector<float> sorted(level);
        std::sort(sorted.begin(), sorted.end());
        auto steady = sorted[sorted.size() * 3 / 4];
        auto threshold = steady * 0.7f; // about 3 dB down

        int events = 0;
        bool inDip = false;

        for (auto v : level)
        {
            if (v < threshold && !inDip)
            {
                ++events;
                inDip = true;
            }
            else if (v >= threshold)
            {
                inDip = false;
            }
        }

        return events;
    }
};
} // namespace

TEST_CASE("Dual Delay Line Modes", "[fx]")
{
    SECTION("Tape mode glides to the new delay time")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_tape;
        probe.lineModeRight = DelayEffect::dly_line_tape;

        auto idx = probe.impulseReturnIndex();

        INFO("Impulse returned at sample " << idx);
        // The tap is still gliding when the impulse catches up with it, so the impulse
        // comes back out well before the newly requested 0.2s
        REQUIRE(idx > 0.1 * DelayLineModeProbe::sampleRate);
        REQUIRE(idx < 0.2 * DelayLineModeProbe::sampleRate - 1000);
    }

    SECTION("Clean mode applies the new delay time immediately")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_clean;
        probe.lineModeRight = DelayEffect::dly_line_clean;

        auto idx = probe.impulseReturnIndex();

        INFO("Impulse returned at sample " << idx);
        REQUIRE(idx == Approx(0.2 * DelayLineModeProbe::sampleRate).margin(64));
    }

    SECTION("Clean mode crossfades to the new delay time rather than splicing")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_clean;
        probe.lineModeRight = DelayEffect::dly_line_clean;

        auto [held, changing] = probe.sineStepDiscontinuity();

        INFO("Largest output step was " << held << " while held and " << changing
                                        << " across the change");
        REQUIRE(changing < 3 * held);
    }

    SECTION("Clean mode keeps the mod LFO gliding so Rate and Depth still chorus")
    {
        DelayLineModeProbe unmodulated;
        unmodulated.lineModeLeft = DelayEffect::dly_line_clean;
        unmodulated.lineModeRight = DelayEffect::dly_line_clean;

        auto modulated = unmodulated;
        // a fast, deep vibrato, so the LFO never settles and every block asks the tap to
        // move by a meaningful amount
        modulated.modRate = 5.f;
        modulated.modDepth = 2.f;

        auto flat = unmodulated.sineStepDiscontinuity().first;
        auto chorused = modulated.sineStepDiscontinuity().first;

        INFO("Largest output step was " << flat << " unmodulated and " << chorused << " modulated");
        // pitch modulation raises the sine's own slope a little, but a tap that stepped
        // at block rate instead of gliding would be several times worse
        REQUIRE(chorused < 2 * flat);
    }

    SECTION("Clean mode retimes sparingly while the delay time is swept")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_clean;
        probe.lineModeRight = DelayEffect::dly_line_clean;
        probe.startSeconds = 1.f;

        auto events = probe.retimeEventsDuringSweep(250.f, 1.f, 0.05f, 2.f);

        INFO("Dropped out " << events << " times across the sweep");
        // only the retimes whose taps land near antiphase actually dip, so this counts
        // audible dropouts rather than retimes. Spacing them by half a lap of the line
        // measures 10 here, which is also what Replika's Modern mode measures on
        // comparable material; shortening the fade tenfold, so that retimes come ten
        // times as often, measures 50
        REQUIRE(events < 20);
    }

    SECTION("A linked Right channel follows the Left channel's line mode")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_clean;
        probe.lineModeRight = DelayEffect::dly_line_tape;
        probe.linkRight = true;
        probe.channel = 1;

        auto idx = probe.impulseReturnIndex();

        INFO("Impulse returned at sample " << idx);
        REQUIRE(idx == Approx(0.2 * DelayLineModeProbe::sampleRate).margin(64));
    }

    SECTION("An unlinked Right channel keeps its own line mode")
    {
        DelayLineModeProbe probe;
        probe.lineModeLeft = DelayEffect::dly_line_clean;
        probe.lineModeRight = DelayEffect::dly_line_tape;
        probe.linkRight = false;
        probe.channel = 1;

        auto idx = probe.impulseReturnIndex();

        INFO("Impulse returned at sample " << idx);
        REQUIRE(idx < 0.2 * DelayLineModeProbe::sampleRate - 1000);
    }
}

// surge xt effects restores a session through the same check a patch gets
TEST_CASE("Effect values restored from a session are bounded", "[fx][io]")
{
    SECTION("an effect type outside the effects")
    {
        auto surge = Surge::Headless::createSurge(48000);
        REQUIRE(surge);
        auto &type = surge->storage.getPatch().fx[0].type;

        for (int t : {9999, (int)n_fx_types, -5})
        {
            INFO("type " << t);
            type.val.i = t;
            type.sanitizeStreamedValue();
            REQUIRE(type.val.i >= 0);
            REQUIRE(type.val.i < n_fx_types);
        }
    }

    for (int t = fxt_off + 1; t < n_fx_types; ++t)
    {
        DYNAMIC_SECTION("values outside the parameters of FX " << t << " " << fx_type_names[t])
        {
            auto surge = Surge::Headless::createSurge(48000);
            REQUIRE(surge);
            Surge::Test::setFX(surge, 0, (fx_type)t);

            for (auto &p : surge->storage.getPatch().fx[0].p)
            {
                if (p.ctrltype == ct_none)
                {
                    continue;
                }

                INFO(p.get_storage_name());
                switch (p.valtype)
                {
                case vt_int:
                    p.val.i = std::numeric_limits<int>::max();
                    p.sanitizeStreamedValue();
                    REQUIRE(p.val.i == p.val_max.i);
                    p.val.i = std::numeric_limits<int>::min();
                    p.sanitizeStreamedValue();
                    REQUIRE(p.val.i == p.val_min.i);
                    break;
                case vt_bool:
                {
                    unsigned char raw = 254;
                    memcpy(&p.val.b, &raw, 1);
                    p.sanitizeStreamedValue();
                    memcpy(&raw, &p.val.b, 1);
                    REQUIRE(raw == 1);
                    break;
                }
                case vt_float:
                    p.val.f = std::numeric_limits<float>::quiet_NaN();
                    p.sanitizeStreamedValue();
                    REQUIRE(p.val.f == p.val_default.f);
                    break;
                }
            }
        }
    }
}
