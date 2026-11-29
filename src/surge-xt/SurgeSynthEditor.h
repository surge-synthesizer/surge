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

#ifndef SURGE_SRC_SURGE_XT_SURGESYNTHEDITOR_H
#define SURGE_SRC_SURGE_XT_SURGESYNTHEDITOR_H

#include "SurgeSynthProcessor.h"
#include "SkinSupport.h"
#include "juce/JuceAPICope.h"

#include "juce_audio_utils/juce_audio_utils.h"

#include <forward_list>
#include "version.h"

class SurgeGUIEditor;
class SurgeJUCELookAndFeel;

//==============================================================================

class SurgeSynthEditor : public juce::AudioProcessorEditor,
                         public juce::AsyncUpdater,
                         public juce::FileDragAndDropTarget,
                         public juce::KeyListener
{
  public:
    SurgeSynthEditor(SurgeSynthProcessor &);
    ~SurgeSynthEditor();

    static constexpr int extraYSpaceForVirtualKeyboard = 50;

    //==============================================================================
    void paint(juce::Graphics &) override;
    void resized() override;
    /**
     * Whether the window manager has imposed a standalone window size which doesn't match
     * our fixed aspect ratio
     * @return true if the size was not decided by our constrainer
     *
     * Tiling window managers (Hyprland, sway, i3...) or maximize/snap actions can do this.
     * Fighting them causes a resize/rezoom ping-pong, so in that case we scale the UI to
     * fit the window instead, like we do in fullscreen mode.
     */
    bool isWindowSizeImposedByWindowManager() const;
    /**
     * Set while Surge resizes the editor itself (zoom change, virtual keyboard toggle...).
     * The standalone window only catches up after resized() has run, so its area doesn't
     * match the new aspect ratio yet, which must not be mistaken for a size imposed by the WM.
     */
    int ownResizeGuard{0};
    struct OwnResize
    {
        OwnResize(SurgeSynthEditor *ed) : editor(ed) { editor->ownResizeGuard++; }
        ~OwnResize() { editor->ownResizeGuard--; }
        SurgeSynthEditor *editor{nullptr};
    };
    int rezoomGuard{0};
    struct BlockRezoom
    {
        BlockRezoom(SurgeSynthEditor *ed) : editor(ed) { editor->rezoomGuard++; }
        ~BlockRezoom() { editor->rezoomGuard--; }
        SurgeSynthEditor *editor{nullptr};
    };
    void parentHierarchyChanged() override;
    void resetWindowFromSkin();

    void paramsChangedCallback();
    void setEffectType(int i);

    void handleAsyncUpdate() override;

    void populateForStreaming(SurgeSynthesizer *s);
    void populateFromStreaming(SurgeSynthesizer *s);

    void beginParameterEdit(Parameter *p);
    void endParameterEdit(Parameter *p);

    void beginMacroEdit(long macroNum);
    void endMacroEdit(long macroNum);

    int forwardedKeypressCount{0};
    std::array<bool, 256> forwardedKeypresses;
    bool keyPressed(const juce::KeyPress &key, juce::Component *originatingComponent) override;
    bool keyStateChanged(bool isKeyDown, juce::Component *originatingComponent) override;

    void setVKBLayout(const std::string layout);

    // True whenever the VKB is shown and no text or code editor has the keys for itself.
    bool vkbShouldTakeKeys() const;
    void updateVKBFromKeyState();

    bool vkbMenuWasActive{false};
    // Sampled when a menu opens: whether the keys were ours to read at that moment.
    bool vkbMenuOwnedKeys{false};
    bool vkbWasTakingKeys{false};

    void reapplySurgeComponentColours();

    struct IdleTimer : juce::Timer
    {
        IdleTimer(SurgeSynthEditor *ed) : ed(ed) {}
        ~IdleTimer() = default;
        void timerCallback() override;
        SurgeSynthEditor *ed;
    };

    void idle();
    void takeInitialKeyboardFocus();

    std::unique_ptr<IdleTimer> idleTimer;
    bool initialKeyboardFocusTaken{false};
    bool drawExtendedControls{false};
    int midiKeyboardOctave{5};
    float midiKeyboardVelocity{127.f / 127.f}; // see issue #6409

    bool fireListenersOnEndEdit{true};

    std::unique_ptr<juce::Component> pitchwheel, modwheel, suspedal;
    std::unique_ptr<juce::MidiKeyboardComponent> keyboard;
    std::unique_ptr<juce::Label> tempoLabel, sustainLabel;
    std::unique_ptr<juce::TextEditor> tempoTypein;
    std::unique_ptr<juce::Component> topLevelContainer;

    void setPitchModSustainGUI(int pitch, int mod, int sus);

    /* Drag and drop */
    bool isInterestedInFileDrag(const juce::StringArray &files) override;
    void filesDropped(const juce::StringArray &files, int, int) override;

    juce::PopupMenu modifyHostMenu(juce::PopupMenu menu);

    juce::PopupMenu hostMenuFor(Parameter *p);
    juce::PopupMenu hostMenuForMacro(int macro);

    friend class SurgeGUIEditor;

    // clang-format off
    std::forward_list<std::pair<std::string, std::vector<int>>> vkbLayouts =
    {
        {"QWERTY",            {'a', 'w', 's', 'e', 'd', 'f', 't', 'g', 'y', 'h', 'u', 'j', 'k', 'o', 'l', 'p', 186, 219, 222, 221}},
        {"QWERTY (2 Octave)", {'z', 's', 'x', 'd', 'c', 'v', 'g', 'b', 'h', 'n', 'j', 'm', 'q', '2', 'w', '3', 'e', 'r', '5', 't', '6', 'y', '7', 'u', 'i', '9', 'o', '0', 'p', 219, 187, 221}},
        {"QWERTZ (German)",   {'a', 'w', 's', 'e', 'd', 'f', 't', 'g', 'z', 'h', 'u', 'j', 'k', 'o', 'l', 'p', 192, 186, 222, 187, 191}},
        {"QWERTZ (Slavic)",   {'a', 'w', 's', 'e', 'd', 'f', 't', 'g', 'z', 'h', 'u', 'j', 'k', 'o', 'l', 'p', 186, 219, 222, 221, 220}},
        {"AZERTY",            {'q', 'z', 's', 'e', 'd', 'f', 't', 'g', 'y', 'h', 'u', 'j', 'k', 'o', 'l', 'p', 'm'}},
        {"Dvorak",            {'a', ',', 'o', '.', 'e', 'u', 'y', 'i', 'f', 'd', 'g', 'h', 't', 'r', 'n', 'l', 's', 191, 189, 187}},
        {"Colemak",           {'a', 'w', 'r', 'f', 's', 't', 'g', 'd', 'j', 'h', 'l', 'n', 'e', 'y', 'i', 186, 'o', 219, 222, 221}},
        {"Workman",           {'a', 'd', 's', 'r', 'h', 't', 'b', 'g', 'j', 'y', 'f', 'n', 'e', 'p', 'o', 186, 'i', 219, 222, 221}},
    };
    // clang-format on

    std::string currentVKBLayout;

    std::shared_ptr<SurgeJUCELookAndFeel> surgeLF;
    SurgeJUCELookAndFeel *getSurgeLookAndFeel() { return surgeLF.get(); }

    // This reference is provided as a quick way for your editor to
    // access the processor object that created it.
    SurgeSynthProcessor &processor;

  private:
    std::unique_ptr<SurgeGUIEditor> sge;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SurgeSynthEditor)
};

struct SurgeSynthStartupErrorEditor : juce::AudioProcessorEditor
{
    SurgeSynthProcessor &ssp;
    SurgeSynthStartupErrorEditor(SurgeSynthProcessor &p) : juce::AudioProcessorEditor(p), ssp(p)
    {
        setSize(700, 700);
    }
    void paint(juce::Graphics &g) override
    {
        g.fillAll(juce::Colours::black);
        g.setColour(juce::Colour(255, 50, 50));

        g.setFont(40);
        auto lb = getLocalBounds().withHeight(50).translated(0, 100);
        g.drawText("Fatal Surge XT Startup Error", lb, juce::Justification::centred);

        g.setColour(juce::Colours::white);
        g.setFont(20);
        lb = lb.translated(0, 55).withHeight(120);
        g.drawFittedText(ssp.fatalErrorMessage, lb, juce::Justification::centred, 5);
        lb = lb.translated(0, 125);
        g.drawText(Surge::Build::FullVersionStr, lb, juce::Justification::centred);
        lb = lb.translated(0, 25);
        g.drawText(
            "Report issue on Surge Synth Team Discord or GitHub with a screenshot of this screen",
            lb, juce::Justification::centred);
    }
};

//==============================================================================

struct SurgeVirtualKeyboard : public juce::MidiKeyboardComponent
{
    SurgeVirtualKeyboard(SurgeSynthEditor *e, juce::MidiKeyboardState &state,
                         Orientation orientation)
        : editor(e), juce::MidiKeyboardComponent(state, orientation), keyboardState(state),
          onVelocityChanged([](float) {})
    {
    }

    ~SurgeVirtualKeyboard();

    // MidiKeyboardComponent only releases held keys from focusLost, which never fires for us
    // since we take no keyboard focus, so we have to ask for the reset ourselves.
    void releaseAllHeldKeys() { SST_JUCE_VKB_RELEASE_HELD_KEYS(); }

    std::function<void(float)> onVelocityChanged;

    // When true, clicking on the keyboard sets the overall velocity of the vkb
    // When false (default), vkb velocity is not linked to click position
    bool useClickPositionForOverallVelocity{false};

    void toggleClickVelocityMode()
    {
        useClickPositionForOverallVelocity = !useClickPositionForOverallVelocity;
    }

    void clearAllLatches()
    {
        for (auto note : latchedNotes)
        {
            keyboardState.noteOff(getMidiChannel(), note, 0.0f);
        }

        latchedNotes.clear();
    }

    bool mouseDownOnKey(int midiNoteNumber, const juce::MouseEvent &e) override
    {
        if (useClickPositionForOverallVelocity)
        {
            float v = std::clamp(getNoteAndVelocityAtPosition(e.position).velocity, 0.0f, 1.0f);
            setVelocity(v, false);
            onVelocityChanged(v);
        }

        // right-click will latch keys!
        if (e.mods.isPopupMenu())
        {
            if (latchedNotes.count(midiNoteNumber))
            {
                latchedNotes.erase(midiNoteNumber);
                keyboardState.noteOff(getMidiChannel(), midiNoteNumber, 0.0f);
            }
            else
            {
                latchedNotes.insert(midiNoteNumber);
                keyboardState.noteOn(getMidiChannel(), midiNoteNumber, getCurrentVelocity());
            }

            return false;
        }

        if (latchedNotes.count(midiNoteNumber))
        {
            latchedNotes.erase(midiNoteNumber);
            keyboardState.noteOff(getMidiChannel(), midiNoteNumber, 0.0f);

            return false;
        }

        return juce::MidiKeyboardComponent::mouseDownOnKey(midiNoteNumber, e);
    }

    bool mouseDraggedToKey(int midiNoteNumber, const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu())
        {
            return false;
        }

        return juce::MidiKeyboardComponent::mouseDraggedToKey(midiNoteNumber, e);
    }

  private:
    juce::MidiKeyboardState &keyboardState;
    std::set<int> latchedNotes;
    SurgeSynthEditor *editor{nullptr};

    float getCurrentVelocity() const;
};

#endif // SURGE_SRC_SURGE_XT_SURGESYNTHEDITOR_H
