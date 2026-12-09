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
#include "ConvolutionEffect.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>

#include <CDSPResampler.h>
#include "sst/basic-blocks/tables/SincTableProvider.h"

namespace
{

static constexpr double Q = 0.707;

void normalize(std::span<float> L, std::span<float> R)
{
    float maxL = std::numeric_limits<float>().lowest();
    float maxR = std::numeric_limits<float>().lowest();

    auto F = [](float accum, float f) { return accum + (f * f); };
    maxL = std::reduce(L.begin(), L.end(), 0.f, F);
    maxR = std::reduce(R.begin(), R.end(), 0.f, F);

    float scale = 1.f;
    float max = std::max(maxL, maxR);
    if (max > 1e-3f)
    {
        scale = std::sqrt(1.f / (2.f * max));
        scale = std::min(scale, 2.f);
        for (float &f : L)
            f *= scale;
        for (float &f : R)
            f *= scale;
    }
}

} // namespace

ConvolutionEffect::ConvolutionEffect(SurgeStorage *storage, FxStorage *fxdata, pdata *pd)
    : Effect(storage, fxdata, pd), initialized(false), lc_(storage), hc_(storage),
      delayL_(storage->sinctable), delayR_(storage->sinctable), delayTime_(.001)
{
    mix_.set_blocksize(BLOCK_SIZE);

    // If our userdata contains a filename but no actual channels, that means
    // we should load it here. Keep in mind this operation could take time.
    if (storage->load_audio_file)
    {
        if (fxdata->user_data.contains("filename") && !(fxdata->user_data.contains("left")))
        {
            auto f = fxdata->by_key("filename").to_string();
            auto t = storage->load_audio_file(f);
            auto &v = std::get<1>(t);

            if (v.empty())
            {
                storage->reportError(
                    fmt::format(
                        "Impulse response sample at\n\n{}\n\ncould not be loaded. Perhaps it was "
                        "renamed or moved to another location?",
                        f),
                    "Load Error");
            }
            else
            {
                fxdata->user_data.emplace("irname", ArbitraryBlockStorage::from_string(
                                                        path_to_string(string_to_path(f).stem())));
                fxdata->user_data.emplace("samplerate", ArbitraryBlockStorage::from_float(
                                                            static_cast<float>(std::get<0>(t))));
                fxdata->user_data.emplace("left", ArbitraryBlockStorage::from_floats(v[0]));
                if (v.size() >= 2)
                    fxdata->user_data.emplace("right", ArbitraryBlockStorage::from_floats(v[1]));
            }
        }
    }
}

const char *ConvolutionEffect::get_effectname() { return "convolution"; }

const char *ConvolutionEffect::group_label(int id)
{
    switch (id)
    {
    case 0:
        return "Impulse Response";
    case 1:
        return "Filter";
    case 2:
        return "Output";
    }
    return 0;
}

int ConvolutionEffect::group_label_ypos(int id)
{
    switch (id)
    {
    case 0:
        return 1;
    case 1:
        return 13;
    case 2:
        return 23;
    }
    return 0;
}

void ConvolutionEffect::init()
{
    // An IR can be removed from a running instance, so drop any convolver from a previous one.
    initialized = false;
    rebuild_ = Rebuild::None;
    fadeLevel_ = 1.f;
    rebuildCooldownBlocks_ = 0;
    irChangePending_ = false;
    fadeToDry_ = false;

    if (!hasIR())
        return;

    prep_ir();

    lc_.coeff_HP(lc_.calc_omega(*pd_float[convolution_locut_freq] / 12.0), Q);
    hc_.coeff_LP(lc_.calc_omega(*pd_float[convolution_hicut_freq] / 12.0), Q);
    lc_.coeff_instantize();
    hc_.coeff_instantize();
    tilt_.setCoeff(440 * storage->note_to_pitch_ignoring_tuning(*pd_float[convolution_tilt_center]),
                   0, storage->samplerate_inv,
                   storage->db_to_linear(*pd_float[convolution_tilt_slope] * 0.5f));
    mix_.set_target(fxdata->p[convolution_mix].val.f);
    delay_latched_ = false;
}

void ConvolutionEffect::init_ctrltypes()
{
    static struct ConvolutionDeactivator : public ParameterDynamicDeactivationFunction
    {
        bool getValue(const Parameter *p) const override
        {
            auto fx = &(p->storage->getPatch().fx[p->ctrlgroup_entry]);
            auto idx = p - fx->p;

            if (idx == convolution_tilt_slope)
            {
                return fx->p[convolution_tilt_center].deactivated;
            }

            return false;
        }

        Parameter *getPrimaryDeactivationDriver(const Parameter *p) const override
        {
            auto fx = &(p->storage->getPatch().fx[p->ctrlgroup_entry]);
            auto idx = p - fx->p;

            if (idx == convolution_tilt_slope)
            {
                return &(fx->p[convolution_tilt_center]);
            }

            return nullptr;
        }
    } tiltDeact;

    Effect::init_ctrltypes();

    fxdata->p[convolution_delay].set_name("Pre-Delay");
    fxdata->p[convolution_delay].set_type(ct_convolution_delay);
    fxdata->p[convolution_delay].posy_offset = 3;

    fxdata->p[convolution_size].set_name("Size");
    fxdata->p[convolution_size].set_type(ct_percent);
    fxdata->p[convolution_size].val_min.f = 0.5f;
    fxdata->p[convolution_size].val_max.f = 2.f;
    fxdata->p[convolution_size].val_default.f = 1.f;
    fxdata->p[convolution_size].modulateable = false;
    fxdata->p[convolution_size].posy_offset = 3;

    fxdata->p[convolution_start].set_name("Start");
    fxdata->p[convolution_start].set_type(ct_percent);
    fxdata->p[convolution_start].val_max.f = 0.9f;
    fxdata->p[convolution_start].modulateable = false;
    fxdata->p[convolution_start].posy_offset = 3;

    fxdata->p[convolution_reverse].set_name("Reverse From");
    fxdata->p[convolution_reverse].set_type(ct_percent_deactivatable);
    fxdata->p[convolution_reverse].val_max.f = 0.5f;
    fxdata->p[convolution_reverse].modulateable = false;
    fxdata->p[convolution_reverse].posy_offset = 3;

    // Each change to these rebuilds the IR
    for (auto idx : {convolution_size, convolution_start, convolution_reverse})
        fxdata->p[idx].expensive_to_change = true;

    fxdata->p[convolution_tilt_center].set_name("Tilt Center");
    fxdata->p[convolution_tilt_center].set_type(ct_freq_audible_deactivatable);
    fxdata->p[convolution_tilt_center].set_extend_range(false);
    fxdata->p[convolution_tilt_center].posy_offset = 5;

    fxdata->p[convolution_tilt_slope].set_name("Tilt Slope");
    fxdata->p[convolution_tilt_slope].set_type(ct_decibel_extra_narrow);
    fxdata->p[convolution_tilt_slope].posy_offset = 5;
    fxdata->p[convolution_tilt_slope].dynamicDeactivation = &tiltDeact;

    fxdata->p[convolution_locut_freq].set_name("Low Cut");
    fxdata->p[convolution_locut_freq].set_type(ct_freq_audible_deactivatable_hp);
    fxdata->p[convolution_locut_freq].posy_offset = 5;
    fxdata->p[convolution_hicut_freq].set_name("High Cut");
    fxdata->p[convolution_hicut_freq].set_type(ct_freq_audible_deactivatable_lp);
    fxdata->p[convolution_hicut_freq].posy_offset = 5;

    fxdata->p[convolution_mix].set_name("Mix");
    fxdata->p[convolution_mix].set_type(ct_percent);
    fxdata->p[convolution_mix].val_default.f = 1.f;
    fxdata->p[convolution_mix].posy_offset = 7;
}

void ConvolutionEffect::init_default_values()
{
    fxdata->p[convolution_delay].val.f = 0.f;
    fxdata->p[convolution_size].val.f = 1.f;
    fxdata->p[convolution_start].val.f = 0.f;
    fxdata->p[convolution_reverse].val.f = 0.f;
    fxdata->p[convolution_reverse].deactivated = true;
    fxdata->p[convolution_tilt_center].deactivated = true;
    fxdata->p[convolution_tilt_slope].val.f = 0.f;
    fxdata->p[convolution_locut_freq].val.f = fxdata->p[convolution_locut_freq].val_min.f;
    fxdata->p[convolution_locut_freq].deactivated = true;
    fxdata->p[convolution_hicut_freq].val.f = fxdata->p[convolution_hicut_freq].val_max.f;
    fxdata->p[convolution_hicut_freq].deactivated = true;
    fxdata->p[convolution_mix].val.f = 1.f;
}

int ConvolutionEffect::get_ringout_decay()
{
    if (!initialized)
        return 0;

    return std::ceil(static_cast<float>(irSize_ + delayTime_.v) / static_cast<float>(BLOCK_SIZE));
}

void ConvolutionEffect::process(float *dataL, float *dataR)
{
    if (!initialized)
        return;

    set_params();

    if (!initialized)
        return;

    for (std::size_t i = 0; i < BLOCK_SIZE; i++)
    {
        delayL_.write(dataL[i]);
        delayR_.write(dataR[i]);
    }

    // Cut out some annoying non-SSEable moves if we can.
    if (delayTime_.v != 0 || delay_latched_)
    {
        const float delay_samples = std::max(
            delayTime_.v,
            static_cast<float>(sst::basic_blocks::tables::SurgeSincTableProvider::FIRipol_N) / 2);
        for (std::size_t i = 0; i < BLOCK_SIZE; i++)
        {
            delayedL_[i] = delayL_.read(delay_samples + (BLOCK_SIZE - 1 - i));
            delayedR_[i] = delayR_.read(delay_samples + (BLOCK_SIZE - 1 - i));
            if (i < BLOCK_SIZE - 1)
                delayTime_.process();
        }
    }
    else
    {
        std::copy(dataL, dataL + BLOCK_SIZE, delayedL_.begin());
        std::copy(dataR, dataR + BLOCK_SIZE, delayedR_.begin());
    }

    convolverL_.process(delayedL_, workL_);
    convolverR_.process(delayedR_, workR_);
    if (!fxdata->p[convolution_tilt_center].deactivated)
        tilt_.processBlock<BLOCK_SIZE>(workL_.data(), workR_.data(), workL_.data(), workR_.data());
    if (!fxdata->p[convolution_locut_freq].deactivated)
        lc_.process_block(workL_.data(), workR_.data());
    if (!fxdata->p[convolution_hicut_freq].deactivated)
        hc_.process_block(workL_.data(), workR_.data());

    const bool fading = rebuild_ != Rebuild::None;
    if (fading)
    {
        advanceFade();
        if (fadeToDry_)
        {
            std::copy(dataL, dataL + BLOCK_SIZE, dryL_.begin());
            std::copy(dataR, dataR + BLOCK_SIZE, dryR_.begin());
        }
        else
        {
            for (std::size_t i = 0; i < BLOCK_SIZE; i++)
            {
                workL_[i] *= fadeGain_[i];
                workR_[i] *= fadeGain_[i];
            }
        }
    }

    mix_.fade_2_blocks_inplace(dataL, workL_.data(), dataR, workR_.data());

    if (fading)
    {
        if (fadeToDry_)
        {
            for (std::size_t i = 0; i < BLOCK_SIZE; i++)
            {
                dataL[i] = dryL_[i] + fadeGain_[i] * (dataL[i] - dryL_[i]);
                dataR[i] = dryR_[i] + fadeGain_[i] * (dataR[i] - dryR_[i]);
            }
        }
        endFadeBlock();
    }
}

// Audio thread, from SurgeSynthesizer::loadFx with fxSpawnMutex held
void ConvolutionEffect::userDataChanged()
{
    // Already running: fxdata->user_data now holds the incoming IR, while the outgoing one lives
    // on in the convolvers (see prep_ir), so it can keep playing through the fade out
    if (initialized)
    {
        irChangePending_ = true;
        return;
    }

    init();

    if (initialized)
    {
        rebuild_ = Rebuild::FadingIn;
        fadeLevel_ = 0.f;
        fadeToDry_ = true;
    }
}

bool ConvolutionEffect::hasIR() const
{
    auto &ud = fxdata->user_data;
    return ud.contains("irname") && ud.contains("samplerate") && ud.contains("left") &&
           ud.at("left") && !ud.at("left")->empty();
}

bool ConvolutionEffect::irParamsChanged() const
{
    return fxdata->p[convolution_size].val.f != old_convolution_size_ ||
           fxdata->p[convolution_start].val.f != old_start_ ||
           fxdata->p[convolution_reverse].val.f != old_reverse_ ||
           fxdata->p[convolution_reverse].deactivated != old_reverse_deactivated_;
}

void ConvolutionEffect::advanceFade()
{
    const float step = 1.f / (rebuildFadeSeconds * storage->samplerate);
    const float delta = (rebuild_ == Rebuild::FadingOut) ? -step : step;

    for (std::size_t i = 0; i < BLOCK_SIZE; i++)
    {
        fadeLevel_ = std::clamp(fadeLevel_ + delta, 0.f, 1.f);
        fadeGain_[i] = fadeLevel_;
    }
}

bool ConvolutionEffect::rebuildDue() const
{
    return rebuildCooldownBlocks_ == 0 && (irChangePending_ || irParamsChanged());
}

void ConvolutionEffect::applyRebuild()
{
    irChangePending_ = false;
    rebuildCooldownBlocks_ =
        static_cast<int>(std::ceil(rebuildIntervalSeconds * storage->samplerate / BLOCK_SIZE));

    if (hasIR())
        prep_ir();
    else
        initialized = false;
}

void ConvolutionEffect::endFadeBlock()
{
    if (rebuild_ == Rebuild::FadingOut && fadeLevel_ == 0.f)
    {
        applyRebuild();
        rebuild_ = initialized ? Rebuild::FadingIn : Rebuild::None;
    }
    else if (rebuild_ == Rebuild::FadingIn && fadeLevel_ == 1.f)
    {
        rebuild_ = Rebuild::None;
        fadeToDry_ = false;
    }
}

void ConvolutionEffect::process_only_control()
{
    if (!initialized)
        return;

    // Rung out, so there's no tail to protect: apply changes, and finish any fade, right away
    if (rebuildCooldownBlocks_ > 0)
        rebuildCooldownBlocks_--;

    if (rebuild_ == Rebuild::FadingOut || (rebuild_ == Rebuild::None && rebuildDue()))
        applyRebuild();

    rebuild_ = Rebuild::None;
    fadeLevel_ = 1.f;
    fadeToDry_ = false;
}

// Everything is copied out of fxdata->user_data here, and the convolvers keep their own
// FFT'd copy of the IR, so nothing refers to user_data afterwards. The IR crossfade relies on
// this: user_data can already hold the next IR while the convolvers still play the last one.
void ConvolutionEffect::prep_ir()
{
    bool s = true;
    // Get the IR ready. Resample it to match the synth sample rate, and
    // normalize it so the overall magnitude is 1.
    const float inputRate = fxdata->by_key("samplerate").to_float();
    const float outputRate = storage->samplerate * fxdata->p[convolution_size].val.f;
    const float ratio = outputRate / inputRate;

    // Left channel (or mono).
    auto L = fxdata->by_key("left").as<float>();

    r8b::CDSPResampler resampler(inputRate, outputRate, L.size());

    using ir_t = sst::cpputils::DynArray<float, sst::cpputils::AlignedAllocator<float, 16>>;
    ir_t irL(resampler.getMaxOutLen(0));
    ir_t irR(resampler.getMaxOutLen(0));

    // Resampler needs it in double-precision.
    sst::cpputils::DynArray<double> in(L.size()), out(resampler.getMaxOutLen(0));
    std::copy(L.begin(), L.end(), in.begin());

    resampler.oneshot(in.data(), in.size(), out.data(), out.size());
    std::copy(out.begin(), out.end(), irL.begin());

    if (fxdata->user_data.contains("right"))
    {
        auto R = fxdata->by_key("right").as<float>();
        std::copy(R.begin(), R.end(), in.begin());
        resampler.oneshot(in.data(), in.size(), out.data(), out.size());
        std::copy(out.begin(), out.end(), irR.begin());
    }
    else
    {
        irR = irL;
    }

    std::span<float> irLsub = irL;
    std::span<float> irRsub = irR;
    if (!fxdata->p[convolution_reverse].deactivated)
    {
        irLsub = irLsub.subspan(
            0, irLsub.size() - std::floor(irLsub.size() * fxdata->p[convolution_start].val.f));
        irRsub = irRsub.subspan(
            0, irRsub.size() - std::floor(irRsub.size() * fxdata->p[convolution_start].val.f));

        std::size_t d = std::floor(std::distance(irLsub.begin(), irLsub.end()) *
                                   fxdata->p[convolution_reverse].val.f);
        std::reverse(irLsub.begin() + d, irLsub.end());
        std::reverse(irRsub.begin() + d, irRsub.end());
    }
    else
    {
        irLsub = irLsub.subspan(std::floor(irLsub.size() * fxdata->p[convolution_start].val.f));
        irRsub = irRsub.subspan(std::floor(irRsub.size() * fxdata->p[convolution_start].val.f));
    }

    normalize(irLsub, irRsub);
    irSize_ = irLsub.size();
    // Experimentally: in very very long reverbs, 16k tail / 128 head matches
    // the CPU usage of ReaVerb (without using background threads) for very long
    // reverbs. For shorter reverbs we're probably about 1.5 - 1.75x worse which
    // is solid given that we use a pretty simple two-stage algorithm. It's
    // kinda hard to measure directly on shorter stuff since Surge has a
    // baseline CPU usage. This is all pretty vibes-based and if anyone has a
    // more rigorous way of determining these please let us know.
    int hd_size = 0, tl_size = 0;
    for (int i = 1; i <= 14; i++)
    {
        tl_size = 1 << i; // maxes out at 16384
        const int div = irSize_ / tl_size;
        if (div <= 8)
            break;
    }
    hd_size = tl_size / 64;
    hd_size = std::max(hd_size, std::max(BLOCK_SIZE, 16));
    // IRs under ~144 samples (short ones, or trimmed by Start) would get a tail block smaller
    // than the head, which the convolver rejects
    tl_size = std::max(tl_size, hd_size);
    s = s && convolverL_.init(hd_size, tl_size, irLsub);
    s = s && convolverR_.init(hd_size, tl_size, irRsub);
    if (!s)
    {
        initialized = false;
        storage->reportError(
            "Error initializing the convolution engine. The effect will not process audio!",
            "Convolution Error");
        return;
    }

    initialized = true;
    old_samplerate_ = storage->samplerate;
    old_convolution_size_ = fxdata->p[convolution_size].val.f;
    old_start_ = fxdata->p[convolution_start].val.f;
    old_reverse_ = fxdata->p[convolution_reverse].val.f;
    old_reverse_deactivated_ = fxdata->p[convolution_reverse].deactivated;
}

void ConvolutionEffect::set_params()
{
    lc_.coeff_HP(lc_.calc_omega(*pd_float[convolution_locut_freq] / 12.0), Q);
    hc_.coeff_LP(lc_.calc_omega(*pd_float[convolution_hicut_freq] / 12.0), Q);
    tilt_.setCoeffForBlock<BLOCK_SIZE>(
        440 * storage->note_to_pitch_ignoring_tuning(*pd_float[convolution_tilt_center]), 0,
        storage->samplerate_inv, storage->db_to_linear(*pd_float[convolution_tilt_slope] * 0.5f));
    mix_.set_target_smoothed(*pd_float[convolution_mix]);

    float delay_samples = storage->samplerate * *pd_float[convolution_delay];
    if (delay_samples > 0)
        delay_latched_ = true;
    delayTime_.newValue(delay_samples);
    delayTime_.process();

    // The stream is interrupted by a sample rate change anyway, so there's nothing to fade
    if (storage->samplerate != old_samplerate_)
    {
        prep_ir();
        return;
    }

    if (rebuildCooldownBlocks_ > 0)
        rebuildCooldownBlocks_--;

    if (rebuild_ == Rebuild::None && rebuildDue())
    {
        rebuild_ = Rebuild::FadingOut;
        fadeToDry_ = !hasIR();
    }
}
