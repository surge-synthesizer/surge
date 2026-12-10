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
#include <algorithm>

#include "HeadlessUtils.h"
#include "BiquadFilter.h"
#include "MemoryPool.h"
#include "SurgeStorage.h"

#include "sst/plugininfra/strnatcmp.h"

#include "catch2/catch_amalgamated.hpp"

#include <fstream>
#include <vector>

inline size_t align_diff(const void *ptr, std::uintptr_t alignment) noexcept
{
    auto iptr = reinterpret_cast<std::uintptr_t>(ptr);
    return (iptr % alignment);
}

TEST_CASE("Test Setup Is Correct", "[infra]")
{
    SECTION("No Patches, No Wavetables")
    {
        auto surge = Surge::Headless::createSurge(44100, false);
        REQUIRE(surge);
        REQUIRE(surge->storage.patch_list.empty());
        REQUIRE(surge->storage.wt_list.empty());
    }

    SECTION("Patches, Wavetables")
    {
        auto surge = Surge::Headless::createSurge(44100, true);
        REQUIRE(surge);
        REQUIRE(!surge->storage.patch_list.empty());
        REQUIRE(!surge->storage.wt_list.empty());
    }
}
TEST_CASE("Biquad Is SIMD Aligned", "[infra]")
{
    SECTION("Is It Aligned?")
    {
        std::vector<BiquadFilter *> pointers;
        for (int i = 0; i < 5000; ++i)
        {
            auto *f = new BiquadFilter();
            REQUIRE(align_diff(f, 16) == 0);
            pointers.push_back(f);
            if (rand() % 100 > 70 && !pointers.empty())
            {
                for (auto *d : pointers)
                    delete d;
                pointers.clear();
            }
        }
        for (auto *d : pointers)
            delete d;
    }
}

TEST_CASE("QuadFilterUnit Is SIMD Aligned", "[infra]")
{
    SECTION("Single QuadFilterUnit")
    {
        std::vector<sst::filters::QuadFilterUnitState *> pointers;
        for (int i = 0; i < 5000; ++i)
        {
            auto *f = new sst::filters::QuadFilterUnitState();
            REQUIRE(align_diff(f, 16) == 0);
            pointers.push_back(f);
            if (rand() % 100 > 70 && !pointers.empty())
            {
                for (auto *d : pointers)
                    delete d;
                pointers.clear();
            }
        }
        for (auto *d : pointers)
            delete d;
    }

    SECTION("Array of QuadFilterUnits")
    {
        int nqfus = 5;
        for (int i = 0; i < 5000; ++i)
        {
            auto *f = new sst::filters::QuadFilterUnitState[nqfus]();
            for (int j = 0; j < nqfus; ++j)
            {
                auto *q = &f[j];
                REQUIRE(align_diff(q, 16) == 0);
                if (j >= 1)
                {
                    auto *qp = &f[j - 1];
                    REQUIRE((size_t)q - (size_t)qp == sizeof(sst::filters::QuadFilterUnitState));
                }
            }
            delete[] f;
        }
    }
}

// A is just a test index to separate the classes
template <int A> struct CountAlloc
{
    CountAlloc()
    {
        alloc++;
        ct++;
    }
    ~CountAlloc() { ct--; }
    static int ct, alloc;
};
template <int A> int CountAlloc<A>::ct{0};
template <int A> int CountAlloc<A>::alloc{0};

TEST_CASE("Memory Pool Works", "[infra]")
{
    SECTION("Lots of random gets and returns")
    {
        {
            auto pool = std::make_unique<Surge::Memory::MemoryPool<CountAlloc<1>, 32, 4, 500>>();
            std::deque<CountAlloc<1> *> tmp;
            for (int i = 0; i < 100; ++i)
            {
                tmp.push_back(pool->getItem());
            }

            for (int i = 0; i < 100; ++i)
            {
                auto q = tmp.front();
                tmp.pop_front();
                pool->returnItem(q);
            }
        }
        REQUIRE(CountAlloc<1>::alloc == 100);
        REQUIRE(CountAlloc<1>::ct == 0);
    }

    SECTION("Resize Up")
    {
        {
            auto pool = std::make_unique<Surge::Memory::MemoryPool<CountAlloc<2>, 32, 4, 500>>();
            pool->setupPoolToSize(180);
        }
        REQUIRE(CountAlloc<2>::alloc == 180);
        REQUIRE(CountAlloc<2>::ct == 0);
    }

    SECTION("Resize Up, Reallocate Down")
    {
        {
            auto pool = std::make_unique<Surge::Memory::MemoryPool<CountAlloc<3>, 32, 4, 500>>();
            pool->setupPoolToSize(160);
            REQUIRE(CountAlloc<3>::ct == 160);
            pool->returnToPreAllocSize();
            REQUIRE(CountAlloc<3>::ct == 32);
        }
        REQUIRE(CountAlloc<3>::alloc == 160);
        REQUIRE(CountAlloc<3>::ct == 0);
    }

    SECTION("Resize Up Past Capacity Stops At Capacity")
    {
        {
            auto pool = std::make_unique<Surge::Memory::MemoryPool<CountAlloc<4>, 32, 4, 500>>();
            pool->setupPoolToSize(2000);
            REQUIRE(CountAlloc<4>::ct == 500);
            REQUIRE(pool->position == 500);
        }
        REQUIRE(CountAlloc<4>::alloc == 500);
        REQUIRE(CountAlloc<4>::ct == 0);
    }
}

TEST_CASE("Table Lookups Survive Non-Finite Input", "[infra]")
{
    auto surge = Surge::Headless::createSurge(44100, false);
    REQUIRE(surge);
    auto &s = surge->storage;

    for (auto x : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                   -std::numeric_limits<float>::infinity()})
    {
        INFO("input " << x);
        REQUIRE(std::isfinite(s.note_to_pitch(x)));
        REQUIRE(std::isfinite(s.note_to_pitch_inv(x)));
        REQUIRE(std::isfinite(s.note_to_pitch_ignoring_tuning(x)));
        REQUIRE(std::isfinite(s.note_to_pitch_inv_ignoring_tuning(x)));
        REQUIRE(std::isfinite(s.db_to_linear(x)));
        REQUIRE(std::isfinite(s.envelope_rate_lpf(x)));
        REQUIRE(std::isfinite(s.envelope_rate_linear(x)));
        REQUIRE(std::isfinite(s.envelope_rate_linear_nowrap(x)));

        float sn{0}, cs{0};
        s.note_to_omega(x, sn, cs);
        REQUIRE(std::isfinite(sn));
        REQUIRE(std::isfinite(cs));
        s.note_to_omega_ignoring_tuning(x, sn, cs, 44100);
        REQUIRE(std::isfinite(sn));
        REQUIRE(std::isfinite(cs));
    }
}

TEST_CASE("strnatcmp With Spaces", "[infra]")
{
    SECTION("Basic Comparison")
    {
        REQUIRE(strnatcmp("foo", "bar") == 1);
        REQUIRE(strnatcmp("bar", "foo") == -1);
        REQUIRE(strnatcmp("bar", "bar") == 0);
    }

    SECTION("Numbers Comparison")
    {
        REQUIRE(strnatcmp("1 foo", "2 foo") == -1);
        REQUIRE(strnatcmp("1 foo", "11 foo") == -1);
        REQUIRE(strnatcmp("1 foo", "91 foo") == -1);
        REQUIRE(strnatcmp("01 foo", "91 foo") == -1);
        REQUIRE(strnatcmp("91 foo", "1 foo") == 1);
        REQUIRE(strnatcmp("91 foo", "01 foo") == 1);
        REQUIRE(strnatcmp("91 foo", "001 foo") == 1);
        REQUIRE(strnatcmp("1 foo", "112 foo") == -1);
        REQUIRE(strnatcmp("91 foo", "112 foo") == -1);
        REQUIRE(strnatcmp("112 foo", "91 foo") == 1);
        REQUIRE(strnatcmp("01 foo", "2 foo") == -1);
        REQUIRE(strnatcmp("001 foo", "2 foo") == -1);
        REQUIRE(strnatcmp("001 foo", "002 foo") == -1);
        // Fix these one day
        // REQUIRE(strnatcmp("01 foo", "002 foo") == -1);
        // REQUIRE(strnatcmp("1 foo", "002 foo") == -1);
        // REQUIRE(strnatcmp("1 foo", "02 foo") == -1);
    }

    SECTION("Spaces vs Letters")
    {
        REQUIRE(strnatcmp("hello", "zebra") == -1);
        REQUIRE(strnatcmp("hello ", "zebra") == -1);
        REQUIRE(strnatcmp(" hello", "zebra") == -1);
        REQUIRE(strnatcmp("hello", " zebra") == -1);
        REQUIRE(strnatcmp("hello", "zebra ") == -1);
        REQUIRE(strnatcmp("hello", "z") == -1);
        REQUIRE(strnatcmp("hello", "z ") == -1);
        REQUIRE(strnatcmp("hello", " z") == -1);
        REQUIRE(strnatcmp(" hello", "z") == -1);
        REQUIRE(strnatcmp("hello ", "z") == -1);
    }

    SECTION("Central Spaces")
    {
        REQUIRE(strnatcmp("Spa Day", "SpaDay") == -1);
        REQUIRE(strnatcmp("SpaDay", "Spa Day") == 1);
    }

    SECTION("Doubled Spaces") { REQUIRE(strnatcmp("Spa  Day", "Spa Day") == 0); }
}

TEST_CASE("Template Patches are Rational", "[infra]")
{
    auto surge = Surge::Headless::createSurge(48000, true);

    int tempCat{-1};
    for (const auto &c : surge->storage.patch_category)
    {
        if (c.name == "Templates" && c.isFactory)
        {
            tempCat = c.internalid;
        }
    }
    REQUIRE(tempCat >= 0);

    int tested{0};
    int idx{0};
    for (auto &p : surge->storage.patch_list)
    {
        if (p.category == tempCat)
        {
            INFO("Testing " << p.name);

            surge->loadPatch(idx);

            for (int i = 0; i < 5; ++i)
                surge->process();

            auto &patch = surge->storage.getPatch();

            REQUIRE(patch.name == p.name);

            for (int sc = 0; sc < n_scenes; ++sc)
            {
                auto &scene = patch.scene[sc];
                // Make sure the filters and waveshapers aren't off in each scene
                REQUIRE(!scene.filterunit[0].type.deactivated);
                REQUIRE(!scene.filterunit[1].type.deactivated);
                REQUIRE(!scene.wsunit.type.deactivated);

                // Make sure at least one oscillator is not muted in each
                bool somethingOn = !scene.mute_o1.val.b || !scene.mute_o2.val.b ||
                                   !scene.mute_o3.val.b || !scene.mute_noise.val.b;
                REQUIRE(somethingOn);
            }
            tested++;
        }
        ++idx;
    }
    REQUIRE(tested);
}

TEST_CASE("User Data Path Override", "[infra]")
{
    SECTION("Set and Get User Data Path Override")
    {
        auto surge = Surge::Headless::createSurge(48000, false);
        REQUIRE(surge);

        // Get the original user data path
        auto originalPath = surge->storage.userDataPath;

        // Test setting a custom path
        fs::path testPath = surge->storage.localAppDataPath / "test_user_data";
        surge->storage.setOverridenUserPath(&testPath);

        // Verify the override file was created
        auto overrideFile = surge->storage.localAppDataPath / "surgeUserDirectoryLocation.xml";
        REQUIRE(fs::exists(overrideFile));

        // Read back the overridden path
        auto overriddenPath = surge->storage.getOverridenUserPath();

        // Note: getOverridenUserPath returns empty if the path doesn't exist
        // So we just verify the file was written
        INFO("Override file created at: " << overrideFile.u8string());

        // Test clearing the override
        surge->storage.setOverridenUserPath(nullptr);
        REQUIRE(!fs::exists(overrideFile));

        // Verify getting override returns empty when file is removed
        auto clearedPath = surge->storage.getOverridenUserPath();
        REQUIRE(clearedPath.empty());
    }

    SECTION("Override Path With Existing Directory")
    {
        auto surge = Surge::Headless::createSurge(48000, false);
        REQUIRE(surge);

        // Use a path that exists (the local app data path itself)
        fs::path existingPath = surge->storage.localAppDataPath;
        surge->storage.setOverridenUserPath(&existingPath);

        // Read it back - should return the path since it exists
        auto retrievedPath = surge->storage.getOverridenUserPath();
        REQUIRE(retrievedPath == existingPath);

        // Clean up
        surge->storage.setOverridenUserPath(nullptr);
    }
}

TEST_CASE("Surge Common Binary Resources", "[infra]")
{
    // Files bundled into the surge-common-binary CMakeRC archive. The leaf
    // names must match cmrc_add_resource_library() in src/common/CMakeLists.txt.
    static const std::vector<std::string> bundled = {
        "configuration.xml",      "memoryWavetable.wt",  "oscspecification.html",
        "paramdocumentation.xml", "README_UserArea.txt", "windows.wt",
    };

    SECTION("Each bundled resource loads non-empty")
    {
        for (const auto &name : bundled)
        {
            INFO("resource: " << name);
            auto res = Surge::Storage::getSurgeCommonBinaryResource(name);
            REQUIRE(res.has_value());
            REQUIRE(!res->empty());
        }
    }

    SECTION("Bundled bytes match the on-disk source file when reachable")
    {
        // Tests run with WORKING_DIRECTORY=${SURGE_SOURCE_DIR} under ctest, so
        // resources/surge-shared/<name> is reachable. If invoked from another
        // cwd, skip the byte-compare for that file rather than fail.
        for (const auto &name : bundled)
        {
            INFO("resource: " << name);
            fs::path onDisk = fs::path("resources") / "surge-shared" / name;
            if (!fs::exists(onDisk))
            {
                WARN("Skipping byte-compare; source file not reachable from cwd: "
                     << onDisk.u8string());
                continue;
            }
            std::ifstream ifs(onDisk, std::ios::binary);
            REQUIRE(ifs.good());
            std::vector<char> diskBytes((std::istreambuf_iterator<char>(ifs)),
                                        std::istreambuf_iterator<char>());

            auto res = Surge::Storage::getSurgeCommonBinaryResource(name);
            REQUIRE(res.has_value());
            REQUIRE(res->size() == diskBytes.size());
            REQUIRE(*res == diskBytes);
        }
    }

    SECTION("Missing resource returns nullopt and does not throw")
    {
        std::optional<std::vector<char>> res;
        REQUIRE_NOTHROW(res = Surge::Storage::getSurgeCommonBinaryResource(
                            "definitely_not_a_real_resource.xyz"));
        REQUIRE(!res.has_value());

        REQUIRE_NOTHROW(res = Surge::Storage::getSurgeCommonBinaryResource(""));
        REQUIRE(!res.has_value());
    }
}