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

#ifndef SURGE_SRC_COMMON_DSP_EFFECTS_PHASEREFFECT_H
#define SURGE_SRC_COMMON_DSP_EFFECTS_PHASEREFFECT_H

#include "Effect.h"
#include "SurgeSSTFXAdapter.h"
#include "sst/effects/Phaser.h"

class PhaserEffect
    : public surge::sstfx::SurgeSSTFXBase<sst::effects::phaser::Phaser<surge::sstfx::SurgeFXConfig>>
{
  public:
    PhaserEffect(SurgeStorage *storage, FxStorage *fxdata, pdata *pd)
        : surge::sstfx::SurgeSSTFXBase<sst::effects::phaser::Phaser<surge::sstfx::SurgeFXConfig>>(
              storage, fxdata, pd)
    {
    }

    virtual ~PhaserEffect() = default;

    virtual void init_ctrltypes() override;
    virtual void handleStreamingMismatches(int streamingRevision,
                                           int currentSynthStreamingRevision) override;
    virtual const char *group_label(int id) override;
    virtual int group_label_ypos(int id) override;

    // Apply the sst-effects remapping from an older Phaser streaming version to a
    // Surge FxStorage. Shared by the synth patch stream and the surge-fx plugin.
    static void remapFromStreamingVersion(FxStorage *fxdata, int16_t streamedFrom);
};

#endif // SURGE_SRC_COMMON_DSP_EFFECTS_PHASEREFFECT_H
