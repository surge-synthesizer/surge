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

#ifndef SURGE_SRC_COMMON_DSP_EFFECTS_CONVOLUTIONEFFECT_H
#define SURGE_SRC_COMMON_DSP_EFFECTS_CONVOLUTIONEFFECT_H

#include "Effect.h"
#include <filters/BiquadFilter.h>
#include <sst/basic-blocks/dsp/SSESincDelayLine.h>
#include <sst/filters/CytomicTilt.h>
#include <vembertech/lipol.h>

#include <fft_convolve.hpp>

class ConvolutionEffect : public Effect
{
  public:
    enum convolution_params
    {
        convolution_delay = 0,
        convolution_size = 1,
        convolution_start = 2,
        convolution_reverse = 3,
        convolution_tilt_center = 4,
        convolution_tilt_slope = 5,
        convolution_locut_freq = 6,
        convolution_hicut_freq = 7,
        convolution_mix = 8,
    };

    bool initialized;

    ConvolutionEffect(SurgeStorage *storage, FxStorage *fxdata, pdata *pd);

    const char *get_effectname() override;
    const char *group_label(int id) override;
    int group_label_ypos(int id) override;

    void init() override;
    void userDataChanged() override;
    void init_ctrltypes() override;
    void init_default_values() override;
    int get_ringout_decay() override;
    void process(float *dataL, float *dataR) override;
    void process_only_control() override;

  private:
    void prep_ir();
    void set_params();

    // Rebuilding the IR drops the convolvers' history, so Size/Start/Reverse changes are
    // applied with the wet signal faded out, and no more often than this.
    static constexpr float rebuildFadeSeconds{0.01f};
    static constexpr float rebuildIntervalSeconds{0.2f};

    // The only host-specific question the rebuild policy asks; an FXConfig hook in sst-effects
    bool isInEditGesture(int idx) const;
    bool hasIR() const;
    bool irParamsChanged() const;
    bool rebuildDue() const;
    void applyRebuild();
    void advanceFade();
    void endFadeBlock();

    enum class Rebuild
    {
        None,
        FadingOut,
        FadingIn
    } rebuild_{Rebuild::None};
    float fadeLevel_{1.f};
    int rebuildCooldownBlocks_{0};
    bool irChangePending_{false};
    // With no IR the effect passes the dry signal through, so fades to or from that state
    // crossfade the whole output with the dry signal instead of fading just the wet one
    bool fadeToDry_{false};
    alignas(16) std::array<float, BLOCK_SIZE> fadeGain_;
    alignas(16) std::array<float, BLOCK_SIZE> dryL_;
    alignas(16) std::array<float, BLOCK_SIZE> dryR_;

    pffft::TwoStageConvolver convolverL_;
    pffft::TwoStageConvolver convolverR_;
    std::size_t irSize_;
    alignas(16) std::array<float, BLOCK_SIZE> workL_;
    alignas(16) std::array<float, BLOCK_SIZE> workR_;
    alignas(16) std::array<float, BLOCK_SIZE> delayedL_;
    alignas(16) std::array<float, BLOCK_SIZE> delayedR_;
    lipol_ps_blocksz mix_;
    BiquadFilter lc_, hc_;
    sst::filters::CytomicTilt tilt_;

    using delay_t = sst::basic_blocks::dsp::SSESincDelayLine<1 << 19>;
    delay_t delayL_;
    delay_t delayR_;
    lag<float> delayTime_;
    bool delay_latched_;

    // Stored values.
    float old_samplerate_;
    float old_convolution_size_;
    float old_start_;
    float old_reverse_;
    bool old_reverse_deactivated_;
};

#endif // SURGE_SRC_COMMON_DSP_EFFECTS_CONVOLUTIONEFFECT_H
