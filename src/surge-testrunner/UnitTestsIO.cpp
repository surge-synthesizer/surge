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
#include <regex>

#include "HeadlessUtils.h"
#include "Player.h"

#include "catch2/catch_amalgamated.hpp"

#include "UnitTestUtilities.h"
#include "WavetableScriptEvaluator.h"
#include "dsp/oscillators/WavetableOscillator.h"
#include "dsp/oscillators/WindowOscillator.h"
#include "PatchFileHeaderStructs.h"
#include "sst/basic-blocks/mechanics/endian-ops.h"

namespace mech = sst::basic_blocks::mechanics;

#include <chrono>
#include <thread>

#include "UserDefaults.h"
#include <unordered_map>

using namespace Surge::Test;
using namespace std::chrono_literals;

TEST_CASE("We Can Read Wavetables", "[io]")
{
    /*
    ** ToDo:
    ** .wt file
    ** oneshot
    ** srgmarkers
    ** etc
    */
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    std::string metadata;

    SECTION("Wavetable.wav")
    {
        auto wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
        surge->storage.load_wt_wav_portable("resources/test-data/wav/Wavetable.wav", wt, metadata);
        REQUIRE(wt->size == 2048);
        REQUIRE(wt->n_tables == 256);
        REQUIRE((wt->flags & wtf_is_sample) == 0);
    }

    SECTION("05_BELL.WAV")
    {
        auto wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
        surge->storage.load_wt_wav_portable("resources/test-data/wav/05_BELL.WAV", wt, metadata);
        REQUIRE(wt->size == 2048);
        REQUIRE(wt->n_tables == 33);
        REQUIRE((wt->flags & wtf_is_sample) == 0);
    }

    SECTION("pluckalgo.wav")
    {
        auto wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
        surge->storage.load_wt_wav_portable("resources/test-data/wav/pluckalgo.wav", wt, metadata);
        REQUIRE(wt->size == 2048);
        REQUIRE(wt->n_tables == 9);
        REQUIRE((wt->flags & wtf_is_sample) == 0);
    }
}

namespace
{
// assembles a RIFF file a chunk at a time, so each case can be malformed on purpose
struct TestWav
{
    std::ostringstream body;

    void tag(const char *c) { body.write(c, 4); }
    void u16(uint16_t v)
    {
        body.put((char)(v & 0xFF));
        body.put((char)((v >> 8) & 0xFF));
    }
    void u32(uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            body.put((char)((v >> (8 * i)) & 0xFF));
    }

    // 32 bit IEEE float, which is one of the two formats the loader accepts
    void fmtChunk(uint16_t channels = 1)
    {
        tag("fmt ");
        u32(16);
        u16(3);
        u16(channels);
        u32(44100);
        u32(44100 * 4);
        u16(4);
        u16(32);
    }

    // the 2048 sample frame marker, which is what gives the loader a loop length
    void clmChunk()
    {
        tag("clm ");
        u32(8);
        body.write("<!>2048", 7);
        body.put(0);
    }

    void dataChunk(uint32_t bytes)
    {
        tag("data");
        u32(bytes);
        for (uint32_t i = 0; i < bytes; ++i)
            body.put(0);
    }

    fs::path write(const std::string &name, const char *form = "WAVE")
    {
        auto p = fs::temp_directory_path() / name;
        std::ofstream o(p, std::ios::binary);
        auto b = body.str();

        o.write("RIFF", 4);
        for (int i = 0; i < 4; ++i)
            o.put((char)(((4 + b.size()) >> (8 * i)) & 0xFF));
        o.write(form, 4);
        o.write(b.data(), b.size());

        return p;
    }
};

struct WavErrorCatcher : SurgeStorage::ErrorListener
{
    std::string message;
    void onSurgeError(const std::string &msg, const std::string &title,
                      const SurgeStorage::ErrorType &type) override
    {
        message = msg;
    }
};

bool loadTestWav(const fs::path &p, std::string &md, std::string *error = nullptr)
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    WavErrorCatcher ec;
    surge->storage.addErrorListener(&ec);

    auto *wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
    bool loaded{true};

    REQUIRE_NOTHROW(loaded = surge->storage.load_wt_wav_portable(path_to_string(p), wt, md));

    surge->storage.removeErrorListener(&ec);

    if (error)
        *error = ec.message;

    return loaded;
}

// a zstd frame whose header declares `claimed` bytes while carrying one
std::vector<unsigned char> zstdFrameClaiming(uint64_t claimed)
{
    std::vector<unsigned char> f{0x28, 0xB5, 0x2F, 0xFD}; // zstd magic
    f.push_back(0xE0);                                    // single segment, 8 byte size field

    for (int i = 0; i < 8; ++i)
        f.push_back((unsigned char)((claimed >> (8 * i)) & 0xFF));

    for (unsigned char c : {0x09, 0x00, 0x00}) // one raw block, last, one byte
        f.push_back(c);
    f.push_back(0x41);

    return f;
}
} // namespace

TEST_CASE("WAV with a zero channel count", "[io]")
{
    // the sample count divides by numChannels, which nothing validated
    TestWav w;
    w.fmtChunk(0);
    w.dataChunk(16);

    std::string md;
    auto f = w.write("surge_wav_zero_channels.wav");

    // a file we cannot size should be refused, not sized to zero and carried on with
    REQUIRE(!loadTestWav(f, md));
    fs::remove(f);
}

TEST_CASE("Malformed WAV chunks are refused", "[io]")
{
    // cases where a chunk's declared size disagrees with what its branch reads
    std::string md;

    SECTION("a RIFF container which is not a WAVE")
    {
        // an AVI shares the outer RIFF header, so only the form type tells them apart
        TestWav w;
        w.fmtChunk();
        w.clmChunk();
        w.dataChunk(8192);

        auto f = w.write("surge_wav_avi_form.wav", "AVI ");
        REQUIRE(!loadTestWav(f, md));
        fs::remove(f);
    }

    SECTION("a format chunk too short to describe a format")
    {
        TestWav w;
        w.tag("fmt ");
        w.u32(0);

        auto f = w.write("surge_wav_empty_fmt.wav");
        REQUIRE(!loadTestWav(f, md));
        fs::remove(f);
    }

    // already refused, but the message blamed the wrong thing
    SECTION("a data chunk with no format chunk to size it")
    {
        TestWav w;
        w.clmChunk();
        w.dataChunk(8192);

        std::string err;
        auto f = w.write("surge_wav_no_fmt.wav");

        REQUIRE(!loadTestWav(f, md, &err));
        REQUIRE_THAT(err, Catch::Matchers::ContainsSubstring("no format chunk"));
        fs::remove(f);
    }

    SECTION("a WAVE carrying metadata but no format chunk and no data")
    {
        TestWav w;
        w.clmChunk();

        std::string err;
        auto f = w.write("surge_wav_only_clm.wav");

        REQUIRE(!loadTestWav(f, md, &err));
        REQUIRE_THAT(err, Catch::Matchers::ContainsSubstring("no format chunk"));
        fs::remove(f);
    }

    // The metadata chunks are optional, so a truncated one should be stepped over and
    // the rest of the file should still load rather than being rejected outright.
    SECTION("a cue chunk declaring more cue points than it holds")
    {
        TestWav w;
        w.fmtChunk();
        w.tag("cue ");
        w.u32(4);
        w.u32(0x0FFFFFFF);
        w.clmChunk();
        w.dataChunk(8192);

        auto f = w.write("surge_wav_overlarge_cue.wav");
        REQUIRE(loadTestWav(f, md));
        fs::remove(f);
    }

    SECTION("a sample chunk too short to hold its header")
    {
        TestWav w;
        w.fmtChunk();
        w.tag("smpl");
        w.u32(4);
        w.u32(0);
        w.clmChunk();
        w.dataChunk(8192);

        auto f = w.write("surge_wav_short_smpl.wav");
        REQUIRE(loadTestWav(f, md));
        fs::remove(f);
    }

    SECTION("a surge chunk too short to hold its length")
    {
        TestWav w;
        w.fmtChunk();
        w.tag("srge");
        w.u32(0);
        w.clmChunk();
        w.dataChunk(8192);

        auto f = w.write("surge_wav_short_srge.wav");
        REQUIRE(loadTestWav(f, md));
        fs::remove(f);
    }

    SECTION("metadata which is not null terminated")
    {
        // the chunk is exactly the bytes it declares, so the string has to stop there
        TestWav w;
        w.fmtChunk();
        w.tag("wtmd");
        w.u32(8);
        w.body.write("ABCDEFGH", 8);
        w.clmChunk();
        w.dataChunk(8192);

        auto f = w.write("surge_wav_unterminated_wtmd.wav");
        REQUIRE(loadTestWav(f, md));
        REQUIRE(md == "ABCDEFGH");
        fs::remove(f);
    }
}

TEST_CASE("Wavetable headers are range checked before allocating", "[io]")
{
    // the buffer is sized from the header counts, so range check them first
    auto writeWt = [](const std::string &name, uint32_t nSamples, uint16_t nTables,
                      uint16_t flags) {
        auto p = fs::temp_directory_path() / name;
        std::ofstream o(p, std::ios::binary);

        o.write("vawt", 4);
        for (int i = 0; i < 4; ++i)
            o.put((char)((nSamples >> (8 * i)) & 0xFF));
        for (int i = 0; i < 2; ++i)
            o.put((char)((nTables >> (8 * i)) & 0xFF));
        for (int i = 0; i < 2; ++i)
            o.put((char)((flags >> (8 * i)) & 0xFF));

        return p;
    };

    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    auto *wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
    std::string md;

    SECTION("a float wavetable claiming the maximum of both counts")
    {
        auto f = writeWt("surge_wt_huge_f32.wt", 0x7FFFFFFF, 0x7FFF, 0);
        bool loaded{true};

        REQUIRE_NOTHROW(loaded = surge->storage.load_wt_wt(path_to_string(f), wt, md));
        REQUIRE(!loaded);
        fs::remove(f);
    }

    SECTION("the same header on the int16 path")
    {
        auto f = writeWt("surge_wt_huge_i16.wt", 0x7FFFFFFF, 0x7FFF, wtf_int16);
        bool loaded{true};

        REQUIRE_NOTHROW(loaded = surge->storage.load_wt_wt(path_to_string(f), wt, md));
        REQUIRE(!loaded);
        fs::remove(f);
    }
}

TEST_CASE("Truncated patches are refused before they are read", "[io]")
{
    // load_patch read the whole 32 byte header after checking only datasize > 4
    auto build = [](size_t sz, uint32_t xmlsize, uint32_t wt00) {
        char *b = (char *)malloc(sz);

        memset(b, 0, sz);
        memcpy(b, "sub3", 4);

        for (int i = 0; i < 4 && (size_t)(4 + i) < sz; ++i)
            b[4 + i] = (char)((xmlsize >> (8 * i)) & 0xFF);
        for (int i = 0; i < 4 && (size_t)(8 + i) < sz; ++i)
            b[8 + i] = (char)((wt00 >> (8 * i)) & 0xFF);

        return b;
    };

    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    SECTION("a patch shorter than its own header")
    {
        char *b = build(8, 0, 0);

        REQUIRE_NOTHROW(surge->loadRaw(b, 8, false));
        free(b);
    }

    SECTION("a wavetable header sitting exactly at the end")
    {
        // xmlsize of 0 leaves dr on end, which the old start-pointer check allowed
        char *b = build(32, 0, 64);

        REQUIRE_NOTHROW(surge->loadRaw(b, 32, false));
        free(b);
    }

    SECTION("a wavetable header whose frames are not present")
    {
        // BuildWT copies per the header counts, not wtsize: 16k out of 16 bytes
        const size_t sz = 32 + 12 + 16;
        char *b = build(sz, 0, 12 + 16);
        char *w = b + 32;

        memcpy(w, "vawt", 4);

        uint32_t nsamples = 4096;
        uint16_t ntables = 1, flags = 0;

        for (int i = 0; i < 4; ++i)
            w[4 + i] = (char)((nsamples >> (8 * i)) & 0xFF);
        for (int i = 0; i < 2; ++i)
            w[8 + i] = (char)((ntables >> (8 * i)) & 0xFF);
        for (int i = 0; i < 2; ++i)
            w[10 + i] = (char)((flags >> (8 * i)) & 0xFF);

        REQUIRE_NOTHROW(surge->loadRaw(b, (int)sz, false));
        free(b);
    }
}

TEST_CASE("Arbitrary block storage does not trust its declared size", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    // ~17.6 TB, against a cap of 256 MB
    auto f = zstdFrameClaiming(0x0000100000000000ULL);
    unsigned int consumed{1};

    REQUIRE_NOTHROW(consumed =
                        surge->storage.getPatch().load_arbitrary_block_storage(f.data(), f.size()));
    REQUIRE(consumed == 0);
}

namespace
{
std::string patchXmlOf(SurgeSynthesizer *s)
{
    void *d = nullptr;
    auto sz = s->storage.getPatch().save_xml(&d);
    std::string res((const char *)d, sz);
    free(d);
    return res;
}

// as a host restoring plugin state would
void loadPatchXml(SurgeSynthesizer *s, const std::string &xml)
{
    std::vector<char> blob(sizeof(sst::io::patch_header) + xml.size(), 0);
    auto *ph = (sst::io::patch_header *)blob.data();
    memcpy(ph->tag, "sub3", 4);
    ph->xmlsize = mech::endian_write_int32LE((uint32_t)xml.size());
    memcpy(blob.data() + sizeof(sst::io::patch_header), xml.data(), xml.size());
    s->loadRaw(blob.data(), (int)blob.size(), false);
}

std::string withParamAttributes(const std::string &xml, const Parameter &p,
                                const std::string &attrs)
{
    auto nm = std::string("<") + p.get_storage_name();
    std::regex re(nm + " [^>]*?(/?)>");
    auto n =
        std::distance(std::sregex_iterator(xml.begin(), xml.end(), re), std::sregex_iterator());
    REQUIRE(n == 1);
    return std::regex_replace(xml, re, nm + " " + attrs + "$1>",
                              std::regex_constants::format_first_only);
}

void playAndRun(SurgeSynthesizer *s)
{
    s->playNote(0, 60, 127, 0);
    for (int i = 0; i < 20; ++i)
        s->process();
    s->releaseNote(0, 60, 0);
    for (int i = 0; i < 20; ++i)
        s->process();
}
} // namespace

TEST_CASE("Patches carrying out of range values load safely", "[io]")
{
    auto src = Surge::Headless::createSurge(44100);
    auto dst = Surge::Headless::createSurge(44100);
    REQUIRE(src.get());
    REQUIRE(dst.get());

    auto &sp = src->storage.getPatch();
    auto &dp = dst->storage.getPatch();

    SECTION("a polyphony limit far above the maximum, with a string oscillator")
    {
        // sizes the string delay line pool, which has a fixed capacity
        sp.scene[0].osc[0].type.val.i = ot_string;
        sp.polylimit.val.i = 2000;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        REQUIRE(dp.polylimit.val.i == 64);
        playAndRun(dst.get());
    }

    SECTION("a polyphony limit far above the maximum, with a twist oscillator")
    {
        sp.scene[0].osc[0].type.val.i = ot_twist;
        sp.polylimit.val.i = 2000;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        REQUIRE(dp.polylimit.val.i == 64);
        playAndRun(dst.get());
    }

    SECTION("a negative polyphony limit")
    {
        sp.scene[0].osc[0].type.val.i = ot_string;
        sp.polylimit.val.i = -5;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        REQUIRE(dp.polylimit.val.i == 2);
        playAndRun(dst.get());
    }

    SECTION("a filter type past the end of the filter tables")
    {
        sp.scene[0].filterunit[0].type.val.i = 1000;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        auto t = dp.scene[0].filterunit[0].type.val.i;
        REQUIRE(t >= 0);
        REQUIRE(t < sst::filters::num_filter_types);
        playAndRun(dst.get());
    }

    SECTION("a filter block configuration with no processing routine")
    {
        sp.scene[0].filterblock_configuration.val.i = 8;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        auto c = dp.scene[0].filterblock_configuration.val.i;
        REQUIRE(c >= 0);
        REQUIRE(c < n_filter_configs);
        playAndRun(dst.get());
    }

    SECTION("a switch stored as an integer other than 0 or 1")
    {
        auto it = std::find_if(sp.param_ptr.begin(), sp.param_ptr.end(), [](auto *p) {
            return p->valtype == vt_bool && p->ctrltype != ct_none;
        });
        REQUIRE(it != sp.param_ptr.end());
        auto idx = std::distance(sp.param_ptr.begin(), it);

        auto xml = withParamAttributes(patchXmlOf(src.get()), **it, "type=\"0\" value=\"254\"");
        loadPatchXml(dst.get(), xml);

        REQUIRE(dp.param_ptr[idx]->val.i == 1);
    }

    SECTION("a float parameter streamed as an integer whose bits are NaN")
    {
        auto xml = withParamAttributes(patchXmlOf(src.get()), sp.volume, "type=\"0\" value=\"-1\"");
        loadPatchXml(dst.get(), xml);

        REQUIRE(std::isfinite(dp.volume.val.f));
        REQUIRE(dp.volume.val.f == dp.volume.val_default.f);
    }

    SECTION("an effect parameter streamed as an integer whose bits are NaN")
    {
        // effect parameters only get their types once the effect is respawned on load
        sp.fx[0].type.val.i = fxt_freqshift;
        auto xml =
            withParamAttributes(patchXmlOf(src.get()), sp.fx[0].p[0], "type=\"0\" value=\"-1\"");
        loadPatchXml(dst.get(), xml);

        REQUIRE(dp.fx[0].p[0].ctrltype != ct_none);
        REQUIRE(std::isfinite(dp.fx[0].p[0].val.f));
        playAndRun(dst.get());
    }

    SECTION("an oscillator type past the last oscillator")
    {
        sp.scene[0].osc[0].type.val.i = 1000;
        loadPatchXml(dst.get(), patchXmlOf(src.get()));

        auto t = dp.scene[0].osc[0].type.val.i;
        REQUIRE(t >= 0);
        REQUIRE(t < n_osc_types);

        // the parameters must be typed for the oscillator that will play
        auto ref = Surge::Headless::createSurge(44100);
        auto &rp = ref->storage.getPatch();
        rp.scene[0].osc[0].type.val.i = t;
        rp.update_controls(false, &rp.scene[0].osc[0]);
        for (int i = 0; i < n_osc_params; ++i)
        {
            INFO("param " << i);
            REQUIRE(dp.scene[0].osc[0].p[i].ctrltype == rp.scene[0].osc[0].p[i].ctrltype);
        }
        playAndRun(dst.get());
    }

    SECTION("an effect type past the last effect")
    {
        // the effect's own values are only checked if it spawns while loading
        sp.fx[0].type.val.i = 1000;
        auto xml =
            withParamAttributes(patchXmlOf(src.get()), sp.fx[0].p[0], "type=\"0\" value=\"-1\"");
        loadPatchXml(dst.get(), xml);

        auto t = dp.fx[0].type.val.i;
        REQUIRE(t > fxt_off);
        REQUIRE(t < n_fx_types);
        REQUIRE(dp.fx[0].p[0].valtype == vt_float);
        REQUIRE(std::isfinite(dp.fx[0].p[0].val.f));
        playAndRun(dst.get());
    }

    SECTION("a formula element with no formula")
    {
        sp.scene[0].lfo[0].shape.val.i = lt_formula;
        auto expected = sp.formulamods[0][0].formulaString;
        auto xml = patchXmlOf(src.get());
        std::regex re("(<formula scene=\"0\" i=\"0\"[^>]*?) formula=\"[^\"]*\"");
        REQUIRE(std::regex_search(xml, re));
        xml = std::regex_replace(xml, re, "$1", std::regex_constants::format_first_only);

        REQUIRE_NOTHROW(dp.load_xml(xml.c_str(), xml.size(), false));
        REQUIRE(dp.formulamods[0][0].formulaString == expected);
    }
}

namespace
{
const std::string firstMsegTag{"<mseg scene=\"0\" i=\"0\""};

std::string withMsegAttribute(std::string xml, const std::string &name, const std::string &value)
{
    auto tag = xml.find(firstMsegTag);
    REQUIRE(tag != std::string::npos);
    auto key = " " + name + "=\"";
    auto at = xml.find(key, tag);
    REQUIRE(at != std::string::npos);
    REQUIRE(at < xml.find('>', tag));
    auto start = at + key.size();
    xml.replace(start, xml.find('"', start) - start, value);
    return xml;
}

std::string withMsegSegments(std::string xml, const std::string &segments)
{
    const std::string open{"<segments>"};
    auto tag = xml.find(firstMsegTag);
    REQUIRE(tag != std::string::npos);
    auto from = xml.find(open, tag);
    auto to = xml.find("</segments>", tag);
    REQUIRE(from != std::string::npos);
    REQUIRE(to != std::string::npos);
    from += open.size();
    xml.replace(from, to - from, segments);
    return xml;
}

std::string msegSegment(int type)
{
    return "<segment duration=\"0.1\" v0=\"0.5\" nv1=\"0\" cpduration=\"0.5\" cpv=\"0\" type=\"" +
           std::to_string(type) + "\" />";
}
} // namespace

TEST_CASE("Patches carrying malformed MSEGs load safely", "[io]")
{
    auto src = Surge::Headless::createSurge(44100);
    auto dst = Surge::Headless::createSurge(44100);
    REQUIRE(src);
    REQUIRE(dst);

    auto &sp = src->storage.getPatch();
    sp.scene[0].lfo[0].shape.val.i = lt_mseg;
    // routed so playing a note runs the MSEG
    REQUIRE(src->setModDepth01(sp.scene[0].osc[0].pitch.id, ms_lfo1, 0, 0, 0.1));
    auto xml = patchXmlOf(src.get());
    auto &dm = dst->storage.getPatch().msegs[0][0];
    const auto linear = (int)MSEGStorage::segment::LINEAR;

    SECTION("more segments than an MSEG holds")
    {
        std::string segs;
        for (int i = 0; i < max_msegs + 44; ++i)
        {
            segs += msegSegment(linear);
        }
        auto bad = withMsegAttribute(withMsegSegments(xml, segs), "activeSegments",
                                     std::to_string(max_msegs + 44));
        loadPatchXml(dst.get(), bad);

        REQUIRE(dm.n_activeSegments == max_msegs);
        playAndRun(dst.get());
    }

    SECTION("a segment count beyond the segments present")
    {
        auto bad =
            withMsegAttribute(withMsegSegments(xml, msegSegment(linear) + msegSegment(linear)),
                              "activeSegments", "100000");
        loadPatchXml(dst.get(), bad);

        REQUIRE(dm.n_activeSegments == 2);
        playAndRun(dst.get());
    }

    SECTION("a negative segment count")
    {
        auto bad =
            withMsegAttribute(withMsegSegments(xml, msegSegment(linear) + msegSegment(linear)),
                              "activeSegments", "-5");
        loadPatchXml(dst.get(), bad);

        REQUIRE(dm.n_activeSegments == 2);
        playAndRun(dst.get());
    }

    SECTION("segment and mode values outside their enums")
    {
        auto bad = withMsegSegments(xml, msegSegment(99) + msegSegment(-3));
        bad = withMsegAttribute(bad, "activeSegments", "2");
        bad = withMsegAttribute(bad, "endpointMode", "0");
        bad = withMsegAttribute(bad, "editMode", "5");
        bad = withMsegAttribute(bad, "loopMode", "7");
        loadPatchXml(dst.get(), bad);

        REQUIRE(dm.n_activeSegments == 2);
        for (int i = 0; i < 2; ++i)
        {
            auto t = (int)dm.segments[i].type;
            REQUIRE(t >= (int)MSEGStorage::segment::LINEAR);
            REQUIRE(t <= (int)MSEGStorage::segment::RATCHET_8);
        }
        auto ep = (int)dm.endpointMode;
        REQUIRE((ep == MSEGStorage::LOCKED || ep == MSEGStorage::FREE));
        auto em = (int)dm.editMode;
        REQUIRE((em == MSEGStorage::ENVELOPE || em == MSEGStorage::LFO));
        auto lm = (int)dm.loopMode;
        REQUIRE(lm >= (int)MSEGStorage::ONESHOT);
        REQUIRE(lm <= (int)MSEGStorage::GATED_LOOP);
        playAndRun(dst.get());
    }
}

namespace
{
std::string withStepSeqAttribute(std::string xml, const std::string &name, const std::string &value)
{
    const std::string firstSequenceTag{"<sequence scene=\"0\" i=\"0\""};
    auto tag = xml.find(firstSequenceTag);
    REQUIRE(tag != std::string::npos);
    auto key = " " + name + "=\"";
    auto at = xml.find(key, tag);
    REQUIRE(at != std::string::npos);
    REQUIRE(at < xml.find('>', tag));
    auto start = at + key.size();
    xml.replace(start, xml.find('"', start) - start, value);
    return xml;
}
} // namespace

TEST_CASE("Patches carrying malformed step sequences load safely", "[io]")
{
    auto src = Surge::Headless::createSurge(44100);
    auto dst = Surge::Headless::createSurge(44100);
    REQUIRE(src);
    REQUIRE(dst);

    auto &sp = src->storage.getPatch();
    sp.scene[0].lfo[0].shape.val.i = lt_stepseq;
    // a nonzero step is streamed, so there is a value to corrupt
    sp.stepsequences[0][0].steps[0] = 0.5f;
    // routed so playing a note runs the sequence
    REQUIRE(src->setModDepth01(sp.scene[0].osc[0].pitch.id, ms_lfo1, 0, 0, 0.1));
    auto xml = patchXmlOf(src.get());
    auto &ds = dst->storage.getPatch().stepsequences[0][0];

    SECTION("loop points outside the sequence")
    {
        auto bad = withStepSeqAttribute(xml, "loop_start", "-1");
        bad = withStepSeqAttribute(bad, "loop_end", "1000");
        loadPatchXml(dst.get(), bad);

        REQUIRE(ds.loop_start == 0);
        REQUIRE(ds.loop_end == n_stepseqsteps - 1);
        playAndRun(dst.get());
    }

    SECTION("loop points at the ends of an int")
    {
        auto bad = withStepSeqAttribute(xml, "loop_start", "2147483647");
        bad = withStepSeqAttribute(bad, "loop_end", "-2147483648");
        loadPatchXml(dst.get(), bad);

        REQUIRE(ds.loop_start == n_stepseqsteps - 1);
        REQUIRE(ds.loop_end == 0);
        playAndRun(dst.get());
    }

    SECTION("a step value too large for a float")
    {
        loadPatchXml(dst.get(), withStepSeqAttribute(xml, "s0", "1e300"));

        REQUIRE(std::isfinite(ds.steps[0]));
        REQUIRE(ds.steps[0] >= -1.f);
        REQUIRE(ds.steps[0] <= 1.f);
        playAndRun(dst.get());
    }

    SECTION("a step value outside the range the editor allows")
    {
        loadPatchXml(dst.get(), withStepSeqAttribute(xml, "s0", "-7.5"));

        REQUIRE(ds.steps[0] == -1.f);
    }
}

TEST_CASE("All Factory Wavetables Are Loadable", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100, true);
    REQUIRE(surge.get());
    for (auto p : surge->storage.wt_list)
    {
        // Skip .wtscript files
        if (p.path.extension() == ".wtscript")
        {
            continue;
        }
        // Skip user folder
        if (!surge->storage.wt_category[p.category].isFactory)
        {
            continue;
        }
        auto wt = &(surge->storage.getPatch().scene[0].osc[0].wt);
        wt->size = -1;
        wt->n_tables = -1;
        surge->storage.load_wt(path_to_string(p.path), wt,
                               &(surge->storage.getPatch().scene[0].osc[0]));
        REQUIRE(wt->size > 0);
        REQUIRE(wt->n_tables > 0);
    }
}

#if HAS_LUA
TEST_CASE("All Factory .wtscript Files Validate", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100, true);
    REQUIRE(surge.get());

    auto la = std::make_unique<Surge::WavetableScript::LuaWTEvaluator>();
    auto oscdata = &(surge->storage.getPatch().scene[0].osc[0]);

    for (auto p : surge->storage.wt_list)
    {
        // Skip non .wtscript files
        if (p.path.extension() != ".wtscript")
        {
            continue;
        }
        // Skip user folder
        if (!surge->storage.wt_category[p.category].isFactory)
        {
            continue;
        }
        INFO("Loading wtscript " << p.path);

        oscdata->wavetable_display_name = "";
        REQUIRE(la->loadWtscriptForTesting(p.path, &surge->storage, oscdata));
        REQUIRE(oscdata->wavetable_display_name != "");
    }
}

TEST_CASE("Wavetable script snapshots do not trust their declared size", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100, true);
    REQUIRE(surge.get());

    // a real factory script, so the snapshot blob is the only suspect part
    fs::path src;
    for (const auto &p : surge->storage.wt_list)
    {
        if (p.path.extension() == ".wtscript" && surge->storage.wt_category[p.category].isFactory)
        {
            src = p.path;
            break;
        }
    }
    REQUIRE(!src.empty());

    std::ifstream in(src, std::ios::binary | std::ios::ate);
    REQUIRE(in);
    std::vector<char> xml(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    in.read(xml.data(), xml.size());
    in.close();

    auto blob = zstdFrameClaiming(0x0000100000000000ULL); // ~17.6 TB, against a cap of 256 MB
    auto f = fs::temp_directory_path() / "surge_wtscript_huge_snapshot.wtscript";

    {
        std::ofstream o(f, std::ios::binary);
        o.write("wts1", 4);

        for (auto v : {(uint32_t)xml.size(), (uint32_t)blob.size()})
            for (int i = 0; i < 4; ++i)
                o.put((char)((v >> (8 * i)) & 0xFF));

        o.write(xml.data(), xml.size());
        o.write((const char *)blob.data(), blob.size());
    }

    auto la = std::make_unique<Surge::WavetableScript::LuaWTEvaluator>();
    auto oscdata = &(surge->storage.getPatch().scene[0].osc[0]);
    bool loaded{false};

    // the script still loads, the snapshot blob is the only thing refused
    REQUIRE_NOTHROW(loaded = la->loadWtscriptForTesting(f, &surge->storage, oscdata));
    REQUIRE(loaded);
    REQUIRE(!oscdata->wtSnapshots[0]);

    fs::remove(f);
}
#endif

TEST_CASE("All Patches Are Loadable", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100, true);
    REQUIRE(surge.get());
    int i = 0;
    for (auto p : surge->storage.patch_list)
    {
        INFO("Loading patch [" << p.name << "] from ["
                               << surge->storage.patch_category[p.category].name << " / isFactory="
                               << surge->storage.patch_category[p.category].isFactory << "]");
        surge->loadPatch(i);
        ++i;

        // A tiny oddity that the surge state pops up if we have tuning patches in the
        // library so
        surge->storage.remapToConcertCKeyboard();
        surge->storage.retuneTo12TETScaleC261Mapping();
    }
}

TEST_CASE("DAW Streaming And Unstreaming", "[io][mpe][tun]")
{
    // The basic plan of attack is, in a section, set up two surges,
    // stream onto data on the first and off of data on the second
    // and voila

    auto fromto = [](std::shared_ptr<SurgeSynthesizer> src,
                     std::shared_ptr<SurgeSynthesizer> dest) {
        void *d = nullptr;
        src->populateDawExtraState();
        auto sz = src->saveRaw(&d);
        REQUIRE(src->storage.getPatch().dawExtraState.isPopulated);

        dest->loadRaw(d, sz, false);
        dest->loadFromDawExtraState();
        REQUIRE(dest->storage.getPatch().dawExtraState.isPopulated);

        // Why does this crash macos?
        // if(d) free(d);
    };

    SECTION("MPE Enabled State Saves")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        REQUIRE(surgeSrc->mpeEnabled == false);
        REQUIRE(surgeDest->mpeEnabled == false);

        surgeSrc->mpeEnabled = true;
        REQUIRE(surgeDest->mpeEnabled == false);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeDest->mpeEnabled == true);

        surgeSrc->mpeEnabled = false;
        REQUIRE(surgeSrc->mpeEnabled == false);
        REQUIRE(surgeDest->mpeEnabled == true);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeSrc->mpeEnabled == false);
        REQUIRE(surgeDest->mpeEnabled == false);
    }

    SECTION("MPE Pitch Bend State Saves")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        // I purposefully use two values here which are not my default
        auto v1 = 54;
        auto v2 = 13;

        // Test from defaulted dest
        surgeSrc->storage.mpePitchBendRange = v2;
        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeDest->storage.mpePitchBendRange == v2);

        // Test from set dest
        surgeSrc->storage.mpePitchBendRange = v1;
        surgeDest->storage.mpePitchBendRange = v1;
        REQUIRE(surgeSrc->storage.mpePitchBendRange == v1);
        REQUIRE(surgeDest->storage.mpePitchBendRange == v1);

        surgeSrc->storage.mpePitchBendRange = v2;
        REQUIRE(surgeSrc->storage.mpePitchBendRange == v2);
        REQUIRE(surgeDest->storage.mpePitchBendRange == v1);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeDest->storage.mpePitchBendRange == v2);
    }

    SECTION("Everything Standard Stays Standard")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);
        REQUIRE(surgeSrc->storage.isStandardTuning);
        REQUIRE(surgeSrc->storage.isStandardMapping);
        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeSrc->storage.isStandardTuning);
        REQUIRE(surgeSrc->storage.isStandardMapping);
        REQUIRE(surgeDest->storage.isStandardTuning);
        REQUIRE(surgeDest->storage.isStandardMapping);
    }

    SECTION("SCL State Saves")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);
        Tunings::Scale s = Tunings::readSCLFile("resources/test-data/scl/zeus22.scl");

        REQUIRE(surgeSrc->storage.isStandardTuning);
        REQUIRE(surgeDest->storage.isStandardTuning);

        surgeSrc->storage.retuneToScale(s);
        REQUIRE(!surgeSrc->storage.isStandardTuning);
        REQUIRE(surgeDest->storage.isStandardTuning);
        REQUIRE(surgeSrc->storage.currentScale.count != surgeDest->storage.currentScale.count);
        REQUIRE(surgeSrc->storage.currentScale.count == s.count);

        fromto(surgeSrc, surgeDest);
        REQUIRE(!surgeSrc->storage.isStandardTuning);
        REQUIRE(!surgeDest->storage.isStandardTuning);

        REQUIRE(surgeSrc->storage.currentScale.count == surgeDest->storage.currentScale.count);
        REQUIRE(surgeSrc->storage.currentScale.count == s.count);

        REQUIRE(surgeSrc->storage.currentScale.rawText == surgeDest->storage.currentScale.rawText);
    }

    SECTION("Save And Restore KBM")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        auto k = Tunings::readKBMFile("resources/test-data/scl/mapping-a440-constant.kbm");

        REQUIRE(surgeSrc->storage.isStandardMapping);
        REQUIRE(surgeDest->storage.isStandardMapping);

        surgeSrc->storage.remapToKeyboard(k);
        REQUIRE(!surgeSrc->storage.isStandardMapping);
        REQUIRE(surgeDest->storage.isStandardMapping);

        fromto(surgeSrc, surgeDest);
        REQUIRE(!surgeSrc->storage.isStandardMapping);
        REQUIRE(!surgeDest->storage.isStandardMapping);
        REQUIRE(surgeSrc->storage.currentMapping.tuningConstantNote == 69);
        REQUIRE(surgeDest->storage.currentMapping.tuningConstantNote == 69);

        REQUIRE(surgeDest->storage.currentMapping.rawText ==
                surgeSrc->storage.currentMapping.rawText);

        surgeSrc->storage.remapToConcertCKeyboard();
        REQUIRE(surgeSrc->storage.isStandardMapping);
        REQUIRE(!surgeDest->storage.isStandardMapping);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeSrc->storage.isStandardMapping);
        REQUIRE(surgeDest->storage.isStandardMapping);
    }

    SECTION("Save And Restore Parameter MIDI Learn - Simple")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        // Simplest case
        surgeSrc->storage.getPatch().param_ptr[118]->midictrl = 57;
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[118]->midictrl == 57);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[118]->midictrl != 57);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[118]->midictrl == 57);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[118]->midictrl == 57);
    }

    SECTION("Save And Restore Parameter MIDI Learn - Empty")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        fromto(surgeSrc, surgeDest);
        for (int i = 0; i < n_global_params + n_scene_params; ++i)
        {
            REQUIRE(surgeSrc->storage.getPatch().param_ptr[i]->midictrl ==
                    surgeDest->storage.getPatch().param_ptr[i]->midictrl);
            REQUIRE(surgeSrc->storage.getPatch().param_ptr[i]->midictrl == -1);
        }
    }

    SECTION("Save And Restore Parameter MIDI Learn - Multiple")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        // Bigger Case
        surgeSrc->storage.getPatch().param_ptr[118]->midictrl = 57;
        surgeSrc->storage.getPatch().param_ptr[123]->midictrl = 59;
        surgeSrc->storage.getPatch().param_ptr[172]->midictrl = 82;
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[118]->midictrl == 57);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[123]->midictrl == 59);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[172]->midictrl == 82);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[118]->midictrl != 57);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[123]->midictrl != 59);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[172]->midictrl != 82);

        fromto(surgeSrc, surgeDest);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[118]->midictrl == 57);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[123]->midictrl == 59);
        REQUIRE(surgeSrc->storage.getPatch().param_ptr[172]->midictrl == 82);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[118]->midictrl == 57);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[123]->midictrl == 59);
        REQUIRE(surgeDest->storage.getPatch().param_ptr[172]->midictrl == 82);
    }

    SECTION("Save And Restore MIDI Learn For Macros")
    {
        auto surgeSrc = Surge::Headless::createSurge(44100);
        auto surgeDest = Surge::Headless::createSurge(44100);

        for (int i = 0; i < n_customcontrollers; ++i)
        {
            REQUIRE(surgeSrc->storage.controllers[i] == 41 + i);
            REQUIRE(surgeDest->storage.controllers[i] == 41 + i);
        }

        surgeSrc->storage.controllers[2] = 75;
        surgeSrc->storage.controllers[4] = 79;
        fromto(surgeSrc, surgeDest);
        for (int i = 0; i < n_customcontrollers; ++i)
        {
            REQUIRE(surgeSrc->storage.controllers[i] == surgeDest->storage.controllers[i]);
        }
        REQUIRE(surgeDest->storage.controllers[2] == 75);
        REQUIRE(surgeDest->storage.controllers[4] == 79);
    }
}

TEST_CASE("Stream Wavetable Names", "[io]")
{
    SECTION("Name Restored For Old Patch")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);
        REQUIRE(surge->loadPatchByPath("resources/test-data/patches/Church.fxp", -1, "Test"));
        REQUIRE(std::string(surge->storage.getPatch().scene[0].osc[0].wavetable_display_name) ==
                "(Patch Wavetable)");
    }

    SECTION("Name Set When Loading a Factory Patch")
    {
        auto surge = Surge::Headless::createSurge(44100, true);
        REQUIRE(surge);
        REQUIRE(surge->storage.wt_list.size() > 0);

        auto patch = &(surge->storage.getPatch());
        patch->scene[0].osc[0].type.val.i = ot_wavetable;
        for (int i = 0; i < 2; ++i)
            surge->process();

        for (int i = 0; i < 40; ++i)
        {
            int wti;
            // Exclude .wtscript files
            do
            {
                wti = rand() % surge->storage.wt_list.size();
            } while (surge->storage.wt_list[wti].path.extension() == ".wtscript");
            INFO("Loading random wavetable " << wti << " at run " << i);

            surge->storage.load_wt(wti, &patch->scene[0].osc[0].wt, &patch->scene[0].osc[0]);
            REQUIRE(std::string(patch->scene[0].osc[0].wavetable_display_name) ==
                    surge->storage.wt_list[wti].name);
        }
    }

    SECTION("Name Survives Restore")
    {
        auto fromto = [](std::shared_ptr<SurgeSynthesizer> src,
                         std::shared_ptr<SurgeSynthesizer> dest) {
            void *d = nullptr;
            src->populateDawExtraState();
            auto sz = src->saveRaw(&d);
            REQUIRE(src->storage.getPatch().dawExtraState.isPopulated);

            dest->loadRaw(d, sz, false);
            dest->loadFromDawExtraState();
            REQUIRE(dest->storage.getPatch().dawExtraState.isPopulated);

            // Why does this crash macos?
            // if(d) free(d);
        };

        auto surgeS = Surge::Headless::createSurge(44100, true);
        REQUIRE(surgeS->storage.wt_list.size() > 0);

        auto surgeD = Surge::Headless::createSurge(44100, true);
        REQUIRE(surgeD);

        for (int i = 0; i < 50; ++i)
        {
            auto patch = &(surgeS->storage.getPatch());
            std::vector<bool> iswts;
            std::vector<std::string> names;

            for (int s = 0; s < n_scenes; ++s)
                for (int o = 0; o < n_oscs; ++o)
                {
                    bool isWT = 1.0 * rand() / RAND_MAX > 0.7;
                    iswts.push_back(isWT);

                    auto patch = &(surgeS->storage.getPatch());
                    if (isWT)
                    {
                        patch->scene[s].osc[o].type.val.i = ot_wavetable;
                        for (int i = 0; i < 2; ++i)
                            surgeS->process();

                        int wti;
                        // Exclude .wtscript files
                        do
                        {
                            wti = rand() % surgeS->storage.wt_list.size();
                        } while (surgeS->storage.wt_list[wti].path.extension() == ".wtscript");

                        surgeS->storage.load_wt(wti, &patch->scene[s].osc[o].wt,
                                                &patch->scene[s].osc[o]);
                        REQUIRE(std::string(patch->scene[s].osc[o].wavetable_display_name) ==
                                surgeS->storage.wt_list[wti].name);

                        if (1.0 * rand() / RAND_MAX > 0.8)
                        {
                            auto sn = std::string("renamed blurg ") + std::to_string(rand());
                            patch->scene[s].osc[o].wavetable_display_name = sn;
                            REQUIRE(std::string(patch->scene[s].osc[o].wavetable_display_name) ==
                                    sn);
                        }
                        names.push_back(patch->scene[s].osc[o].wavetable_display_name);
                    }
                    else
                    {
                        patch->scene[s].osc[o].type.val.i = ot_sine;
                        names.push_back("");
                    }
                }

            fromto(surgeS, surgeD);
            auto patchD = &(surgeD->storage.getPatch());

            int idx = 0;
            for (int s = 0; s < n_scenes; ++s)
                for (int o = 0; o < n_oscs; ++o)
                {
                    if (iswts[idx])
                        REQUIRE(std::string(patchD->scene[s].osc[o].wavetable_display_name) ==
                                names[idx]);
                    idx++;
                }
        }
    }
}

TEST_CASE("Load Patches With Embedded KBM", "[io]")
{
    SECTION("Check Restore")
    {
        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideTuningOnPatchLoad, true);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideMappingOnPatchLoad, true);
            surge->loadPatchByPath("resources/test-data/patches/HasKBM.fxp", -1, "Test");
            REQUIRE(!surge->storage.isStandardScale);
            REQUIRE(!surge->storage.isStandardMapping);
        }

        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideTuningOnPatchLoad, true);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideMappingOnPatchLoad, true);
            surge->loadPatchByPath("resources/test-data/patches/HasSCL.fxp", -1, "Test");
            REQUIRE(!surge->storage.isStandardScale);
            REQUIRE(surge->storage.isStandardMapping);
        }

        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideTuningOnPatchLoad, true);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideMappingOnPatchLoad, true);
            surge->loadPatchByPath("resources/test-data/patches/HasSCLandKBM.fxp", -1, "Test");
            REQUIRE(!surge->storage.isStandardTuning);
            REQUIRE(!surge->storage.isStandardMapping);
        }

        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideTuningOnPatchLoad, true);
            surge->storage.userDefaultsProvider->addOverride(
                Surge::Storage::OverrideMappingOnPatchLoad, true);
            surge->loadPatchByPath("resources/test-data/patches/HasSCL_165Vintage.fxp", -1, "Test");
            REQUIRE(!surge->storage.isStandardTuning);
            REQUIRE(surge->storage.isStandardMapping);
        }
    }
}

/*
 * This test is here just so I have a place to hang code that builds patches
 */
TEST_CASE("Patch Version Builder", "[io]")
{
#if BUILD_PATCHES_SV14
    SECTION("Build All 14 Filters")
    {
        REQUIRE(ff_revision == 14);
        for (int i = 0; i < n_fu_types; ++i)
        {
            std::cout << fut_names[i] << std::endl;
            for (int j = 0; j < fut_subcount[i]; ++j)
            {
                auto surge = Surge::Headless::createSurge(44100);

                for (int s = 0; s < n_scenes; ++s)
                {
                    for (int fu = 0; fu < n_filterunits_per_scene; ++fu)
                    {
                        surge->storage.getPatch().scene[s].filterunit[fu].type.val.i = i;
                        surge->storage.getPatch().scene[s].filterunit[fu].subtype.val.i = j;
                    }
                }
                std::ostringstream oss;
                oss << "resources/test-data/patches/all-filters/s14/filt_" << i << "_" << j
                    << ".fxp";
                auto p = string_to_path(oss.str());
                surge->savePatchToPath(p);
            }
        }
    }
#endif

#if BUILD_PATCHES_SV15
    SECTION("Build All 15 Filters")
    {
        REQUIRE(ff_revision == 15);
        for (int i = 0; i < n_fu_types; ++i)
        {
            std::cout << fut_names[i] << std::endl;
            for (int j = 0; j < fut_subcount[i]; ++j)
            {
                auto surge = Surge::Headless::createSurge(44100);

                for (int s = 0; s < n_scenes; ++s)
                {
                    for (int fu = 0; fu < n_filterunits_per_scene; ++fu)
                    {
                        surge->storage.getPatch().scene[s].filterunit[fu].type.val.i = i;
                        surge->storage.getPatch().scene[s].filterunit[fu].subtype.val.i = j;
                    }
                }
                std::ostringstream oss;
                oss << "resources/test-data/patches/all-filters/s15/filt_" << i << "_" << j
                    << ".fxp";
                auto p = string_to_path(oss.str());
                surge->savePatchToPath(p);
            }
        }
    }
#endif

    auto p14 = string_to_path("resources/test-data/patches/all-filters/s14");
    for (auto ent : fs::directory_iterator(p14))
    {
        DYNAMIC_SECTION("Test SV14 Filter " << path_to_string(ent))
        {
            auto surge = Surge::Headless::createSurge(44100);
            surge->loadPatchByPath(path_to_string(ent).c_str(), -1, "TEST");
            surge->process();
            auto ft = surge->storage.getPatch().scene[0].filterunit[0].type.val.i;
            auto st = surge->storage.getPatch().scene[0].filterunit[0].subtype.val.i;
            auto lft = ft;
            auto lst = st;
            if (ff_revision >= 27)
            {
                // If the engiunue is later than revision 27 in the code this should lift
                if (ft == sst::filters::FilterType::fut_obxd_4pole)
                {
                    if (st == sst::filters::FilterSubType::st_obxd4pole_24dB)
                    {
                        lst = sst::filters::FilterSubType::st_obxd4pole_broken24dB;
                    }
                }
                if (ft == sst::filters::FilterType::fut_bp12)
                {
                    if (st == sst::filters::FilterSubType::st_Driven)
                    {
                        lst = sst::filters::FilterSubType::st_bp12_LegacyDriven;
                    }
                    if (st == sst::filters::FilterSubType::st_Clean)
                    {
                        lst = sst::filters::FilterSubType::st_bp12_LegacyClean;
                    }
                }
            }
            for (int s = 0; s < n_scenes; ++s)
            {
                for (int fu = 0; fu < n_filterunits_per_scene; ++fu)
                {
                    INFO(path_to_string(ent) << " " << lft << " " << lst << " " << s << " " << fu);
                    REQUIRE(surge->storage.getPatch().scene[s].filterunit[fu].type.val.i == lft);
                    REQUIRE(surge->storage.getPatch().scene[s].filterunit[fu].subtype.val.i == lst);
                }
            }

            INFO("Patch for filter " << sst::filters::filter_type_names[ft]);
            if (ff_revision == 14)
            {
                std::ostringstream cand_fn;
                cand_fn << "filt_" << ft << "_" << st << ".fxp";
                auto entfn = path_to_string(ent.path().filename());
                REQUIRE(entfn == cand_fn.str());
            }
            else if (ff_revision > 14)
            {
                using sst::filters::FilterType;
                const auto fft = (FilterType)ft;
                int fnft = ft;
                int fnst = st;
                switch (fft)
                {
                case FilterType::fut_none:
                case FilterType::fut_lp12:
                case FilterType::fut_lp24:
                case FilterType::fut_lpmoog:
                case FilterType::fut_hp12:
                case FilterType::fut_hp24:
                case FilterType::fut_SNH:
                case FilterType::fut_vintageladder:
                case FilterType::fut_k35_lp:
                case FilterType::fut_k35_hp:
                case FilterType::fut_diode:
                case FilterType::fut_cutoffwarp_lp:
                case FilterType::fut_cutoffwarp_hp:
                case FilterType::fut_cutoffwarp_n:
                case FilterType::fut_cutoffwarp_bp:
                case FilterType::fut_cytomic_cascade_lp:
                case FilterType::fut_cytomic_cascade_hp:
                case FilterType::fut_cytomic_cascade_bp:
                case FilterType::fut_cytomic_cascade_n:
                case FilterType::fut_cytomic_cascade_pk:
                case FilterType::fut_cytomic_cascade_ap:
                case FilterType::num_filter_types:
                    // These types were unchanged
                    break;
                    // These are the types which changed 14 -> 15
                case FilterType::fut_obxd_4pole:
                    if (ff_revision >= 27)
                    {
                        if (lst == sst::filters::FilterSubType::st_obxd4pole_broken24dB)
                        {
                            fnst = sst::filters::FilterSubType::st_obxd4pole_24dB;
                        }
                    }
                    break;
                case FilterType::fut_comb_pos:
                    fnft = fut_14_comb;
                    fnst = st;
                    break;
                case FilterType::fut_comb_neg:
                    fnft = fut_14_comb;
                    fnst = st + 2;
                    break;
                case FilterType::fut_obxd_2pole_lp:
                    fnft = fut_14_obxd_2pole;
                    fnst = st * 4 + 0;
                    break;
                case FilterType::fut_obxd_2pole_bp:
                    fnft = fut_14_obxd_2pole;
                    fnst = st * 4 + 1;
                    break;
                case FilterType::fut_obxd_2pole_hp:
                    fnft = fut_14_obxd_2pole;
                    fnst = st * 4 + 2;
                    break;
                case FilterType::fut_obxd_2pole_n:
                    fnft = fut_14_obxd_2pole;
                    fnst = st * 4 + 3;
                    break;
                case FilterType::fut_notch12:
                    fnft = fut_14_notch12;
                    break;
                case FilterType::fut_notch24:
                    fnft = fut_14_notch12;
                    fnst = st + 2;
                    break;
                case FilterType::fut_bp12:
                    fnft = fut_14_bp12;
                    if (ff_revision < 27)
                    {
                        fnst = lst;
                    }
                    else
                    {
                        if (lst == sst::filters::FilterSubType::st_bp12_LegacyDriven)
                            fnst = sst::filters::FilterSubType::st_Driven;
                        if (lst == sst::filters::FilterSubType::st_bp12_LegacyClean)
                            fnst = sst::filters::FilterSubType::st_Clean;
                    }
                    break;
                case FilterType::fut_bp24:
                    fnft = fut_14_bp12;
                    fnst = st + 3;
                    break;
                default:
                    break;
                }
                std::ostringstream cand_fn;
                cand_fn << "filt_" << fnft << "_" << fnst << ".fxp";
                auto entfn = path_to_string(ent.path().filename());
                REQUIRE(entfn == cand_fn.str());
            }
        }
    }

    auto p15 = string_to_path("resources/test-data/patches/all-filters/s15");
    for (auto ent : fs::directory_iterator(p15))
    {
        DYNAMIC_SECTION("Test SV15 Filters " << path_to_string(ent))
        {
            REQUIRE(ff_revision >= 15);
            auto surge = Surge::Headless::createSurge(44100);
            surge->loadPatchByPath(path_to_string(ent).c_str(), -1, "TEST");
            surge->process();
            auto ft = surge->storage.getPatch().scene[0].filterunit[0].type.val.i;
            auto st = surge->storage.getPatch().scene[0].filterunit[0].subtype.val.i;

            auto lft = ft;
            auto lst = st;
            if (ff_revision >= 27)
            {
                // If the engiunue is later than revision 27 in the code this should lift
                if (ft == sst::filters::FilterType::fut_obxd_4pole)
                {
                    if (st == sst::filters::FilterSubType::st_obxd4pole_broken24dB)
                    {
                        lst = sst::filters::FilterSubType::st_obxd4pole_24dB;
                    }
                }
                if (ft == sst::filters::FilterType::fut_bp12)
                {
                    if (st == sst::filters::FilterSubType::st_bp12_LegacyDriven)
                    {
                        lst = sst::filters::FilterSubType::st_Driven;
                    }
                    if (st == sst::filters::FilterSubType::st_bp12_LegacyClean)
                    {
                        lst = sst::filters::FilterSubType::st_Clean;
                    }
                }
            }
            for (int s = 0; s < n_scenes; ++s)
            {
                for (int fu = 0; fu < n_filterunits_per_scene; ++fu)
                {
                    INFO(path_to_string(ent) << " " << ft << " " << st << " " << s << " " << fu);
                    REQUIRE(surge->storage.getPatch().scene[s].filterunit[fu].type.val.i == ft);
                    REQUIRE(surge->storage.getPatch().scene[s].filterunit[fu].subtype.val.i == st);
                }
            }

            std::ostringstream cand_fn;
            cand_fn << "filt_" << lft << "_" << lst << ".fxp";
            auto entfn = path_to_string(ent.path().filename());
            REQUIRE(entfn == cand_fn.str());
        }
    }
}

TEST_CASE("Mono Voice Priority Streams", "[io]")
{
    auto fromto = [](std::shared_ptr<SurgeSynthesizer> src,
                     std::shared_ptr<SurgeSynthesizer> dest) {
        void *d = nullptr;
        auto sz = src->saveRaw(&d);

        dest->loadRaw(d, sz, false);
    };

    SECTION("Mono Voice Priority Streams Properly")
    {
        int mvp = ALWAYS_LOWEST;
        for (int i = 0; i < 20; ++i)
        {
            int r1 = rand() % (mvp + 1);
            int r2 = rand() % (mvp + 1);
            INFO("Checking type " << r1 << " " << r2);
            auto ssrc = Surge::Headless::createSurge(44100);
            ssrc->storage.getPatch().scene[0].monoVoicePriorityMode = (MonoVoicePriorityMode)r1;
            ssrc->storage.getPatch().scene[1].monoVoicePriorityMode = (MonoVoicePriorityMode)r2;
            auto sdst = Surge::Headless::createSurge(44100);

            REQUIRE(sdst->storage.getPatch().scene[0].monoVoicePriorityMode == ALWAYS_LATEST);
            REQUIRE(sdst->storage.getPatch().scene[1].monoVoicePriorityMode == ALWAYS_LATEST);

            fromto(ssrc, sdst);

            REQUIRE(sdst->storage.getPatch().scene[0].monoVoicePriorityMode ==
                    (MonoVoicePriorityMode)r1);
            REQUIRE(sdst->storage.getPatch().scene[1].monoVoicePriorityMode ==
                    (MonoVoicePriorityMode)r2);
        }
    }
}

TEST_CASE("Global Modulation Routings Are Not Scene Tagged For Shared Modulators", "[io][mod]")
{
    // Macros and MIDI controllers are a single object shared by both scenes, so
    // ModulationRouting::source_scene carries no information for them. Streams written
    // before #4960 tagged a macro to FX routing with whichever scene happened to be
    // active. That routing still sounds, and the Modulation List still shows it, but the
    // macro's own context menu asks for scene A only and so never finds it. See #8053.

    auto fromto = [](std::shared_ptr<SurgeSynthesizer> src,
                     std::shared_ptr<SurgeSynthesizer> dest) {
        void *d = nullptr;
        auto sz = src->saveRaw(&d);

        dest->loadRaw(d, sz, false);
    };

    // put a reverb in A Insert FX 1 and hand back the index of a param we can modulate
    auto reverbInAIns1 = [](std::shared_ptr<SurgeSynthesizer> s) {
        auto *pt = &(s->storage.getPatch().fx[fxslot_ains1].type);

        s->setParameter01(s->idForParameter(pt),
                          1.f * float(fxt_reverb) / (pt->val_max.i - pt->val_min.i), false);

        for (int i = 0; i < 10; ++i)
        {
            s->process();
        }

        for (int i = 0; i < n_fx_params; ++i)
        {
            if (s->storage.getPatch().fx[fxslot_ains1].p[i].modulateable)
            {
                return i;
            }
        }

        FAIL("no modulateable param in the reverb");

        return 0;
    };

    SECTION("A Macro To FX Routing Tagged Scene B Loads As Scene A")
    {
        auto src = Surge::Headless::createSurge(44100);
        auto dest = Surge::Headless::createSurge(44100);

        auto pidx = reverbInAIns1(src);
        auto *fxp = &(src->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        // this is what a pre-#4960 stream contained
        REQUIRE(src->setModDepth01(fxp->id, ms_ctrl7, 1, 0, 0.5));

        // and this is the bug: the macro menu always asks for scene A
        REQUIRE_FALSE(src->isAnyActiveModulation(fxp->id, ms_ctrl7, 0));

        fromto(src, dest);

        auto *dfxp = &(dest->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        REQUIRE(dest->isAnyActiveModulation(dfxp->id, ms_ctrl7, 0));
        REQUIRE(dest->getModDepth01(dfxp->id, ms_ctrl7, 0, 0) == Approx(0.5).margin(1e-5));

        for (const auto &mg : dest->storage.getPatch().modulation_global)
        {
            if (!isModulatorDistinctPerScene((modsources)mg.source_id))
            {
                REQUIRE(mg.source_scene == 0);
            }
        }
    }

    SECTION("A Scene LFO To FX Routing Keeps Its Scene")
    {
        // the flip side; scene LFOs really do exist once per scene, so #2285 still holds
        auto src = Surge::Headless::createSurge(44100);
        auto dest = Surge::Headless::createSurge(44100);

        auto pidx = reverbInAIns1(src);
        auto *fxp = &(src->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        REQUIRE(src->setModDepth01(fxp->id, ms_slfo1, 1, 0, 0.5));

        fromto(src, dest);

        auto *dfxp = &(dest->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        REQUIRE(dest->isAnyActiveModulation(dfxp->id, ms_slfo1, 1));
        REQUIRE_FALSE(dest->isAnyActiveModulation(dfxp->id, ms_slfo1, 0));
    }

    SECTION("Pasting A Scene Does Not Scene Tag A Macro Routing")
    {
        // copying scene A onto scene B used to stamp the paste scene onto every global
        // routing it carried across, which recreated the bug in a current build
        auto surge = Surge::Headless::createSurge(44100);

        auto pidx = reverbInAIns1(surge);
        auto *fxp = &(surge->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        REQUIRE(surge->setModDepth01(fxp->id, ms_ctrl7, 0, 0, 0.5));
        REQUIRE(surge->isAnyActiveModulation(fxp->id, ms_ctrl7, 0));

        auto isValid = [&surge](int id, modsources ms) { return surge->isValidModulation(id, ms); };

        surge->storage.clipboard_copy(cp_scene, 0, -1);
        surge->storage.clipboard_paste(cp_scene, 1, -1, ms_original, isValid);

        for (const auto &mg : surge->storage.getPatch().modulation_global)
        {
            if (!isModulatorDistinctPerScene((modsources)mg.source_id))
            {
                REQUIRE(mg.source_scene == 0);
            }
        }
    }

    SECTION("Copying Scene B Carries Its Macro To FX Routings")
    {
        // the copy side of the same confusion: a macro routing onto a scene B insert FX
        // is not scene tagged, so asking for source_scene == 1 found nothing at all
        auto surge = Surge::Headless::createSurge(44100);

        // a reverb in the matching insert slot of both scenes, which is the state a real
        // scene paste arrives at once the UI has copied the FX across too
        for (auto slot : {fxslot_ains1, fxslot_bins1})
        {
            auto *pt = &(surge->storage.getPatch().fx[slot].type);

            surge->setParameter01(surge->idForParameter(pt),
                                  1.f * float(fxt_reverb) / (pt->val_max.i - pt->val_min.i), false);

            for (int i = 0; i < 10; ++i)
            {
                surge->process();
            }
        }

        auto pidx = -1;

        for (int i = 0; i < n_fx_params && pidx < 0; ++i)
        {
            if (surge->storage.getPatch().fx[fxslot_bins1].p[i].modulateable)
            {
                pidx = i;
            }
        }

        REQUIRE(pidx >= 0);

        auto *bfxp = &(surge->storage.getPatch().fx[fxslot_bins1].p[pidx]);

        REQUIRE(surge->setModDepth01(bfxp->id, ms_ctrl7, 0, 0, 0.5));

        auto isValid = [&surge](int id, modsources ms) { return surge->isValidModulation(id, ms); };

        surge->storage.clipboard_copy(cp_scene, 1, -1);
        surge->storage.clipboard_paste(cp_scene, 0, -1, ms_original, isValid);

        // it should have landed on the matching slot of scene A's insert chain
        auto *afxp = &(surge->storage.getPatch().fx[fxslot_ains1].p[pidx]);

        REQUIRE(surge->isAnyActiveModulation(afxp->id, ms_ctrl7, 0));
    }
}

TEST_CASE("XML Direct", "[io]")
{
    // This is not a public API but we want to make sure it
    // doesn't nuke surge with garbage
    SECTION("Nothin")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string blank{};
        surge->storage.getPatch().load_xml(blank.c_str(), blank.size(), false);
    }

    SECTION("Not XML")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"This Is Not A Standard String, says Renee"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Not XML")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"This Is Not A Standard String, says Renee"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Funny root node")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<funny/>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Invalid XML")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<funny></business>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Empty Patch")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch/>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Empty Parameters")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
    }

    SECTION("Tag without its attribute")
    {
        // TiXmlElement::Attribute returns null for an attribute that isn't there,
        // so a <tag/> carrying no tag built a std::string from nullptr. Patches
        // come from other people, so this is reachable by opening one.
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><meta><tags><tag/></tags></meta></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        REQUIRE(surge->storage.getPatch().tags.empty());
    }

    SECTION("Tags mixing named and unnamed")
    {
        // one malformed entry shouldn't cost the patch its other tags
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><meta><tags>"
                         "<tag tag=\"bass\"/><tag/><tag tag=\"lead\"/>"
                         "</tags></meta></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        REQUIRE(surge->storage.getPatch().tags.size() == 2);
    }

    SECTION("extraoscdata with an oversized extra_n")
    {
        // extra_n is the loop bound for writes into a fixed max_config array and
        // it arrives from the file, so a patch could ask us to write far past the
        // end of it. Patches get shared and downloaded, so opening one is enough.
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><extraoscdata>"
                         "<od osc=\"0\" scene=\"0\" extra_n=\"100000\"/>"
                         "</extraoscdata></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);

        auto &ec = surge->storage.getPatch().scene[0].osc[0].extraConfig;
        REQUIRE(ec.nData == (int)OscillatorStorage::ExtraConfigurationData::max_config);
    }

    SECTION("extraoscdata with a negative extra_n")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><extraoscdata>"
                         "<od osc=\"0\" scene=\"0\" extra_n=\"-5\"/>"
                         "</extraoscdata></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);

        auto &ec = surge->storage.getPatch().scene[0].osc[0].extraConfig;
        REQUIRE(ec.nData == 0);
    }

    SECTION("msegs with out of range scene and index")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><msegs>"
                         "<mseg scene=\"99\" i=\"99\"/><mseg scene=\"-1\" i=\"-1\"/>"
                         "</msegs></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        SUCCEED("an out of range mseg scene or index did not write outside the patch");
    }

    SECTION("formulae with out of range scene and index")
    {
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><formulae>"
                         "<formula scene=\"99\" i=\"99\"/><formula scene=\"-1\" i=\"-1\"/>"
                         "</formulae></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        SUCCEED("an out of range formula scene or index did not write outside the patch");
    }

    SECTION("lfo bank labels with out of range indices or no value")
    {
        // three indices and the label text all come from the file
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><lfobanklabels>"
                         "<label scene=\"99\" lfo=\"99\" idx=\"99\" v=\"x\"/>"
                         "<label scene=\"-1\" lfo=\"-1\" idx=\"-1\" v=\"x\"/>"
                         "<label scene=\"0\" lfo=\"0\" idx=\"0\"/>"
                         "</lfobanklabels></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        SUCCEED("out of range label indices and a missing value were both discarded");
    }

    SECTION("extraoscdata with out of range scene and osc")
    {
        // scene and osc index fixed arrays of n_scenes and n_oscs, and both come
        // from the file without being checked against those bounds.
        auto surge = Surge::Headless::createSurge(44100);
        std::string test{"<patch><parameters/><extraoscdata>"
                         "<od osc=\"99\" scene=\"99\" extra_n=\"1\"/>"
                         "<od osc=\"-1\" scene=\"-1\" extra_n=\"1\"/>"
                         "</extraoscdata></patch>"};
        surge->storage.getPatch().load_xml(test.c_str(), test.size(), false);
        SUCCEED("an out of range scene or osc index did not write outside the patch");
    }
}

namespace
{
// A wavetable with entirely distinct, never-zero samples, so a re-slice can be checked for
// exact content preservation and the trailing-silence trim has nothing to latch on to.
void buildRampWT(Wavetable *wt, int frames, int frameSize)
{
    std::vector<float> data((size_t)frames * frameSize);

    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = (float)(i + 1) / (float)data.size();
    }

    wt_header wh;

    memset(&wh, 0, sizeof(wt_header));
    wh.n_samples = frameSize;
    wh.n_tables = frames;
    wh.flags = 0;

    REQUIRE(wt->BuildWT(data.data(), wh, false));
}

// The ramp above is all positive, which the wavetable oscillator's integrator turns into a
// long lived offset - no good for asking whether a voice has actually gone quiet. This one
// is zero mean per frame.
void buildSineWT(Wavetable *wt, int frames, int frameSize)
{
    std::vector<float> data((size_t)frames * frameSize);

    for (int f = 0; f < frames; ++f)
    {
        for (int k = 0; k < frameSize; ++k)
        {
            data[(size_t)f * frameSize + k] = std::sin(2.0 * M_PI * k / (double)frameSize);
        }
    }

    wt_header wh;

    memset(&wh, 0, sizeof(wt_header));
    wh.n_samples = frameSize;
    wh.n_tables = frames;
    wh.flags = 0;

    REQUIRE(wt->BuildWT(data.data(), wh, false));
}
} // namespace

TEST_CASE("Unpadded Sample Wavetables Receive Silent Padding", "[io]")
{
    constexpr int frames = 8;
    constexpr int frameSize = 64;

    const int trailing = GENERATE(0, 1, 2, 3, 4);
    CAPTURE(trailing);

    std::vector<float> data((frames + trailing) * frameSize, 0.f);

    for (size_t i = 0; i < frames * frameSize; ++i)
    {
        data[i] = static_cast<float>(i + 1) / static_cast<float>(frames * frameSize);
    }

    wt_header wh{};
    wh.n_samples = mech::endian_write_int32LE(frameSize);
    wh.n_tables = mech::endian_write_int16LE(frames + trailing);
    wh.flags = mech::endian_write_int16LE(wtf_is_sample);

    Wavetable wt{};
    REQUIRE(wt.BuildWT(data.data(), wh, false));

    const int expectedFrames = frames + std::max(3, trailing);
    REQUIRE(wt.n_tables == expectedFrames);

    for (int frame = 0; frame < frames; ++frame)
    {
        for (int i = 0; i < frameSize; ++i)
        {
            REQUIRE(wt.TableF32WeakPointers[0][frame][i] == data[frame * frameSize + i]);
        }
    }

    for (int frame = frames; frame < expectedFrames; ++frame)
    {
        for (int i = 0; i < frameSize; ++i)
        {
            REQUIRE(wt.TableF32WeakPointers[0][frame][i] == 0.f);
        }
    }

    std::vector<float> rebuiltData(expectedFrames * frameSize);

    for (int frame = 0; frame < expectedFrames; ++frame)
    {
        for (int i = 0; i < frameSize; ++i)
        {
            rebuiltData[frame * frameSize + i] = wt.TableF32WeakPointers[0][frame][i];
        }
    }

    wh.n_tables = mech::endian_write_int16LE(expectedFrames);

    Wavetable rebuilt{};
    REQUIRE(rebuilt.BuildWT(rebuiltData.data(), wh, false));
    REQUIRE(rebuilt.n_tables == expectedFrames);
}

TEST_CASE("Int16 Sample Wavetables Receive Missing Padding", "[io]")
{
    constexpr int frames = 8;
    constexpr int frameSize = 64;

    const int trailing = GENERATE(0, 1, 2, 3, 4);
    CAPTURE(trailing);

    std::vector<int16_t> data((frames + trailing) * frameSize, 0);

    for (size_t i = 0; i < frames * frameSize; ++i)
    {
        data[i] = mech::endian_write_int16LE(4096);
    }

    wt_header wh{};
    wh.n_samples = mech::endian_write_int32LE(frameSize);
    wh.n_tables = mech::endian_write_int16LE(frames + trailing);
    wh.flags = mech::endian_write_int16LE(wtf_is_sample | wtf_int16);

    Wavetable wt{};
    REQUIRE(wt.BuildWT(data.data(), wh, false));

    const int expectedFrames = frames + std::max(3, trailing);
    REQUIRE(wt.n_tables == expectedFrames);

    for (int frame = 0; frame < expectedFrames; ++frame)
    {
        const float expected = frame < frames ? 0.25f : 0.f;

        for (int i = 0; i < frameSize; ++i)
        {
            REQUIRE(wt.TableF32WeakPointers[0][frame][i] == expected);
        }
    }
}

TEST_CASE("Sample Padding Respects Wavetable Capacity", "[io]")
{
    Wavetable wt;
    buildRampWT(&wt, 8, 64);

    const auto before = wt.FlattenSource();

    constexpr int frameSize = 64;
    std::vector<float> data(max_subtables * frameSize, 0.5f);

    wt_header wh{};
    wh.n_samples = mech::endian_write_int32LE(frameSize);
    wh.n_tables = mech::endian_write_int16LE(max_subtables);
    wh.flags = mech::endian_write_int16LE(wtf_is_sample);

    REQUIRE_FALSE(wt.BuildWT(data.data(), wh, false));

    REQUIRE(wt.n_tables == 8);
    REQUIRE(wt.size == 64);
    REQUIRE(wt.flags == 0);
    REQUIRE(wt.FlattenSource() == before);
}

TEST_CASE("Wavetables Can Be Resliced At Runtime", "[io]")
{
    SECTION("Frame size drives frame count")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        const auto before = wt.FlattenSource();
        REQUIRE(before.size() == 512);

        REQUIRE(wt.Reslice(32, -1, wt.flags));
        REQUIRE(wt.size == 32);
        REQUIRE(wt.n_tables == 16);
        REQUIRE(wt.SourceFrameCount() == 16);

        // Same samples, just cut up differently
        REQUIRE(wt.FlattenSource() == before);

        REQUIRE(wt.Reslice(16, -1, wt.flags));
        REQUIRE(wt.size == 16);
        REQUIRE(wt.n_tables == 32);
        REQUIRE(wt.FlattenSource() == before);
    }

    SECTION("A non-power-of-two frame size rounds down")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        REQUIRE(wt.Reslice(60, -1, wt.flags));
        REQUIRE(wt.size == 32);
        REQUIRE(wt.n_tables == 16);
    }

    SECTION("A frame size below the floor clamps rather than failing")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        REQUIRE(wt.Reslice(2, -1, wt.flags));
        REQUIRE(wt.size == Wavetable::min_reslice_size);
    }

    SECTION("Reducing the frame count truncates the tail")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        const auto before = wt.FlattenSource();

        REQUIRE(wt.Reslice(-1, 5, wt.flags));
        REQUIRE(wt.size == 64);
        REQUIRE(wt.n_tables == 5);

        const auto after = wt.FlattenSource();
        REQUIRE(after.size() == 320);
        REQUIRE(std::equal(after.begin(), after.end(), before.begin()));
    }

    SECTION("Growing the frame count past the sample budget shrinks the frame size")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        // 20 frames will not fit at 64, nor at 32, but does at 16
        REQUIRE(wt.Reslice(-1, 20, wt.flags));
        REQUIRE(wt.size == 16);
        REQUIRE(wt.n_tables == 20);
        REQUIRE(wt.FlattenSource().size() == 320);
    }

    SECTION("A frame count that cannot be reached even at the floor is capped")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        // 512 samples at the 16 sample floor is 32 frames, so 400 is unreachable
        REQUIRE(wt.Reslice(-1, 400, wt.flags));
        REQUIRE(wt.size == Wavetable::min_reslice_size);
        REQUIRE(wt.n_tables == 32);
    }

    SECTION("Sample mode round trips without accumulating padding")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        const auto before = wt.FlattenSource();

        REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample));
        REQUIRE(wt.flags & wtf_is_sample);
        // BuildWT appends three silent frames for a sample
        REQUIRE(wt.n_tables == 11);
        // ...which SourceFrameCount and FlattenSource both see through
        REQUIRE(wt.SourceFrameCount() == 8);
        REQUIRE(wt.FlattenSource() == before);

        // Toggling sample mode repeatedly must not grow the table each time
        for (int i = 0; i < 4; ++i)
        {
            REQUIRE(wt.Reslice(-1, -1, wt.flags & ~wtf_is_sample));
            REQUIRE(wt.n_tables == 8);
            REQUIRE(wt.FlattenSource() == before);

            REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample));
            REQUIRE(wt.n_tables == 11);
            REQUIRE(wt.FlattenSource() == before);
        }
    }

    SECTION("A sample leaves room for the padding inside max_subtables")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        REQUIRE(wt.Reslice(-1, max_subtables, wt.flags | wtf_is_sample));
        REQUIRE(wt.n_tables <= max_subtables);
        REQUIRE(wt.SourceFrameCount() <= max_subtables - 3);
    }

    SECTION("The encoding flags are cleared, since we rebuild from float")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);
        wt.flags |= wtf_int16 | wtf_int16_is_16;

        REQUIRE(wt.Reslice(32, -1, wt.flags));
        REQUIRE((wt.flags & wtf_int16) == 0);
        REQUIRE((wt.flags & wtf_int16_is_16) == 0);
    }

    SECTION("An unbuilt wavetable refuses to reslice")
    {
        Wavetable wt;
        REQUIRE(!wt.Reslice(64, -1, 0));
    }
}

TEST_CASE("Queued Wavetable Reslices Run On The Audio Thread", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
    osc->queue_type = ot_wavetable;

    // Let the startup wavetable load settle, so the reslice is the only thing queued
    for (int i = 0; i < 5; ++i)
        surge->process();

    auto &wt = osc->wt;
    REQUIRE(wt.queue_id == -1);
    REQUIRE(wt.queue_filename.empty());

    buildRampWT(&wt, 8, 64);
    wt.current_id = 3;
    osc->wavetable_display_name = "Some Wavetable";

    wt.reslice_size = 32;
    wt.reslice_frames = -1;
    wt.reslice_flags = wt.flags | wtf_user_modified;
    wt.queue_reslice = true;

    surge->storage.perform_queued_wtloads();

    REQUIRE(!wt.queue_reslice);
    REQUIRE(wt.size == 32);
    REQUIRE(wt.n_tables == 16);

    // Detached from the wt_list entry, but the name it was loaded under is kept
    REQUIRE(wt.current_id == -1);
    REQUIRE(wt.flags & wtf_user_modified);
    REQUIRE(osc->wavetable_display_name == "Some Wavetable");
    REQUIRE(wt.refresh_display);
}

TEST_CASE("A Resliced Wavetable Survives A Patch Round Trip", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
    osc->type.val.i = ot_wavetable;

    // The headless storage has no wavetable library, so stand one entry up by hand. The
    // patch loader re-attaches a nameless-id wavetable to the list entry its display name
    // matches, and this is the entry a re-sliced table must NOT be re-attached to.
    Patch entry;
    entry.name = "Reslice Test WT";
    entry.path = "reslice-test.wt";
    surge->storage.wt_list.push_back(entry);

    osc->wavetable_display_name = entry.name;

    auto &wt = osc->wt;
    buildRampWT(&wt, 8, 64);
    REQUIRE(wt.Reslice(32, -1, wt.flags | wtf_is_sample | wtf_loop_sample | wtf_user_modified));

    const auto expected = wt.FlattenSource();
    const auto expectedTables = wt.n_tables;

    void *data = nullptr;
    auto sz = surge->storage.getPatch().save_patch(&data);
    REQUIRE(sz > 0);
    surge->storage.getPatch().load_patch(data, sz, false);

    auto &rt = surge->storage.getPatch().scene[0].osc[0].wt;

    REQUIRE(rt.size == 32);
    REQUIRE(rt.n_tables == expectedTables);
    REQUIRE(rt.flags & wtf_is_sample);
    REQUIRE(rt.flags & wtf_loop_sample);
    REQUIRE(rt.flags & wtf_user_modified);
    // Still detached, so undo restores the edit rather than reloading the original file
    REQUIRE(rt.current_id == -1);

    // ...whereas without the modified bit the same patch does get re-attached, which is
    // what the bit exists to suppress
    rt.flags &= ~wtf_user_modified;

    void *plain = nullptr;
    auto psz = surge->storage.getPatch().save_patch(&plain);
    REQUIRE(psz > 0);
    surge->storage.getPatch().load_patch(plain, psz, false);

    REQUIRE(surge->storage.getPatch().scene[0].osc[0].wt.current_id == 0);

    // The patch blob is int16, so this is a lossy but faithful round trip
    const auto got = rt.FlattenSource();
    REQUIRE(got.size() == expected.size());

    for (size_t i = 0; i < got.size(); ++i)
    {
        REQUIRE(got[i] == Approx(expected[i]).margin(1e-3));
    }
}

TEST_CASE("Looped Samples Keep Sounding", "[dsp]")
{
    auto playAndMeasureTail = [](bool loop) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge.get());

        auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
        osc->queue_type = ot_wavetable;

        for (int i = 0; i < 5; ++i)
            surge->process();

        auto &wt = osc->wt;
        buildSineWT(&wt, 8, 1024);

        int flags = wt.flags | wtf_is_sample;

        if (loop)
        {
            flags |= wtf_loop_sample;
        }

        REQUIRE(wt.Reslice(-1, -1, flags));

        // Without the play count deform the play count is 1 whatever the unison voices are,
        // so an unlooped sample plays once and stops. Pinned to a single voice anyway, so
        // that this measures the loop flag rather than the unison spread.
        osc->p[WavetableOscillator::wt_unison_voices].val.i = 1;

        surge->playNote(0, 60, 127, 0);

        float tail = 0;

        for (int q = 0; q < 200; ++q)
        {
            surge->process();

            if (q > 100)
            {
                for (int s = 0; s < BLOCK_SIZE; ++s)
                    tail += fabs(surge->output[0][s]);
            }
        }

        return tail;
    };

    const auto oneShot = playAndMeasureTail(false);
    const auto looped = playAndMeasureTail(true);

    // Eight frames at 261 Hz is about 1300 samples, so by block 100 an unlooped sample is
    // long finished and only the DC blocker's decay is left
    REQUIRE(looped > 1.f);
    REQUIRE(oneShot < looped * 0.01f);
}

TEST_CASE("A Rejected Wavetable Header Leaves The Wavetable Alone", "[io]")
{
    SECTION("BuildWT keeps the previous table on a bad header")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        const auto before = wt.FlattenSource();

        wt_header wh;

        memset(&wh, 0, sizeof(wt_header));
        wh.n_samples = max_wtable_size * 2;
        wh.n_tables = 1;
        wh.flags = 0;

        std::vector<float> junk((size_t)wh.n_samples, 0.5f);

        REQUIRE(!wt.BuildWT(junk.data(), wh, false));

        // Crucially it does not now claim a size its buffers cannot back
        REQUIRE(wt.size == 64);
        REQUIRE(wt.n_tables == 8);
        REQUIRE(wt.everBuilt);
        REQUIRE(wt.FlattenSource() == before);
    }

    SECTION("Too many frames is rejected the same way")
    {
        Wavetable wt;
        buildRampWT(&wt, 8, 64);

        wt_header wh;

        memset(&wh, 0, sizeof(wt_header));
        wh.n_samples = 64;
        wh.n_tables = max_subtables + 1;
        wh.flags = 0;

        std::vector<float> junk((size_t)wh.n_samples * wh.n_tables, 0.5f);

        REQUIRE(!wt.BuildWT(junk.data(), wh, false));
        REQUIRE(wt.size == 64);
        REQUIRE(wt.n_tables == 8);
    }
}

TEST_CASE("A Patch With An Unbuildable Wavetable Does Not Leave The Oscillator Empty", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
    osc->type.val.i = ot_wavetable;

    // Big enough that a corrupted header still claims fewer bytes than the blob holds,
    // so it gets past the size guard in load_patch and reaches BuildWT
    buildRampWT(&osc->wt, 16, 2048);

    void *data = nullptr;
    auto sz = surge->storage.getPatch().save_patch(&data);
    REQUIRE(sz > 0);

    // Take a copy, since save_patch owns its buffer and we are about to scribble on it
    std::vector<char> blob((char *)data, (char *)data + sz);

    auto *ph = (sst::io::patch_header *)blob.data();
    const auto xmlsize = mech::endian_read_int32LE(ph->xmlsize);
    auto *wth = (wt_header *)(blob.data() + sizeof(sst::io::patch_header) + xmlsize);

    REQUIRE(mech::endian_read_int32LE(wth->n_samples) == 2048);

    // A frame size BuildWT must refuse
    wth->n_samples = mech::endian_write_int32LE(max_wtable_size * 2);
    wth->n_tables = mech::endian_write_int16LE(1);

    surge->storage.getPatch().load_patch(blob.data(), (int)blob.size(), false);

    auto &rt = surge->storage.getPatch().scene[0].osc[0].wt;

    // Either the previous table survived or a default was queued, but the oscillator is
    // never left describing a table it does not have
    REQUIRE(rt.size != max_wtable_size * 2);
    REQUIRE((rt.everBuilt || rt.queue_id == 0));

    surge->storage.perform_queued_wtloads();
    REQUIRE(rt.everBuilt);

    // And it can still be saved without tripping the assert in save_patch
    void *again = nullptr;
    REQUIRE(surge->storage.getPatch().save_patch(&again) > 0);
}

TEST_CASE("Hard Clip Modes Stream Only Valid Values", "[io]") // See issue 8240
{
    auto fromto = [](std::shared_ptr<SurgeSynthesizer> src,
                     std::shared_ptr<SurgeSynthesizer> dest) {
        void *d = nullptr;
        auto sz = src->saveRaw(&d);

        dest->loadRaw(d, sz, false);
    };

    SECTION("Valid Modes Round Trip")
    {
        auto ssrc = Surge::Headless::createSurge(44100);
        ssrc->storage.hardclipMode = SurgeStorage::HARDCLIP_TO_0DBFS;
        ssrc->storage.sceneHardclipMode[0] = SurgeStorage::BYPASS_HARDCLIP;
        ssrc->storage.sceneHardclipMode[1] = SurgeStorage::HARDCLIP_TO_0DBFS;
        auto sdst = Surge::Headless::createSurge(44100);

        fromto(ssrc, sdst);

        REQUIRE(sdst->storage.hardclipMode == SurgeStorage::HARDCLIP_TO_0DBFS);
        REQUIRE(sdst->storage.sceneHardclipMode[0] == SurgeStorage::BYPASS_HARDCLIP);
        REQUIRE(sdst->storage.sceneHardclipMode[1] == SurgeStorage::HARDCLIP_TO_0DBFS);
    }

    SECTION("Out Of Range Modes Fall Back To The Default")
    {
        // An unknown mode matches no case when clipping, which silently disables the clipper
        auto ssrc = Surge::Headless::createSurge(44100);
        ssrc->storage.hardclipMode = (SurgeStorage::HardClipMode)42;
        ssrc->storage.sceneHardclipMode[0] = (SurgeStorage::HardClipMode)0;
        ssrc->storage.sceneHardclipMode[1] = (SurgeStorage::HardClipMode)-3;
        auto sdst = Surge::Headless::createSurge(44100);

        fromto(ssrc, sdst);

        REQUIRE(sdst->storage.hardclipMode == SurgeStorage::HARDCLIP_TO_18DBFS);
        REQUIRE(sdst->storage.sceneHardclipMode[0] == SurgeStorage::HARDCLIP_TO_18DBFS);
        REQUIRE(sdst->storage.sceneHardclipMode[1] == SurgeStorage::HARDCLIP_TO_18DBFS);
    }
}

TEST_CASE("Load Patch By Path Preset Semantics", "[io]")
{
    /*
     * loadPatchByPath defaults to treating the file as a preset, which deliberately throws away
     * the name and category streamed in the patch and keeps whatever the caller passed. That is
     * right for dropping an arbitrary fxp onto a running session, and wrong for restoring a
     * periodic patch backup, which is Surge's own patch coming home.
     */
    auto path = fs::temp_directory_path() / "surge_test_preset_semantics.fxp";

    auto src = Surge::Headless::createSurge(44100);
    REQUIRE(src);

    src->storage.getPatch().name = "Plus Minus";
    src->storage.getPatch().category = "Malfunction/Leads";
    src->savePatchToPath(path, false);

    SECTION("Not As Preset Restores Streamed Name And Category")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        REQUIRE(surge->loadPatchByPath(path_to_string(path).c_str(), -1, "Plus Minus (23-16-20)",
                                       false));

        REQUIRE(surge->storage.getPatch().name == "Plus Minus");
        REQUIRE(surge->storage.getPatch().category == "Malfunction/Leads");
    }

    SECTION("As Preset Keeps The Caller Supplied Name")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        REQUIRE(surge->loadPatchByPath(path_to_string(path).c_str(), -1, "Plus Minus (23-16-20)"));

        REQUIRE(surge->storage.getPatch().name == "Plus Minus (23-16-20)");
        REQUIRE(surge->storage.getPatch().category == "Drag & Drop");
    }

    fs::remove(path);
}

TEST_CASE("Declining To Overwrite A Patch Keeps It Unsaved", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge);

    auto patchesPath = fs::temp_directory_path() / "surge_test_decline_overwrite";
    fs::remove_all(patchesPath);
    fs::create_directories(patchesPath / "Leads");

    auto existing = patchesPath / "Leads" / "Plus Minus.fxp";
    {
        std::ofstream o(existing, std::ios::binary);
    }

    surge->storage.userPatchesPath = patchesPath;
    surge->storage.getPatch().name = "Plus Minus";
    surge->storage.getPatch().category = "Leads";
    surge->storage.getPatch().isDirty = true;

    bool asked{false};
    surge->storage.okCancelProvider =
        [&asked](const std::string &, const std::string &, SurgeStorage::OkCancel,
                 std::function<void(SurgeStorage::OkCancel)> callback) {
            asked = true;
            callback(SurgeStorage::CANCEL);
        };

    surge->savePatch();

    bool isDirty = surge->storage.getPatch().isDirty;

    REQUIRE(asked);
    REQUIRE(isDirty);
    REQUIRE(fs::file_size(existing) == 0);

    fs::remove_all(patchesPath);
}

TEST_CASE("The Sample Play Count Deform Round Trips", "[io]")
{
    auto surge = Surge::Headless::createSurge(44100);
    REQUIRE(surge.get());

    auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
    osc->queue_type = ot_wavetable;

    for (int i = 0; i < 5; ++i)
        surge->process();

    auto &wt = osc->wt;
    buildRampWT(&wt, 8, 64);
    REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample | wtf_user_modified));

    auto &voices = osc->p[WavetableOscillator::wt_unison_voices];
    voices.deform_type = WavetableOscillator::SAMPLE_PLAY_COUNT;

    auto deformAfterRoundTrip = [&](int which) {
        void *data = nullptr;
        auto sz = surge->storage.getPatch().save_patch(&data);
        REQUIRE(sz > 0);
        surge->storage.getPatch().load_patch(data, sz, false);

        return surge->storage.getPatch()
            .scene[0]
            .osc[which]
            .p[WavetableOscillator::wt_unison_voices]
            .deform_type;
    };

    SECTION("through a patch")
    {
        REQUIRE(deformAfterRoundTrip(0) == WavetableOscillator::SAMPLE_PLAY_COUNT);
    }

    SECTION("and stays clear through a patch when it started clear")
    {
        voices.deform_type = WavetableOscillator::UNISON_VOICES;

        // A current revision patch must not pick the deform up from the migration
        REQUIRE(deformAfterRoundTrip(0) == WavetableOscillator::UNISON_VOICES);
    }

    SECTION("but does not ride along in the exported .wt file")
    {
        // The whole point of the deform living on the oscillator: the mode is a property of
        // the patch, not of the sample data, so it does not travel with the file
        auto f = fs::temp_directory_path() / "surge_unison_mode_deform.wt";
        REQUIRE(surge->storage.export_wt_wt_portable(f, &wt, ""));

        Wavetable back;
        std::string md;
        REQUIRE(surge->storage.load_wt_wt(path_to_string(f), &back, md));

        REQUIRE(back.flags & wtf_is_sample);
        REQUIRE(!(back.flags & wtf_user_modified));

        fs::remove(f);
    }

    SECTION("so two oscillators on the same table can read it differently")
    {
        auto *other = &(surge->storage.getPatch().scene[0].osc[1]);
        other->queue_type = ot_wavetable;

        for (int i = 0; i < 5; ++i)
            surge->process();

        buildRampWT(&other->wt, 8, 64);
        REQUIRE(other->wt.Reslice(-1, -1, other->wt.flags | wtf_is_sample));
        other->p[WavetableOscillator::wt_unison_voices].deform_type =
            WavetableOscillator::UNISON_VOICES;

        REQUIRE(deformAfterRoundTrip(0) == WavetableOscillator::SAMPLE_PLAY_COUNT);
        REQUIRE(deformAfterRoundTrip(1) == WavetableOscillator::UNISON_VOICES);
    }
}

TEST_CASE("Old Patches Keep Reading Unison Voices As A Sample Play Count", "[io]")
{
    // save_patch stamps the current ff_revision into the patch XML. Rewriting it in place is
    // what puts the loader on the pre-deform migration path; both numbers are the same width,
    // so the xml size recorded in the patch header stays correct.
    auto downgradeRevision = [](void *data, size_t sz) {
        const std::string from = "revision=\"" + std::to_string(ff_revision) + "\"";
        const std::string to = "revision=\"30\"";

        REQUIRE(from.size() == to.size());

        char *p = (char *)data;

        for (size_t i = 0; i + from.size() <= sz; ++i)
        {
            if (memcmp(p + i, from.c_str(), from.size()) == 0)
            {
                memcpy(p + i, to.c_str(), to.size());
                return true;
            }
        }

        return false;
    };

    struct Migrated
    {
        int flags;
        int deform;
    };

    auto roundTripAsOldPatch = [&](int oscType, int extraFlags, int unisonVoices) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge.get());

        auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
        osc->type.val.i = oscType;
        osc->p[WavetableOscillator::wt_unison_voices].val.i = unisonVoices;

        buildRampWT(&osc->wt, 8, 64);
        REQUIRE(osc->wt.Reslice(-1, -1, osc->wt.flags | extraFlags));

        void *data = nullptr;
        auto sz = surge->storage.getPatch().save_patch(&data);
        REQUIRE(sz > 0);
        REQUIRE(downgradeRevision(data, sz));

        surge->storage.getPatch().load_patch(data, sz, false);

        const auto &loaded = surge->storage.getPatch().scene[0].osc[0];

        return Migrated{(int)loaded.wt.flags,
                        loaded.p[WavetableOscillator::wt_unison_voices].deform_type};
    };

    SECTION("a sample gets the deform, so the count keeps meaning plays")
    {
        const auto m = roundTripAsOldPatch(ot_wavetable, wtf_is_sample, 3);

        REQUIRE(m.flags & wtf_is_sample);
        REQUIRE(m.deform == WavetableOscillator::SAMPLE_PLAY_COUNT);
        // Three plays was three plays then and is three plays now, so nothing pins it
        REQUIRE(!(m.flags & wtf_loop_sample));
    }

    SECTION("a voice count of seven or more also gets the loop flag")
    {
        // The old countdown stopped decrementing at 7, so these patches were looping forever
        // rather than playing nine times. Only the loop flag preserves that now that the
        // whole range is a literal count.
        const auto m = roundTripAsOldPatch(ot_wavetable, wtf_is_sample, 9);

        REQUIRE(m.deform == WavetableOscillator::SAMPLE_PLAY_COUNT);
        REQUIRE(m.flags & wtf_loop_sample);
    }

    SECTION("seven is the boundary")
    {
        REQUIRE(roundTripAsOldPatch(ot_wavetable, wtf_is_sample, 7).flags & wtf_loop_sample);
        REQUIRE(!(roundTripAsOldPatch(ot_wavetable, wtf_is_sample, 6).flags & wtf_loop_sample));
    }

    SECTION("a wavetable that is not a sample is left alone")
    {
        const auto m = roundTripAsOldPatch(ot_wavetable, 0, 9);

        REQUIRE(m.deform == WavetableOscillator::UNISON_VOICES);
        REQUIRE(!(m.flags & wtf_loop_sample));
    }

    SECTION("the window oscillator is left alone, since it never played samples")
    {
        const auto m = roundTripAsOldPatch(ot_window, wtf_is_sample, 9);

        REQUIRE(m.deform == WavetableOscillator::UNISON_VOICES);
        REQUIRE(!(m.flags & wtf_loop_sample));
    }
}

TEST_CASE("Sample Play Count Covers The Whole Unison Range", "[dsp]")
{
    // Eight frames at note 60 works out at roughly 40 to 50 blocks per play, so sixteen
    // plays finish around block 665 and land well inside the 1200 blocks below.
    //
    // Note that "stopped" is not "silent": the oscillator feeds a leaky integrator, so a
    // finished sample leaves an exponential tail that is still around 1e-2 a hundred blocks
    // later. The checks below therefore measure a stopped voice against one that is
    // genuinely still sounding in the same window, rather than against zero.
    auto energyIn = [](int voices, bool asPlayCount, bool loop, int fromBlock, int toBlock) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge.get());

        auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
        osc->queue_type = ot_wavetable;

        for (int i = 0; i < 5; ++i)
            surge->process();

        auto &wt = osc->wt;
        buildSineWT(&wt, 8, 1024);
        REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample | (loop ? wtf_loop_sample : 0)));

        osc->p[WavetableOscillator::wt_unison_voices].val.i = voices;
        osc->p[WavetableOscillator::wt_unison_voices].deform_type =
            asPlayCount ? WavetableOscillator::SAMPLE_PLAY_COUNT
                        : WavetableOscillator::UNISON_VOICES;

        surge->playNote(0, 60, 127, 0);

        float e = 0;

        for (int q = 0; q < 1200; ++q)
        {
            surge->process();

            if (q >= fromBlock && q < toBlock)
            {
                for (int s = 0; s < BLOCK_SIZE; ++s)
                    e += fabs(surge->output[0][s]);
            }
        }

        return e;
    };

    SECTION("a count of two stops after two plays")
    {
        const auto stopped = energyIn(2, true, false, 150, 250);
        const auto sounding = energyIn(9, true, false, 150, 250);

        REQUIRE(energyIn(2, true, false, 0, 40) > 1.f);
        REQUIRE(sounding > 1.f);
        REQUIRE(stopped < sounding * 0.01f);
    }

    SECTION("a count above six is a count, not a license to loop forever")
    {
        // The regression guard. The old countdown stopped decrementing at 7, so nine plays
        // used to sustain indefinitely; they now end around block 390.
        REQUIRE(energyIn(9, true, false, 150, 250) > 1.f);
        REQUIRE(energyIn(9, true, false, 1100, 1200) <
                energyIn(9, true, true, 1100, 1200) * 0.001f);
    }

    SECTION("the top of the range is still a count")
    {
        REQUIRE(energyIn(16, true, false, 400, 500) > 1.f);
        REQUIRE(energyIn(16, true, false, 1100, 1200) <
                energyIn(16, true, true, 1100, 1200) * 0.001f);
    }

    SECTION("the loop flag overrides the count entirely")
    {
        REQUIRE(energyIn(2, true, true, 1100, 1200) > 1.f);
    }

    SECTION("without the deform the count is unison and the sample plays once")
    {
        // Nine voices, but nine voices - so it is finished long before nine plays would be
        REQUIRE(energyIn(9, false, false, 0, 40) > 1.f);
        REQUIRE(energyIn(9, false, false, 150, 250) < energyIn(9, true, false, 150, 250) * 0.01f);
    }
}

TEST_CASE("Sample Wavetables Get Int16 Mipmaps", "[io]")
{
    // Anything reading the int16 tables and picking a mipmap level from the read rate gets
    // silence above the pitch that first selects a level other than zero
    Wavetable wt;
    buildSineWT(&wt, 8, 1024);
    REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample));
    REQUIRE(wt.flags & wtf_is_sample);
    REQUIRE(wt.SourceFrameCount() == 8);

    for (int level = 0; level < 4; ++level)
    {
        const int lsize = wt.size >> level;
        double sum = 0;

        for (int frame = 0; frame < wt.SourceFrameCount(); ++frame)
        {
            const short *f = wt.TableI16WeakPointers[level][frame];
            REQUIRE(f);

            for (int i = 0; i < lsize; ++i)
            {
                sum += fabs((double)f[i + FIRoffsetI16]);
            }
        }

        INFO("int16 mipmap level " << level);
        REQUIRE(sum > 0);
    }
}

TEST_CASE("The Window Oscillator Plays Samples", "[dsp]")
{
    // One frame per grain at the note frequency, so roughly 41 blocks per play at note 60.
    // "Stopped" is not "silent" - the voice rings down - so stopped cases are measured
    // against one still sounding in the same window rather than against zero.
    auto energyIn = [](int voices, bool asPlayCount, bool looped, float morph, int fromBlock,
                       int toBlock) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge.get());

        auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
        osc->queue_type = ot_window;

        // Let the type switch land first; it re-runs init_default_values
        for (int i = 0; i < 5; ++i)
            surge->process();

        // Without this the note starts at a random point inside the first grain, which with
        // Morph at 0.875 is the whole note, so the energy below swings by the full grain
        osc->retrigger.val.b = true;

        auto &wt = osc->wt;
        buildSineWT(&wt, 8, 1024);
        REQUIRE(wt.Reslice(-1, -1, wt.flags | wtf_is_sample | (looped ? wtf_loop_sample : 0)));
        REQUIRE(wt.SourceFrameCount() == 8);

        osc->p[WindowOscillator::win_morph].val.f = morph;
        osc->p[WindowOscillator::win_unison_voices].val.i = voices;
        osc->p[WindowOscillator::win_unison_voices].deform_type =
            asPlayCount ? WavetableOscillator::SAMPLE_PLAY_COUNT
                        : WavetableOscillator::UNISON_VOICES;

        // Morph comes through the scene data, so it needs a block to get there
        for (int i = 0; i < 2; ++i)
            surge->process();

        surge->playNote(0, 60, 127, 0);

        float e = 0;

        for (int q = 0; q < 1200; ++q)
        {
            surge->process();

            if (q >= fromBlock && q < toBlock)
            {
                for (int s = 0; s < BLOCK_SIZE; ++s)
                    e += fabs(surge->output[0][s]);
            }
        }

        return e;
    };

    SECTION("a oneshot sounds once and stops")
    {
        REQUIRE(energyIn(1, false, false, 0.f, 0, 40) > 1.f);
        REQUIRE(energyIn(1, false, false, 0.f, 150, 250) <
                energyIn(1, false, true, 0.f, 150, 250) * 0.01f);
    }

    SECTION("a looped sample keeps sounding")
    {
        REQUIRE(energyIn(1, false, true, 0.f, 1100, 1200) > 1.f);
    }

    SECTION("Morph is the start point, so a late start finishes sooner")
    {
        // Starting on the last of eight frames leaves about an eighth of the energy
        const auto fromStart = energyIn(1, false, false, 0.f, 0, 1200);
        const auto fromLate = energyIn(1, false, false, 0.875f, 0, 1200);

        REQUIRE(fromStart > 1.f);
        // It does sound, so this is a start point rather than silence
        REQUIRE(fromLate > 0.1f);
        REQUIRE(fromLate < fromStart * 0.25f);
    }

    SECTION("the play count deform applies here too")
    {
        REQUIRE(energyIn(4, true, false, 0.f, 100, 150) > 1.f);
        REQUIRE(energyIn(4, true, false, 0.f, 300, 400) <
                energyIn(4, true, true, 0.f, 300, 400) * 0.01f);
    }

    SECTION("without the deform the count is unison and the sample plays once")
    {
        REQUIRE(energyIn(4, false, false, 0.f, 0, 40) > 1.f);
        // Four voices rather than four plays, so it is long finished by then
        REQUIRE(energyIn(4, false, false, 0.f, 100, 150) <
                energyIn(4, true, false, 0.f, 100, 150) * 0.01f);
    }
}

TEST_CASE("Old Window Oscillator Patches Do Not Turn Into Samples", "[io]")
{
    auto roundTripAtRevision = [](int oscType, int revision) {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge.get());

        auto *osc = &(surge->storage.getPatch().scene[0].osc[0]);
        osc->type.val.i = oscType;

        buildRampWT(&osc->wt, 8, 64);
        REQUIRE(osc->wt.Reslice(-1, -1, osc->wt.flags | wtf_is_sample | wtf_loop_sample));

        void *data = nullptr;
        auto sz = surge->storage.getPatch().save_patch(&data);
        REQUIRE(sz > 0);

        if (revision != ff_revision)
        {
            // Same width, so the xml size in the patch header stays correct
            const std::string from = "revision=\"" + std::to_string(ff_revision) + "\"";
            const std::string to = "revision=\"" + std::to_string(revision) + "\"";

            REQUIRE(from.size() == to.size());

            char *p = (char *)data;
            bool found = false;

            for (size_t i = 0; i + from.size() <= sz && !found; ++i)
            {
                if (memcmp(p + i, from.c_str(), from.size()) == 0)
                {
                    memcpy(p + i, to.c_str(), to.size());
                    found = true;
                }
            }

            REQUIRE(found);
        }

        surge->storage.getPatch().load_patch(data, sz, false);

        return surge->storage.getPatch().scene[0].osc[0].wt.flags;
    };

    SECTION("a pre-feature window oscillator patch has the sample flags cleared")
    {
        // These sounded as wavetables, so honoring the flag would make them oneshots
        const auto flags = roundTripAtRevision(ot_window, 30);

        REQUIRE(!(flags & wtf_is_sample));
        REQUIRE(!(flags & wtf_loop_sample));
    }

    SECTION("a current revision window oscillator patch keeps them")
    {
        const auto flags = roundTripAtRevision(ot_window, ff_revision);

        REQUIRE(flags & wtf_is_sample);
        REQUIRE(flags & wtf_loop_sample);
    }

    SECTION("the wavetable oscillator is not caught by the window migration")
    {
        const auto flags = roundTripAtRevision(ot_wavetable, 30);

        REQUIRE(flags & wtf_is_sample);
        REQUIRE(flags & wtf_loop_sample);
    }
}

TEST_CASE("Compare To Original", "[io]") // See issue 7657
{
    auto cutoffOf = [](std::shared_ptr<SurgeSynthesizer> s) {
        return s->storage.getPatch().scene[0].filterunit[0].cutoff.val.f;
    };

    auto nudgeCutoff = [](std::shared_ptr<SurgeSynthesizer> s, float v01, bool external) {
        auto *p = &(s->storage.getPatch().scene[0].filterunit[0].cutoff);

        s->setParameter01(s->idForParameter(p), v01, external);
    };

    auto streamed = [](std::shared_ptr<SurgeSynthesizer> s) {
        void *d{nullptr};
        const auto sz = s->storage.getPatch().save_patch(&d);

        REQUIRE(sz > 0);

        // save_patch hands back the patch's own buffer, which the next call clobbers
        return std::vector<char>((char *)d, (char *)d + sz);
    };

    // Writes the current patch out and loads it back as a restore, which is what gives compare
    // a path to flip to. loadPatchByPath is the chokepoint that re-baselines.
    auto loadFromDisk = [](std::shared_ptr<SurgeSynthesizer> s, const fs::path &path) {
        s->savePatchToPath(path, false);
        REQUIRE(s->loadPatchByPath(path_to_string(path).c_str(), -1, "Compare Test", false));
    };

    SECTION("Round Trips To A Byte Identical Patch And Keeps The Dirty Flag")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_roundtrip.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        loadFromDisk(surge, path);

        const auto original = cutoffOf(surge);

        nudgeCutoff(surge, 0.2f, false);
        REQUIRE(cutoffOf(surge) != Approx(original));
        REQUIRE(surge->storage.getPatch().isDirty);

        const auto edited = cutoffOf(surge);

        // populateDawExtraState runs inside enterCompareToOriginal, so run it here too or the
        // two streams differ by the DAW state alone
        surge->populateDawExtraState();

        const auto before = streamed(surge);

        REQUIRE(surge->canCompareToOriginal());
        REQUIRE(surge->enterCompareToOriginal());
        REQUIRE(surge->isComparingToOriginal());

        // The original is what was on disk, and it is not dirty, because it is saved
        REQUIRE(cutoffOf(surge) == Approx(original));
        REQUIRE(!surge->storage.getPatch().isDirty);

        surge->exitCompareToOriginal();

        REQUIRE(!surge->isComparingToOriginal());
        REQUIRE(cutoffOf(surge) == Approx(edited));
        REQUIRE(surge->storage.getPatch().isDirty);

        surge->populateDawExtraState();

        const auto after = streamed(surge);

        REQUIRE(after.size() == before.size());
        REQUIRE(after == before);

        fs::remove(path);
    }

    SECTION("Toggling Does Not Touch The Baseline")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_toggle.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        loadFromDisk(surge, path);

        const auto original = cutoffOf(surge);

        nudgeCutoff(surge, 0.3f, false);

        const auto edited = cutoffOf(surge);

        for (int i = 0; i < 3; ++i)
        {
            REQUIRE(surge->enterCompareToOriginal());
            REQUIRE(cutoffOf(surge) == Approx(original));

            surge->exitCompareToOriginal();
            REQUIRE(cutoffOf(surge) == Approx(edited));
        }

        fs::remove(path);
    }

    SECTION("A Pathless Patch Falls Back To A Blob")
    {
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        // Nothing on disk behind this one, which is the drag and drop and DAW restore case
        surge->rebaselineCompareToOriginal(fs::path{});

        REQUIRE(surge->compareOriginalPath.empty());
        REQUIRE(surge->compareOriginalBlobSize > 0);
        REQUIRE(surge->canCompareToOriginal());

        const auto original = cutoffOf(surge);

        nudgeCutoff(surge, 0.4f, false);

        REQUIRE(surge->enterCompareToOriginal());
        REQUIRE(cutoffOf(surge) == Approx(original));

        surge->exitCompareToOriginal();
    }

    SECTION("A Preset Load Keeps Its Displayed Name Across A Toggle")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_preset.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        surge->storage.getPatch().name = "Streamed Name";
        surge->storage.getPatch().category = "Streamed Category";
        surge->savePatchToPath(path, false);

        // As a preset, which is what the browser and drag & drop both do: the name and
        // category in the file are dropped in favour of the caller's. Compare reloads as a
        // restore, so without care the toggle would rename the patch under the user.
        REQUIRE(surge->loadPatchByPath(path_to_string(path).c_str(), -1, "Dropped In", true));

        REQUIRE(surge->compareOriginalPath == path);
        REQUIRE(surge->compareOriginalBlobSize == 0);
        REQUIRE(surge->storage.getPatch().name == "Dropped In");

        nudgeCutoff(surge, 0.45f, false);
        REQUIRE(surge->enterCompareToOriginal());

        REQUIRE(surge->storage.getPatch().name == "Dropped In");
        REQUIRE(surge->storage.getPatch().category == "Drag & Drop");

        surge->exitCompareToOriginal();

        REQUIRE(surge->storage.getPatch().name == "Dropped In");

        fs::remove(path);
    }

    SECTION("Compare Is Unavailable Once The Remembered File Is Gone")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_vanishes.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        loadFromDisk(surge, path);
        REQUIRE(surge->canCompareToOriginal());

        fs::remove(path);

        REQUIRE(!surge->canCompareToOriginal());
        REQUIRE(!surge->enterCompareToOriginal());
        REQUIRE(!surge->isComparingToOriginal());
    }

    SECTION("Only Edits From Surge's Own UI End Compare Mode")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_external.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        loadFromDisk(surge, path);
        nudgeCutoff(surge, 0.5f, false);

        REQUIRE(surge->enterCompareToOriginal());
        REQUIRE(!surge->compareEditObserved);

        // Host automation and the DAW's generic editor, for both VST3 and CLAP
        nudgeCutoff(surge, 0.6f, true);
        REQUIRE(!surge->compareEditObserved);

        // A MIDI CC landing on a learned parameter
        surge->setParameterSmoothed(
            surge->idForParameter(&(surge->storage.getPatch().scene[0].filterunit[0].cutoff))
                .getSynthSideId(),
            0.65f);
        REQUIRE(!surge->compareEditObserved);

        // Host macro automation
        surge->setMacroParameter01(0, 0.7f);
        REQUIRE(!surge->compareEditObserved);

        nudgeCutoff(surge, 0.8f, false);
        REQUIRE(surge->compareEditObserved);

        fs::remove(path);
    }

    SECTION("A Wavetable Patch Does Not Fall Straight Back Out Of Compare")
    {
        /*
         * The wavetable queue is drained after the patch load that queued it and dirties the
         * patch as it goes, which would read as the user editing and end compare immediately.
         */
        auto path = fs::temp_directory_path() / "surge_test_compare_wavetable.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        surge->storage.getPatch().scene[0].osc[0].queue_type = ot_wavetable;

        for (int i = 0; i < 5; ++i)
        {
            surge->process();
        }

        loadFromDisk(surge, path);
        nudgeCutoff(surge, 0.55f, false);

        REQUIRE(surge->enterCompareToOriginal());

        surge->storage.perform_queued_wtloads();

        for (int i = 0; i < 5; ++i)
        {
            surge->process();
        }

        REQUIRE(!surge->compareEditObserved);
        REQUIRE(surge->isComparingToOriginal());

        surge->exitCompareToOriginal();

        fs::remove(path);
    }

    SECTION("Saving Re-Baselines, But A Backup Does Not")
    {
        auto path = fs::temp_directory_path() / "surge_test_compare_rebaseline.fxp";
        auto backup = fs::temp_directory_path() / "surge_test_compare_backup.fxp";
        auto surge = Surge::Headless::createSurge(44100);
        REQUIRE(surge);

        loadFromDisk(surge, path);
        REQUIRE(surge->compareOriginalPath == path);

        nudgeCutoff(surge, 0.75f, false);

        // The backup discipline: refreshPatchList false means touch no bookkeeping at all
        surge->savePatchToPath(backup, false);
        REQUIRE(surge->compareOriginalPath == path);

        // What savePatchToPath does for a real Save As, without the patch list rebuild that
        // makes the full call far too heavy for a unit test
        surge->rebaselineCompareToOriginal(backup);

        REQUIRE(surge->compareOriginalPath == backup);
        REQUIRE(surge->compareOriginalBlobSize == 0);

        const auto edited = cutoffOf(surge);

        REQUIRE(surge->enterCompareToOriginal());
        REQUIRE(cutoffOf(surge) == Approx(edited));

        surge->exitCompareToOriginal();

        fs::remove(path);
        fs::remove(backup);
    }
}
