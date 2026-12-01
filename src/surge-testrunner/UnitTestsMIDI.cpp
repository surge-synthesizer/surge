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
#include <chrono>

#include "HeadlessUtils.h"
#include "Player.h"

#include "catch2/catch_amalgamated.hpp"

#include "UnitTestUtilities.h"

using namespace Surge::Test;

TEST_CASE("Channel Split Routes on Channel", "[midi]")
{
    auto surge = std::shared_ptr<SurgeSynthesizer>(Surge::Headless::createSurge(44100));
    REQUIRE(surge);
    REQUIRE(surge->loadPatchByPath("resources/test-data/patches/ChannelSplit-Sin-2OctaveB.fxp", -1,
                                   "Test"));

    SECTION("Regular (non-MPE)")
    {
        surge->mpeEnabled = false;
        for (auto splitChan = 2; splitChan < 14; splitChan++)
        {
            auto smc = splitChan * 8;
            surge->storage.getPatch().splitpoint.val.i = smc;
            for (auto mc = 0; mc < 16; ++mc)
            {
                auto fr = frequencyForNote(surge, 69, 1, 0, mc);
                auto targetfr = mc <= splitChan ? 440 : 440 * 4;
                REQUIRE(fr == Approx(targetfr).margin(0.1));
            }
        }
    }

    SECTION("MPE Enabled")
    {
        surge->mpeEnabled = true;
        for (auto splitChan = 2; splitChan < 14; splitChan++)
        {
            auto smc = splitChan * 8;
            surge->storage.getPatch().splitpoint.val.i = smc;
            for (auto mc = 0; mc < 16; ++mc)
            {
                auto fr = frequencyForNote(surge, 69, 1, 0, mc);
                auto targetfr = mc <= splitChan ? 440 : 440 * 4;
                REQUIRE(fr == Approx(targetfr).margin(0.1));
            }
        }
    }
}

TEST_CASE("Duplicate Note Channel Management (Issue #3084)", "[midi]")
{
    SECTION("MPE Notes Quickly Off")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->mpeEnabled = true;
        for (int i = 0; i < 5; ++i)
            surge->process();
        surge->playNote(1, 60, 127, 0);
        surge->process();
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            REQUIRE(ct == 0);
            REQUIRE(v->state.channel == 1);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate);
            ct++;
        }

        surge->playNote(2, 60, 127, 0);
        surge->process();

        REQUIRE(surge->voices->size() == 2);
        int ch = 1;
        for (auto v : surge->voices[0])
        {
            REQUIRE(v->state.channel == ch);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate);
            ch++;
        }

        surge->releaseNote(2, 60, 0);
        surge->process();
        REQUIRE(surge->voices->size() == 2);
        ch = 1;
        for (auto v : surge->voices[0])
        {
            REQUIRE(v->state.channel == ch);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate == (ch == 1));
            ch++;
        }
    }

    SECTION("MPE Notes Absent Process")
    {
        // Basically the same test just without a call to process between key modifications
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->mpeEnabled = true;
        for (int i = 0; i < 5; ++i)
            surge->process();

        surge->playNote(1, 60, 127, 0);
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            REQUIRE(ct == 0);
            REQUIRE(v->state.channel == 1);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate);
            ct++;
        }

        surge->playNote(2, 60, 127, 0);

        REQUIRE(surge->voices->size() == 2);
        int ch = 1;
        for (auto v : surge->voices[0])
        {
            REQUIRE(v->state.channel == ch);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate);
            ch++;
        }

        surge->releaseNote(2, 60, 0);
        REQUIRE(surge->voices->size() == 2);
        ch = 1;
        for (auto v : surge->voices[0])
        {
            REQUIRE(v->state.channel == ch);
            REQUIRE(v->state.key == 60);
            REQUIRE(v->state.gate == (ch == 1));
            ch++;
        }
    }
}

TEST_CASE("Sustain Pedal And Mono", "[midi]") // #1459
{
    auto playingNoteCount = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };
    auto solePlayingNote = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        int res = -1;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
            {
                ct++;
                res = v->state.key;
            }
        }
        REQUIRE(ct == 1);
        return res;
    };
    SECTION("No Pedal Mono")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().scene[0].polymode.val.i = pm_mono;
        auto step = [surge]() {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        step();

        // Press 4 chromatic keys down
        for (int n = 60; n < 64; ++n)
        {
            surge->playNote(0, n, 120, 0);
            step();
            REQUIRE(solePlayingNote(surge) == n);

            for (int i = 0; i < 128; ++i)
            {
                int xp = (i >= 60 && i <= n) ? 120 : 0;
                REQUIRE(surge->channelState[0].keyState[i].keystate == xp);
            }
        }

        // And remove them in reverse order
        for (int n = 63; n >= 60; --n)
        {
            surge->releaseNote(0, n, 120);
            step();

            if (n == 60)
                REQUIRE(playingNoteCount(surge) == 0);
            else
                REQUIRE(solePlayingNote(surge) == n - 1);

            for (int i = 0; i < 128; ++i)
            {
                int xp = (i >= 60 && i < n) ? 120 : 0;
                REQUIRE(surge->channelState[0].keyState[i].keystate == xp);
            }
        }
    }

    SECTION("Release To Highest By Default")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().scene[0].polymode.val.i = pm_mono;
        surge->storage.getPatch().scene[0].monoVoicePriorityMode =
            NOTE_ON_LATEST_RETRIGGER_HIGHEST; // Legacy mode
        auto step = [surge]() {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        step();

        // In order play 60 66 64 65 62
        surge->playNote(0, 60, 120, 0);
        step();
        surge->playNote(0, 66, 120, 0);
        step();
        surge->playNote(0, 64, 120, 0);
        step();
        surge->playNote(0, 65, 120, 0);
        step();
        surge->playNote(0, 62, 120, 0);
        step();

        // So note 62 should be playing
        REQUIRE(solePlayingNote(surge) == 62);

        // Now release 64 and that should be unch
        surge->releaseNote(0, 64, 0);
        step();
        REQUIRE(solePlayingNote(surge) == 62);

        // And release 62 and 66 should play because we have highest note semantics
        surge->releaseNote(0, 62, 0);
        step();
        REQUIRE(solePlayingNote(surge) == 66);
    }

    SECTION("Pedal Holds Last Played")
    {
        auto step = [](auto surge) {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        auto testInSurge = [](auto kernel) {
            auto surge = Surge::Headless::createSurge(44100);
            REQUIRE(surge);
            surge->storage.monoPedalMode = HOLD_ALL_NOTES;
            surge->storage.getPatch().scene[0].polymode.val.i = pm_mono;
            kernel(surge);
        };

        int susp = 64;
        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Note On And Off");
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Pedal Before Note On And Off");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - use pedal play and release
            INFO("Single Pedal After Note On");
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Note Release With Note Held. This is the one Evil wants changed.");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60); // We want a mode where this is 48
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 48);
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Under Note Release With Note Held. This is the one Evil wants changed.");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60); // We want a mode where this is 48
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60); // and in that mode this would stay 48
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Under Note Release With Pedal On.");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });
    }

    SECTION("Pedal Mode Release")
    {
        auto step = [](auto surge) {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        auto testInSurge = [](auto kernel) {
            auto surge = Surge::Headless::createSurge(44100);
            REQUIRE(surge);
            surge->storage.monoPedalMode = RELEASE_IF_OTHERS_HELD;
            surge->storage.getPatch().scene[0].polymode.val.i = pm_mono;
            kernel(surge);
        };

        int susp = 64;
        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Note On And Off");
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Pedal Before Note On And Off");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - use pedal play and release
            INFO("Single Pedal After Note On");
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Note Release With Note Held");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 48); // This is the difference in modes
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 48);
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Under Note Release With Note Held");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 48);
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 48);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Under Note Release With Pedal On.");
            surge->playNote(0, 48, 127, 0);
            step(surge);
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 48, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(solePlayingNote(surge) == 60);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingNoteCount(surge) == 0);
        });
    }

    SECTION("Pedal Is Not A Trill Anchor") // #6620
    {
        auto step = [](auto surge) {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        auto testInSurge = [](MonoPedalMode pedalMode, auto kernel) {
            auto surge = Surge::Headless::createSurge(44100);
            REQUIRE(surge);
            surge->storage.monoPedalMode = pedalMode;
            surge->storage.getPatch().scene[0].polymode.val.i = pm_mono;
            kernel(surge);
        };

        // The bug (#6620): a note that is only being sustained by the pedal (its key is
        // no longer physically down) must not act as an anchor for note-off retriggering.
        // So after tapping a staccato note while the pedal holds an earlier note, releasing
        // that staccato note should leave the voice on the staccato note, not jump back to
        // the pedal-held note. Then lifting the pedal silences everything.
        SECTION("Staccato After Pedal-Held Note")
        {
            testInSurge(RELEASE_IF_OTHERS_HELD, [&](auto surge) {
                surge->playNote(0, 60, 120, 0);
                step(surge);
                surge->channelController(0, 64, 127);
                step(surge);
                // Physically release 60; the pedal keeps it sounding.
                surge->releaseNote(0, 60, 0);
                step(surge);
                REQUIRE(solePlayingNote(surge) == 60);

                // Tap a far-away note staccato while the pedal is still down.
                surge->playNote(0, 67, 120, 0);
                step(surge);
                REQUIRE(solePlayingNote(surge) == 67);

                // Releasing it must NOT retrigger 60 - no key is physically held.
                surge->releaseNote(0, 67, 0);
                step(surge);
                REQUIRE(solePlayingNote(surge) == 67);

                // Lifting the pedal now silences everything.
                surge->channelController(0, 64, 0);
                step(surge);
                REQUIRE(playingNoteCount(surge) == 0);
            });
        }

        SECTION("Repeated Staccato Taps")
        {
            testInSurge(RELEASE_IF_OTHERS_HELD, [&](auto surge) {
                surge->playNote(0, 60, 120, 0);
                step(surge);
                surge->channelController(0, 64, 127);
                step(surge);
                surge->releaseNote(0, 60, 0);
                step(surge);

                for (int n : {64, 72, 55, 67})
                {
                    surge->playNote(0, n, 120, 0);
                    step(surge);
                    REQUIRE(solePlayingNote(surge) == n);
                    surge->releaseNote(0, n, 0);
                    step(surge);
                    // Stays on the just-released note, never jumps back to 60.
                    REQUIRE(solePlayingNote(surge) == n);
                }

                surge->channelController(0, 64, 0);
                step(surge);
                REQUIRE(playingNoteCount(surge) == 0);
            });
        }

        // Regression guard: a physically-held key IS a valid anchor, so the anchored-trill
        // behaviour still works when the pedal is down.
        SECTION("Physically Held Key Still Anchors Trills")
        {
            testInSurge(RELEASE_IF_OTHERS_HELD, [&](auto surge) {
                surge->playNote(0, 60, 120, 0);
                step(surge);
                surge->channelController(0, 64, 127);
                step(surge);
                // 60 stays physically down the whole time.
                surge->playNote(0, 67, 120, 0);
                step(surge);
                REQUIRE(solePlayingNote(surge) == 67);
                surge->releaseNote(0, 67, 0);
                step(surge);
                // 60 is physically held, so it anchors the trill and retriggers.
                REQUIRE(solePlayingNote(surge) == 60);

                surge->releaseNote(0, 60, 0);
                step(surge);
                surge->channelController(0, 64, 0);
                step(surge);
                REQUIRE(playingNoteCount(surge) == 0);
            });
        }
    }
}

TEST_CASE("Mono Voice Priority Modes", "[midi]")
{
    struct TestCase
    {
        TestCase(std::string lab, int pm, bool mp, MonoVoicePriorityMode m)
            : name(lab), polymode(pm), mpe(mp), mode(m)
        {
        }
        std::vector<std::pair<int, bool>> onoffs;
        int polymode = pm_mono;
        bool mpe = false;
        std::string name = "";
        MonoVoicePriorityMode mode = NOTE_ON_LATEST_RETRIGGER_HIGHEST;
        void on(int n) { onoffs.push_back(std::make_pair(n, true)); }
        void off(int n) { onoffs.push_back(std::make_pair(n, false)); }
    };

    auto step = [](auto surge) {
        for (int i = 0; i < 25; ++i)
            surge->process();
    };
    auto testInSurge = [](TestCase &c) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().scene[0].monoVoicePriorityMode = c.mode;
        surge->mpeEnabled = c.mpe;

        std::map<int, int> channelAssignments;
        int nxtch = 1;

        surge->storage.getPatch().scene[0].polymode.val.i = c.polymode;
        for (auto n : c.onoffs)
        {
            int channel = 0;
            // Implement a simple channel increase strategy
            if (c.mpe)
            {
                if (n.second)
                {
                    channelAssignments[n.first] = nxtch++;
                }
                channel = channelAssignments[n.first];
                if (nxtch > 16)
                    nxtch = 1;
                if (!n.second)
                {
                    channelAssignments[n.first] = -1;
                }
            }
            if (n.second)
            {
                surge->playNote(channel, n.first, 127, 0);
            }
            else
            {
                surge->releaseNote(channel, n.first, 0);
            }
        }
        return surge;
    };

    auto playingNoteCount = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    auto solePlayingNote = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        int res = -1;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
            {
                ct++;
                res = v->state.key;
            }
        }
        REQUIRE(ct == 1);
        return res;
    };

    // With no second argument, confirms no note; with a second argument confirms that note
    auto confirmResult = [&](TestCase &c, int which = -1) {
        INFO("Running " << c.name);
        auto s = testInSurge(c);
        REQUIRE(playingNoteCount(s) == (which >= 0 ? 1 : 0));
        if (which >= 0)
            REQUIRE(solePlayingNote(s) == which);
    };

    auto modes = {pm_mono, pm_mono_st, pm_mono_fp, pm_mono_st_fp};
    auto mpe = {false, true};
    for (auto mp : mpe)
    {
        for (auto m : modes)
        {
            DYNAMIC_SECTION("Legacy in Play Mode " << m << " " << (mp ? "mpe" : "non-mpe"))
            {
                {
                    TestCase c("No Notes", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    auto s = testInSurge(c);
                    confirmResult(c);
                }

                {
                    TestCase c("One Note", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(60);
                    confirmResult(c, 60);
                }

                {
                    TestCase c("On Off", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(60);
                    c.off(60);
                    confirmResult(c);
                }

                {
                    TestCase c("Three Notes", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Three On and an Off", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    c.off(59);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Second Three On", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(59);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Third Three On", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(60);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("All Backs Off", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(61);
                    c.off(60);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Toggle 59", m, mp, NOTE_ON_LATEST_RETRIGGER_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(59);
                    c.on(59);
                    confirmResult(c, 59);
                }
            }

            DYNAMIC_SECTION("Latest in Play Mode " << m << " " << (mp ? "mpe" : "non-mpe"))
            {
                {
                    TestCase c("No Notes", m, mp, ALWAYS_LATEST);
                    confirmResult(c);
                }

                {
                    TestCase c("One One", m, mp, ALWAYS_LATEST);
                    c.on(60);
                    confirmResult(c, 60);
                }

                {
                    TestCase c("On Off", m, mp, ALWAYS_LATEST);
                    c.on(60);
                    c.off(60);
                    confirmResult(c);
                }

                {
                    TestCase c("Three Ons", m, mp, ALWAYS_LATEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Three On and an Off AW", m, mp, ALWAYS_LATEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    c.off(59);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Three On and an Off Two", m, mp, ALWAYS_LATEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(59);
                    confirmResult(c, 60); // First difference
                }

                {
                    TestCase c("Three On and Back Off", m, mp, ALWAYS_LATEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(60);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Three On and Under Off", m, mp, ALWAYS_LATEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(61);
                    c.off(60);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Three On and Trill", m, mp, ALWAYS_LATEST);
                    c.on(61);
                    c.on(60);
                    c.on(59);
                    c.off(59);
                    c.on(59);
                    confirmResult(c, 59);
                }
            }

            DYNAMIC_SECTION("Highest in Play Mode " << m << " " << (mp ? "mpe" : "non-mpe"))
            {
                {
                    TestCase c("No Notes", m, mp, ALWAYS_HIGHEST);
                    confirmResult(c);
                }

                {
                    TestCase c("One One", m, mp, ALWAYS_HIGHEST);
                    c.on(60);
                    confirmResult(c, 60);
                }

                {
                    TestCase c("On Off", m, mp, ALWAYS_HIGHEST);
                    c.on(60);
                    c.off(60);
                    confirmResult(c);
                }

                {
                    TestCase c("Three Ons", m, mp, ALWAYS_HIGHEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Release To Highest", m, mp, ALWAYS_HIGHEST);
                    c.on(60);
                    c.on(61);
                    c.on(62);
                    c.off(62);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Release To Highest Two", m, mp, ALWAYS_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(62);
                    c.off(62);
                    confirmResult(c, 61);
                }

                {
                    TestCase c("Release Underneath Me", m, mp, ALWAYS_HIGHEST);
                    c.on(61);
                    c.on(60);
                    c.on(62);
                    c.off(61);
                    c.off(62);
                    confirmResult(c, 60);
                }
            }
            DYNAMIC_SECTION("Lowest in Play Mode " << m << " " << (mp ? "mpe" : "non-mpe"))
            {
                {
                    TestCase c("No Notes", m, mp, ALWAYS_LOWEST);
                    confirmResult(c);
                }

                {
                    TestCase c("One One", m, mp, ALWAYS_LOWEST);
                    c.on(60);
                    confirmResult(c, 60);
                }

                {
                    TestCase c("On Off", m, mp, ALWAYS_LOWEST);
                    c.on(60);
                    c.off(60);
                    confirmResult(c);
                }

                {
                    TestCase c("Three Ons", m, mp, ALWAYS_LOWEST);
                    c.on(60);
                    c.on(59);
                    c.on(61);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Release To Lowest", m, mp, ALWAYS_LOWEST);
                    c.on(60);
                    c.on(59);
                    c.on(58);
                    c.off(58);
                    confirmResult(c, 59);
                }

                {
                    TestCase c("Release To Lowest Two", m, mp, ALWAYS_LOWEST);
                    c.on(60);
                    c.on(61);
                    c.on(59);
                    c.off(59);
                    confirmResult(c, 60);
                }

                {
                    TestCase c("Release Above Me", m, mp, ALWAYS_HIGHEST);
                    c.on(61);
                    c.on(62);
                    c.on(60);
                    c.off(62);
                    c.off(61);
                    confirmResult(c, 60);
                }
            }
        }
    }
}

TEST_CASE("MPE Mono Recoup in Split Mode", "[midi]")
{

    auto playingNoteCount = [](std::shared_ptr<SurgeSynthesizer> surge, int sc) {
        int ct = 0;
        for (auto v : surge->voices[sc])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    auto soloPlayingNote = [](std::shared_ptr<SurgeSynthesizer> surge, int sc) {
        int ct = 0;
        for (auto v : surge->voices[sc])
        {
            if (v->state.gate)
                return v->state.key;
        }
        return -1;
    };

    SECTION("Simple Two Note Split")
    {
        /*
         * Set up a surge in channel split mode and send MPE data
         */
        auto surge = Surge::Headless::createSurge(44100);
        surge->storage.getPatch().scenemode.val.i = sm_chsplit;
        surge->storage.getPatch().splitpoint.val.i = 64;
        surge->mpeEnabled = true;
        REQUIRE(surge);

        /*
         * OK so does note on note off give us voices in the right scene
         */
        surge->playNote(1, 50, 127, 0);
        surge->playNote(10, 70, 127, 0);
        surge->process();
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            REQUIRE(ct++ == 0);
            REQUIRE(v->state.key == 50);
            REQUIRE(v->state.scene_id == 0);
        }
        REQUIRE(ct == 1);
        ct = 0;
        for (auto v : surge->voices[1])
        {
            REQUIRE(ct++ == 0);
            REQUIRE(v->state.key == 70);
            REQUIRE(v->state.scene_id == 1);
        }
        surge->releaseNote(1, 50, 0);
        surge->process();
        REQUIRE(playingNoteCount(surge, 0) == 0);
        REQUIRE(playingNoteCount(surge, 1) == 1);

        surge->releaseNote(10, 70, 0);
        surge->process();
        REQUIRE(playingNoteCount(surge, 0) == 0);
        REQUIRE(playingNoteCount(surge, 1) == 0);
    }

    auto modes = {pm_mono, pm_mono_st, pm_mono_fp, pm_mono_st_fp};
    for (auto m : modes)
    {
        DYNAMIC_SECTION("Single Note Channel Split, Mono Mode: " << m)
        {
            /*
             * Set up a surge in channel split mode and send MPE data
             */
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.getPatch().scenemode.val.i = sm_chsplit;
            surge->storage.getPatch().splitpoint.val.i = 64;
            surge->storage.getPatch().scene[0].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[0].polymode.val.i = m;

            surge->storage.getPatch().scene[1].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[1].polymode.val.i = m;

            surge->mpeEnabled = true;
            REQUIRE(surge);

            /*
             * OK so does note on note off give us voices in the right scene
             */
            surge->playNote(1, 50, 127, 0);
            surge->playNote(10, 70, 127, 0);
            surge->process();
            int ct = 0;
            for (auto v : surge->voices[0])
            {
                REQUIRE(ct++ == 0);
                REQUIRE(v->state.key == 50);
                REQUIRE(v->state.scene_id == 0);
            }
            REQUIRE(ct == 1);
            ct = 0;
            for (auto v : surge->voices[1])
            {
                REQUIRE(ct++ == 0);
                REQUIRE(v->state.key == 70);
                REQUIRE(v->state.scene_id == 1);
            }
            surge->releaseNote(1, 50, 0);
            surge->process();
            REQUIRE(playingNoteCount(surge, 0) == 0);
            REQUIRE(playingNoteCount(surge, 1) == 1);

            surge->releaseNote(10, 70, 0);
            surge->process();
            REQUIRE(playingNoteCount(surge, 0) == 0);
            REQUIRE(playingNoteCount(surge, 1) == 0);
        }

        DYNAMIC_SECTION("Two Note Channel Split, Mono Mode: " << m)
        {
            /*
             * Set up a surge in channel split mode and send MPE data
             */
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.getPatch().scenemode.val.i = sm_chsplit;
            surge->storage.getPatch().splitpoint.val.i = 9 * 8; // split at channel 9
            surge->storage.getPatch().scene[0].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[0].polymode.val.i = m;

            surge->storage.getPatch().scene[1].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[1].polymode.val.i = m;

            surge->mpeEnabled = true;
            REQUIRE(surge);

            /*
             * OK so does note on note off give us voices in the right scene
             */
            surge->playNote(1, 50, 127, 0);
            surge->playNote(2, 55, 127, 0);
            surge->playNote(10, 70, 127, 0);
            for (int i = 0; i < 100; ++i)
                surge->process();

            REQUIRE(playingNoteCount(surge, 0) == 1);
            REQUIRE(playingNoteCount(surge, 1) == 1);
            REQUIRE(soloPlayingNote(surge, 0) == 55);
            REQUIRE(soloPlayingNote(surge, 1) == 70);

            surge->releaseNote(2, 55, 0);
            surge->process();
            REQUIRE(playingNoteCount(surge, 0) == 1);
            REQUIRE(playingNoteCount(surge, 1) == 1);
            REQUIRE(soloPlayingNote(surge, 0) == 50);
            REQUIRE(soloPlayingNote(surge, 1) == 70);

            surge->releaseNote(1, 50, 0);
            surge->process();
            REQUIRE(playingNoteCount(surge, 0) == 0);
            REQUIRE(playingNoteCount(surge, 1) == 1);
            REQUIRE(soloPlayingNote(surge, 1) == 70);

            surge->releaseNote(10, 70, 0);
            surge->process();
            REQUIRE(playingNoteCount(surge, 0) == 0);
            REQUIRE(playingNoteCount(surge, 1) == 0);
        }

        DYNAMIC_SECTION("Split Works at Highest Mode: " << m)
        {
            int splitChannel = 8;
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.getPatch().scenemode.val.i = sm_chsplit;
            surge->storage.getPatch().splitpoint.val.i = splitChannel * 8; // split at channel 9
            surge->storage.getPatch().scene[0].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[0].polymode.val.i = m;

            surge->storage.getPatch().scene[1].monoVoicePriorityMode = ALWAYS_HIGHEST;
            surge->storage.getPatch().scene[1].polymode.val.i = m;

            surge->mpeEnabled = true;
            REQUIRE(surge);
            for (int i = 1; i < 16; ++i)
            {
                INFO("Playing note " << 50 + i << " on channel " << i);
                surge->playNote(i, 50 + i, 127, 0);
                for (int q = 0; q < 20; ++q)
                    surge->process();

                if (i <= splitChannel)
                {
                    REQUIRE(playingNoteCount(surge, 0) == 1);
                    REQUIRE(soloPlayingNote(surge, 0) == 50 + i);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                }
                else
                {
                    REQUIRE(playingNoteCount(surge, 0) == 1);
                    REQUIRE(soloPlayingNote(surge, 0) == 50 + splitChannel);
                    REQUIRE(playingNoteCount(surge, 1) == 1);
                    REQUIRE(soloPlayingNote(surge, 1) == 50 + i);
                }
            }

            for (int i = 15; i > 0; --i)
            {
                INFO("Releasing note " << 50 + i << " on channel " << i);

                surge->releaseNote(i, 50 + i, 0);
                for (int q = 0; q < 20; ++q)
                    surge->process();

                if (i <= splitChannel)
                {
                    if (i == 1)
                    {
                        REQUIRE(playingNoteCount(surge, 0) == 0);
                    }
                    else
                    {
                        REQUIRE(playingNoteCount(surge, 0) == 1);
                        REQUIRE(soloPlayingNote(surge, 0) == 50 + i - 1);
                    }
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                }
                else
                {
                    REQUIRE(playingNoteCount(surge, 0) == 1);
                    REQUIRE(soloPlayingNote(surge, 0) == 50 + splitChannel);
                    if (i == splitChannel + 1)
                    {
                        // We released last note
                        REQUIRE(playingNoteCount(surge, 1) == 0);
                    }
                    else
                    {
                        REQUIRE(playingNoteCount(surge, 1) == 1);
                        REQUIRE(soloPlayingNote(surge, 1) == 50 + i - 1);
                    }
                }
            }
        }
    }

    SECTION("Channel Split Occurs Coherently in Poly Mode")
    {
        int splitChannel = 8;
        auto surge = Surge::Headless::createSurge(44100);
        surge->storage.getPatch().scenemode.val.i = sm_chsplit;
        surge->storage.getPatch().splitpoint.val.i = splitChannel * 8; // split at channel 9
        surge->storage.getPatch().scene[0].polymode.val.i = pm_poly;

        surge->storage.getPatch().scene[1].polymode.val.i = pm_poly;

        surge->mpeEnabled = true;
        REQUIRE(surge);
        for (int i = 1; i < 16; ++i)
        {
            INFO("Playing note " << 50 + i << " on channel " << i);
            surge->playNote(i, 50 + i, 127, 0);
            if (i <= splitChannel)
            {
                REQUIRE(playingNoteCount(surge, 0) == i);
                REQUIRE(playingNoteCount(surge, 1) == 0);
            }
            else
            {
                REQUIRE(playingNoteCount(surge, 0) == splitChannel);
                REQUIRE(playingNoteCount(surge, 1) == i - splitChannel);
            }
        }

        for (int i = 15; i > 0; --i)
        {
            INFO("Releasing note " << 50 + i << " on channel " << i);
            surge->releaseNote(i, 50 + i, 0);
            if (i <= splitChannel)
            {
                REQUIRE(playingNoteCount(surge, 0) == i - 1);
                REQUIRE(playingNoteCount(surge, 1) == 0);
            }
            else
            {
                REQUIRE(playingNoteCount(surge, 0) == splitChannel);
                REQUIRE(playingNoteCount(surge, 1) == i - splitChannel - 1);
            }
        }
    }
}

TEST_CASE("Mono Note Priority Modes With Key Split", "[midi]")
{
    // These tests could be more complete
    auto playingNoteCount = [](std::shared_ptr<SurgeSynthesizer> surge, int sc) {
        int ct = 0;
        for (auto v : surge->voices[sc])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    auto solePlayingNote = [](std::shared_ptr<SurgeSynthesizer> surge, int sc) {
        int ct = 0;
        int res = -1;
        for (auto v : surge->voices[sc])
        {
            if (v->state.gate)
            {
                ct++;
                res = v->state.key;
            }
        }
        REQUIRE(ct == 1);
        return res;
    };

    auto playSequence = [](std::shared_ptr<SurgeSynthesizer> surge, std::vector<int> notes,
                           bool mpe) {
        std::unordered_map<int, int> noteToChan;
        int cmpe = 1;
        for (auto n : notes)
        {
            int chan = 0;
            if (mpe)
            {
                if (n < 0)
                {
                    chan = noteToChan[-n];
                }
                else
                {
                    cmpe++;
                    if (cmpe > 15)
                        cmpe = 1;
                    noteToChan[n] = cmpe;
                    chan = cmpe;
                }
            }
            if (n > 0)
            {
                surge->playNote(chan, n, 127, 0);
            }
            else
            {
                surge->releaseNote(chan, -n, 0);
            }
            for (int i = 0; i < 10; ++i)
                surge->process();
        }
    };

    auto modes = {pm_mono, pm_mono_st, pm_mono_fp, pm_mono_st_fp};
    auto mpe = {false, true};
    for (auto mp : mpe)
    {
        for (auto m : modes)
        {
            auto setupSurge = [m, mp](auto vm) {
                auto surge = Surge::Headless::createSurge(44100);
                surge->storage.getPatch().scenemode.val.i = sm_split;
                surge->storage.getPatch().splitpoint.val.i = 60; // split at channel 9
                surge->storage.getPatch().scene[0].polymode.val.i = m;
                surge->storage.getPatch().scene[0].monoVoicePriorityMode = vm;
                surge->storage.getPatch().scene[1].polymode.val.i = m;
                surge->storage.getPatch().scene[1].monoVoicePriorityMode = vm;
                surge->mpeEnabled = mp;
                return surge;
            };
            DYNAMIC_SECTION("Key Split Highest Mode: " << m << " MPE: " << mp)
            {
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }

                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70, -70}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                }
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 41}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 41);
                }
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70, 41}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 41);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_HIGHEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
            }

            DYNAMIC_SECTION("Key Split Lowest Mode: " << m << " MPE: " << mp)
            {
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }

                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70, -70}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                }
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 41}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                }
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70, 41}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LOWEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
            }

            DYNAMIC_SECTION("Key Split Latest Mode: " << m << " MPE: " << mp)
            {
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }

                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70, -70}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                }
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 41}, mp);
                    REQUIRE(playingNoteCount(surge, 1) == 0);
                    REQUIRE(solePlayingNote(surge, 0) == 41);
                }
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 40);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70, 41}, mp);
                    REQUIRE(solePlayingNote(surge, 0) == 41);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
                {
                    auto surge = setupSurge(ALWAYS_LATEST);
                    playSequence(surge, {40, 70, -40}, mp);
                    REQUIRE(playingNoteCount(surge, 0) == 0);
                    REQUIRE(solePlayingNote(surge, 1) == 70);
                }
            }
        }
    }
}

TEST_CASE("Voice Stealing", "[midi]")
{
    for (auto pc : {4, 16, 32, 50, 61, 64})
    {
        DYNAMIC_SECTION("Voice Count " << pc)
        {
            auto surge = surgeOnSine();
            surge->storage.getPatch().polylimit.val.i = pc;
            for (int i = 0; i < 10; ++i)
                surge->process();

            for (int v = 1; v < 127; ++v)
            {
                surge->playNote(0, v, 120, 0);
                for (int i = 0; i < 20; ++i)
                    surge->process();
                REQUIRE(surge->voices[0].size() <= pc);
                REQUIRE(surge->voices[0].back()->state.key == v);
                if (v > pc)
                {
                    REQUIRE(surge->voices[0].front()->state.key == v - pc + 1);
                    REQUIRE(surge->voices[0].size() == pc);
                }
            }
        }
    }
}

TEST_CASE("Single Key Pedal Voice Count", "[midi]") // #1459
{
    auto playingVoiceCount = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    SECTION("In C, in Various Forms")
    {
        auto step = [](auto surge) {
            for (int i = 0; i < 25; ++i)
                surge->process();
        };
        auto testInSurge = [](auto kernel) {
            auto surge = Surge::Headless::createSurge(44100);
            REQUIRE(surge);
            surge->storage.getPatch().scene[0].polymode.val.i = pm_poly;
            kernel(surge);
        };

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Pedal On Off");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Pedal On Off Pedal Down");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 1);
        });

        testInSurge([&](auto surge) {
            // Case one - no pedal play and release
            INFO("Single Pedal Double Strike Pedal Down");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 2);
        });

        testInSurge([&](auto surge) {
            INFO("Single Pedal Double Strike Pedal Up");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 0);
        });

        testInSurge([&](auto surge) {
            INFO("Single Pedal Single Release Pedal Up");
            surge->channelController(0, 64, 127);
            step(surge);
            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            surge->playNote(0, 60, 120, 0); // critically don't release this
            step(surge);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 1);
        });

        testInSurge([&](auto surge) {
            INFO("Single Pedal Single Release Pedal Up");
            surge->channelController(0, 64, 127);
            step(surge);
            for (int i = 0; i < 5; ++i)
            {
                surge->playNote(0, 60, 120, 0);
                step(surge);
                surge->releaseNote(0, 60, 0);
                step(surge);
            }
            surge->playNote(0, 60, 120, 0); // critically don't release this
            step(surge);
            surge->channelController(0, 64, 0);
            step(surge);
            REQUIRE(playingVoiceCount(surge) == 1);
        });
    }
}

TEST_CASE("Poly AT on Multiple Channels", "[midi]")
{
    for (int ch = 0; ch < 16; ++ch)
    {
        DYNAMIC_SECTION("Channel " << ch)
        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.smoothingMode = Modulator::SmoothingMode::DIRECT;
            REQUIRE(surge);

            auto pid = surge->storage.getPatch().scene[0].osc[0].pitch.id;
            surge->setModDepth01(pid, ms_polyaftertouch, 0, 0, 0.1);
            surge->process();
            surge->playNote(ch, 60, 120, 0);
            surge->process();
            surge->polyAftertouch(ch, 60, 64);
            surge->process();
            for (auto v : surge->voices[0])
            {
                REQUIRE(v->modsources[ms_polyaftertouch]->get_output01(0) == 64.f / 127.f);
            }
        }
    }
}

TEST_CASE("MIDI Learn", "[midi]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);

    for (int i = 0; i < 5; ++i)
        surge->process();

    auto &pp = surge->storage.getPatch().scene[0].osc[0].pitch;
    auto pv = pp.val.f;
    REQUIRE(pv == 0);

    surge->learn_param_from_cc = pp.id;
    surge->process();
    surge->channelController(0, 41, 64);
    surge->process();
    REQUIRE(surge->learn_param_from_cc == -1);

    surge->channelController(0, 41, 127);
    for (int i = 0; i < 300; ++i)
        surge->process();
    auto pu = pp.val.f;
    REQUIRE(pu == Approx(7).margin(.1));

    surge->channelController(0, 41, 0);
    for (int i = 0; i < 600; ++i)
        surge->process();
    auto pd = pp.val.f;
    REQUIRE(pd == Approx(-7).margin(.1));
}

TEST_CASE("Only Non-Parameter Edits Mark Host State Changed", "[midi]") // #8643
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);

    for (int i = 0; i < 5; ++i)
        surge->process();

    auto &pp = surge->storage.getPatch().scene[0].osc[0].pitch;
    surge->storage.hostStateChanged = false;

    SECTION("Automation, MIDI CC and macro values do not")
    {
        surge->midiSoftTakeover = false;
        pp.midictrl = 50;
        pp.midichan = -1;
        surge->storage.controllers[0] = 51;
        surge->storage.controllers_chan[0] = -1;

        surge->setParameter01(surge->idForParameter(&pp), 0.7f, true);
        surge->setMacroParameter01(1, 0.5f);
        surge->channelController(0, 50, 100);
        surge->channelController(0, 51, 100);

        for (int i = 0; i < 300; ++i)
            surge->process();

        REQUIRE(pp.get_value_f01() == Approx(100.f / 127.f).margin(0.01));
        REQUIRE_FALSE(surge->storage.hostStateChanged);
    }

    SECTION("Completing a MIDI learn does")
    {
        surge->learn_param_from_cc = pp.id;
        surge->channelController(0, 52, 64);
        surge->process();

        REQUIRE(surge->learn_param_from_cc == -1);
        REQUIRE(surge->storage.hostStateChanged);
    }
}

TEST_CASE("Poly Chords Blow Through Limit", "[midi]")
{
    INFO("See Issue #6221");
    SECTION("Stagger Note On")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().polylimit.val.i = 3;
        for (int i = 0; i < 10; ++i)
            surge->process();

        for (int i = 0; i < 5; ++i)
        {
            surge->playNote(0, 60 + 2 * i, 100, 0, 123 + i);
            surge->process();
        }
        for (int i = 0; i < 100; ++i)
            surge->process();

        REQUIRE(surge->voices[0].size() == 3);
    }
    SECTION("Simultaneous Note On")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().polylimit.val.i = 3;
        for (int i = 0; i < 10; ++i)
            surge->process();

        for (int i = 0; i < 5; ++i)
            surge->playNote(0, 60 + 2 * i, 100, 0, 123 + i);

        for (int i = 0; i < 100; ++i)
            surge->process();

        REQUIRE(surge->voices[0].size() == 3);
    }
}

TEST_CASE("Mono Modes Across Channels", "[midi]")
{
    for (auto env :
         {MonoVoiceEnvelopeMode::RESTART_FROM_ZERO, MonoVoiceEnvelopeMode::RESTART_FROM_LATEST})
    {
        for (auto mode : {pm_mono, pm_mono_st, pm_mono_fp, pm_mono_st_fp})
        {
            for (auto secondChannel : {1, 5})
            {
                DYNAMIC_SECTION("On on 1, Off on " << secondChannel << " mode="
                                                   << play_mode_names[mode] << " regrigger=" << env)
                {
                    auto surge = Surge::Headless::createSurge(44100);
                    REQUIRE(surge);
                    surge->storage.getPatch().scene[0].polymode.val.i = mode;
                    surge->storage.getPatch().scene[0].monoVoiceEnvelopeMode = env;

                    for (int i = 0; i < 10; ++i)
                        surge->process();

                    surge->playNote(secondChannel - 1, 60, 127, 0);
                    for (int i = 0; i < 50; ++i)
                        surge->process();
                    REQUIRE(surge->voices[0].size() == 1);

                    surge->playNote(0, 65, 127, 0);
                    for (int i = 0; i < 50; ++i)
                        surge->process();
                    REQUIRE(surge->voices[0].size() == 1);

                    surge->releaseNote(secondChannel - 1, 60, 0);
                    for (int i = 0; i < 50; ++i)
                        surge->process();
                    REQUIRE(surge->voices[0].size() == 1);

                    surge->releaseNote(0, 65, 0);
                    for (int i = 0; i < 50; ++i)
                        surge->process();

                    // Enbling this means you have addressed #6287
                    // REQUIRE(surge->voices[0].size() == 0);
                }
            }
        }
    }
}

TEST_CASE("Latch in Dual MPE", "[midi]")
{
    for (auto u23 : {false, true})
    {
        for (auto me : {false, true})
        {
            DYNAMIC_SECTION("Latch " << (me ? "With" : "Without")
                                     << " MPE use23=" << (u23 ? "true" : "false"))
            {
                auto surge = surgeOnSine();
                surge->storage.userDefaultsProvider->addOverride(
                    Surge::Storage::UseCh2Ch3ToPlayScenesIndividually, u23);
                surge->mpeEnabled = me;
                surge->storage.getPatch().scenemode.val.i = sm_dual;

                REQUIRE(surge->voices[0].empty());
                REQUIRE(surge->voices[1].empty());

                for (int i = 0; i < 10; ++i)
                    surge->process();

                REQUIRE(surge->voices[0].empty());
                REQUIRE(surge->voices[1].empty());

                auto &p = surge->storage.getPatch().scene[0].polymode;
                auto id = surge->idForParameter(&p);

                surge->setParameter01(
                    id, Parameter::intScaledToFloat(pm_latch, p.val_max.i, p.val_min.i));
                surge->process();

                REQUIRE(surge->voices[0].size() == 1);
                REQUIRE(surge->voices[1].size() == 0);

                surge->setParameter01(
                    id, Parameter::intScaledToFloat(pm_poly, p.val_max.i, p.val_min.i));
                for (int i = 0; i < 100; ++i)
                    surge->process();

                REQUIRE(surge->voices[0].empty());
                REQUIRE(surge->voices[1].empty());
            }
        }
    }
}

TEST_CASE("Two On All Notes Off", "[midi]")
{
    SECTION("Two Onn All Off")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->playNote(0, 60, 120, 0, -1);
        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->playNote(0, 60, 120, 0, -1);
        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->allNotesOff();
        bool g = false;
        REQUIRE(!g);
    }

    SECTION("Two Onn One Off All Off")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->playNote(0, 60, 120, 0, -1);
        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->playNote(0, 60, 120, 0, -1);
        for (int i = 0; i < 10; ++i)
            surge->process();
        surge->releaseNote(0, 60, 120, -1);
        for (int i = 0; i < 10; ++i)
            surge->process();

        surge->allNotesOff();
        bool g = false;
        REQUIRE(!g);
    }
}

TEST_CASE("Sostenuto Pedal", "[midi]")
{
    auto gatedCount = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    auto gatedKeys = [](std::shared_ptr<SurgeSynthesizer> surge) {
        std::vector<int> res;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                res.push_back(v->state.key);
        }
        std::sort(res.begin(), res.end());
        return res;
    };

    auto soleGatedKey = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0, res = -1;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
            {
                ct++;
                res = v->state.key;
            }
        }
        REQUIRE(ct == 1);
        return res;
    };

    auto step = [](std::shared_ptr<SurgeSynthesizer> surge) {
        for (int i = 0; i < 25; ++i)
            surge->process();
    };

    auto makeSurge = [](int polymode) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().scene[0].polymode.val.i = polymode;
        return surge;
    };

    SECTION("Captured Key Holds Until Pedal Up")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        // the key is up but the sostenuto pedal captured it, so it keeps sounding
        REQUIRE(gatedCount(surge) == 1);

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Keys Played After Pedal Down Are Not Captured")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);

        // 64 arrives after the capture, so the pedal must not hold it
        surge->playNote(0, 64, 120, 0);
        step(surge);
        surge->releaseNote(0, 64, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60});

        surge->releaseNote(0, 60, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60});

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Pedal Pressed With Nothing Held Captures Nothing")
    {
        auto surge = makeSurge(pm_poly);

        surge->channelController(0, 66, 127);
        step(surge);
        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Sostenuto Does Not Capture Sustain Held Notes")
    {
        auto surge = makeSurge(pm_poly);

        // 60 is released under the sustain pedal, so its damper is up but the key is not
        surge->channelController(0, 64, 127);
        step(surge);
        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 1);

        // pressing sostenuto now must not adopt it
        surge->channelController(0, 66, 127);
        step(surge);
        surge->channelController(0, 64, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Both Pedals Release Independently")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127); // captures 60 only
        step(surge);
        surge->playNote(0, 64, 120, 0);
        step(surge);
        surge->channelController(0, 64, 127); // sustain now holds 64 as well
        step(surge);

        surge->releaseNote(0, 60, 0);
        surge->releaseNote(0, 64, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64});

        // sustain up drops 64, sostenuto still anchors 60
        surge->channelController(0, 64, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60});

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Re-pressing A Captured Key Leaves No Stuck Note")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);
        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        // still held by the pedal, however many voices the re-press left behind
        REQUIRE(gatedCount(surge) >= 1);

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Latch Mode Ignores The Sostenuto Pedal")
    {
        auto surge = makeSurge(pm_latch);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        // latch already holds the note, so nothing should have entered the hold buffer
        REQUIRE(surge->holdbuffer[0].empty());

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60});
    }

    SECTION("Sostenuto Works On Every Press Not Just The First")
    {
        auto surge = makeSurge(pm_poly);

        for (int cycle = 0; cycle < 3; ++cycle)
        {
            INFO("Cycle " << cycle);

            surge->playNote(0, 60, 120, 0);
            step(surge);
            surge->channelController(0, 66, 127);
            step(surge);
            surge->releaseNote(0, 60, 0);
            step(surge);
            REQUIRE(gatedCount(surge) == 1);

            surge->channelController(0, 66, 0);
            step(surge);
            REQUIRE(gatedCount(surge) == 0);
        }
    }

    SECTION("Releasing Sustain Leaves Sostenuto Captured Notes Held")
    {
        auto surge = makeSurge(pm_poly);

        // C2 E2 G2 held, captured by sostenuto, then the keys come up
        for (auto k : {36, 40, 43})
        {
            surge->playNote(0, k, 120, 0);
            step(surge);
        }
        surge->channelController(0, 66, 127);
        step(surge);
        for (auto k : {36, 40, 43})
        {
            surge->releaseNote(0, k, 0);
            step(surge);
        }
        REQUIRE(gatedKeys(surge) == std::vector<int>{36, 40, 43});

        // now play some other notes under the sustain pedal
        surge->channelController(0, 64, 127);
        step(surge);
        for (auto k : {60, 64})
        {
            surge->playNote(0, k, 120, 0);
            step(surge);
            surge->releaseNote(0, k, 0);
            step(surge);
        }
        REQUIRE(gatedKeys(surge) == std::vector<int>{36, 40, 43, 60, 64});

        // lifting sustain must drop only what sustain was holding
        surge->channelController(0, 64, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{36, 40, 43});

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Captured Key Replayed Under Sustain Stays Held By Sostenuto")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        // the same key played again, this time under the sustain pedal
        surge->channelController(0, 64, 127);
        step(surge);
        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        surge->channelController(0, 64, 0);
        step(surge);
        REQUIRE(gatedCount(surge) >= 1);

        surge->channelController(0, 66, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("Mono Falls Back To The Captured Note In Both Pedal Modes")
    {
        for (auto mpm : {HOLD_ALL_NOTES, RELEASE_IF_OTHERS_HELD})
        {
            DYNAMIC_SECTION("Mono Pedal Mode " << (int)mpm)
            {
                auto surge = makeSurge(pm_mono);
                surge->storage.monoPedalMode = mpm;

                surge->playNote(0, 60, 120, 0);
                step(surge);
                surge->channelController(0, 66, 127);
                step(surge);
                surge->releaseNote(0, 60, 0);
                step(surge);
                REQUIRE(soleGatedKey(surge) == 60);

                surge->playNote(0, 64, 120, 0);
                step(surge);
                REQUIRE(soleGatedKey(surge) == 64);

                // RELEASE_IF_OTHERS_HELD must not defeat the sostenuto anchor
                surge->releaseNote(0, 64, 0);
                step(surge);
                REQUIRE(soleGatedKey(surge) == 60);

                surge->channelController(0, 66, 0);
                step(surge);
                REQUIRE(gatedCount(surge) == 0);
            }
        }
    }
}

TEST_CASE("Held Notes Are Retriggered Across a Patch Change", "[midi]") // #8438
{
    auto gatedCount = [](std::shared_ptr<SurgeSynthesizer> surge) {
        int ct = 0;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                ct++;
        }
        return ct;
    };

    auto gatedKeys = [](std::shared_ptr<SurgeSynthesizer> surge) {
        std::vector<int> res;
        for (auto v : surge->voices[0])
        {
            if (v->state.gate)
                res.push_back(v->state.key);
        }
        std::sort(res.begin(), res.end());
        return res;
    };

    auto step = [](std::shared_ptr<SurgeSynthesizer> surge) {
        for (int i = 0; i < 25; ++i)
            surge->process();
    };

    auto makeSurge = [](int polymode) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        surge->storage.getPatch().scene[0].polymode.val.i = polymode;
        // off by default, so every section which expects a replay has to ask for one
        surge->storage.retriggerHeldNotesOnPatchChange = true;
        return surge;
    };

    /*
     * Swap in a patch the way a patch change does at runtime, so that the held note replay
     * runs. Taking the patch from a second synth lets a test load something different from
     * what is playing, which is how the poly into mono case below is set up.
     */
    auto swapPatchFrom = [](std::shared_ptr<SurgeSynthesizer> surge,
                            std::shared_ptr<SurgeSynthesizer> source) {
        void *d = nullptr;
        source->populateDawExtraState();
        auto sz = source->saveRaw(&d);
        surge->enqueuePatchForLoad(d, (int)sz);
        surge->process();
    };

    /*
     * The other half of the tests need something to happen while the patch is loading, so
     * they drive the load window by hand. This is the same sequence the loader performs,
     * with the patch load itself left out.
     */
    auto beginLoad = [](std::shared_ptr<SurgeSynthesizer> surge) {
        surge->beginPatchChangeNoteRetrigger();
        surge->halt_engine = true;
        surge->stopSound();
    };

    auto endLoad = [](std::shared_ptr<SurgeSynthesizer> surge) { surge->halt_engine = false; };

    SECTION("Nothing Is Retriggered Unless the Option Is On")
    {
        auto surge = makeSurge(pm_poly);
        surge->storage.retriggerHeldNotesOnPatchChange = false;

        surge->playNote(0, 60, 120, 0);
        surge->playNote(0, 64, 120, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64});

        swapPatchFrom(surge, surge);
        step(surge);

        // the long standing behavior: a patch change is a hard cut
        REQUIRE(surge->voices[0].empty());
        REQUIRE(surge->channelState[0].keyState[60].keystate == 0);
        REQUIRE(surge->channelState[0].keyState[64].keystate == 0);
    }

    SECTION("A Held Chord Comes Back")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        surge->playNote(0, 64, 120, 0);
        surge->playNote(0, 67, 120, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64, 67});

        swapPatchFrom(surge, surge);
        step(surge);

        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64, 67});
    }

    SECTION("Released Notes Do Not Come Back")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 0);

        swapPatchFrom(surge, surge);
        step(surge);

        REQUIRE(surge->voices[0].empty());
    }

    SECTION("A Key Released During the Load Does Not Come Back")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        surge->playNote(0, 64, 120, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64});

        beginLoad(surge);

        // note ons are dropped while the engine is halted, but note offs are not, so
        // letting go of a key mid-load has to take it out of the replay
        surge->releaseNote(0, 64, 0);

        endLoad(surge);
        step(surge);

        REQUIRE(gatedKeys(surge) == std::vector<int>{60});
    }

    SECTION("The Sustain Pedal And What It Is Holding Both Survive")
    {
        auto surge = makeSurge(pm_poly);

        surge->channelController(0, 64, 127);
        step(surge);
        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        // the key is up but the pedal is holding the note
        REQUIRE(gatedCount(surge) == 1);

        swapPatchFrom(surge, surge);
        step(surge);

        REQUIRE(gatedCount(surge) == 1);
        REQUIRE(surge->isSustainPedalDown(0));

        // and the note is still the pedal's to release, not a phantom key's
        surge->channelController(0, 64, 0);
        step(surge);

        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("The Sostenuto Pedal And Its Capture Set Both Survive")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->channelController(0, 66, 127);
        step(surge);
        surge->releaseNote(0, 60, 0);
        step(surge);

        REQUIRE(gatedCount(surge) == 1);

        swapPatchFrom(surge, surge);
        step(surge);

        REQUIRE(gatedCount(surge) == 1);

        surge->channelController(0, 66, 0);
        step(surge);

        REQUIRE(gatedCount(surge) == 0);
    }

    SECTION("The Background Load Path Retriggers Too")
    {
        auto surge = makeSurge(pm_poly);

        surge->playNote(0, 60, 120, 0);
        surge->playNote(0, 64, 120, 0);
        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64});

        /*
         * The sections above load synchronously. This is the route a patch change really
         * takes in a host: the audio thread fades out, hands the load to a background
         * thread, and picks the replay back up once the new patch is in place.
         */
        strncpy(surge->patchid_file, "resources/test-data/patches/TestInitSine.fxp",
                FILENAME_MAX - 1);
        surge->has_patchid_file = true;

        // the load runs off-thread and reads from disk, so wait on the clock rather than
        // on a block count, which is no bound on how long that takes
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);

        while (
            (surge->has_patchid_file || surge->halt_engine || surge->retriggerHeldNotesPending) &&
            std::chrono::steady_clock::now() < deadline)
        {
            surge->process();
        }

        REQUIRE(!surge->has_patchid_file);
        REQUIRE(!surge->halt_engine);
        REQUIRE(!surge->retriggerHeldNotesPending);

        step(surge);
        REQUIRE(gatedKeys(surge) == std::vector<int>{60, 64});
    }

    SECTION("A Chord Into a Mono Patch Lands On the Last Note Played")
    {
        auto surge = makeSurge(pm_poly);
        auto monoPatch = makeSurge(pm_mono);

        surge->playNote(0, 60, 120, 0);
        step(surge);
        surge->playNote(0, 64, 120, 0);
        step(surge);
        surge->playNote(0, 67, 120, 0);
        step(surge);
        REQUIRE(gatedCount(surge) == 3);

        swapPatchFrom(surge, monoPatch);
        step(surge);

        // replaying in the order the keys were pressed leaves mono on the last one
        REQUIRE(gatedKeys(surge) == std::vector<int>{67});

        // and the rest of the chord is still in the fallback pool
        surge->releaseNote(0, 67, 0);
        step(surge);

        REQUIRE(gatedKeys(surge) == std::vector<int>{64});
    }
}

TEST_CASE("Sustain Pedal Empties Every Scene's Hold Buffer", "[midi]")
{
    // A note released with the sustain pedal down goes into the hold buffer of every scene, so
    // releasing the pedal has to empty all of them, whatever the scene mode. Otherwise the
    // buffer of a scene that isn't playing grows with every held release, and playNote, which
    // walks every scene's buffer while the pedal is down, gets slower the longer you play.
    auto step = [](auto surge) {
        for (int i = 0; i < 5; ++i)
            surge->process();
    };
    auto playBars = [&](auto surge, int bars) {
        for (int bar = 0; bar < bars; ++bar)
        {
            surge->channelController(0, 64, 127);
            step(surge);
            for (int k : {48, 52, 55, 60})
            {
                surge->playNote(0, k, 100, 0);
                step(surge);
                surge->releaseNote(0, k, 0);
                step(surge);
            }
            surge->channelController(0, 64, 0);
            step(surge);
        }
    };

    for (int mode : {sm_single, sm_split, sm_dual})
    {
        for (int active : {0, 1})
        {
            DYNAMIC_SECTION("Scene mode " << mode << ", active scene " << active)
            {
                auto surge = Surge::Headless::createSurge(44100);
                REQUIRE(surge);
                surge->storage.getPatch().scenemode.val.i = mode;
                surge->storage.getPatch().scene_active.val.i = active;
                surge->storage.getPatch().scene[0].polymode.val.i = pm_poly;
                surge->storage.getPatch().scene[1].polymode.val.i = pm_poly;

                playBars(surge, 50);

                REQUIRE(surge->holdbuffer[0].empty());
                REQUIRE(surge->holdbuffer[1].empty());
                for (int sc = 0; sc < n_scenes; ++sc)
                    for (auto v : surge->voices[sc])
                        REQUIRE(!v->state.gate);
            }
        }
    }
}
