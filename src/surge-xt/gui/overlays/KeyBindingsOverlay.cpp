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

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "KeyBindingsOverlay.h"
#include <SurgeJUCELookAndFeel.h>
#include "widgets/MenuCustomComponents.h"
#include "RuntimeFont.h"
#include "UserDefaults.h"
#include "SurgeSynthEditor.h" // so that we can see juceEditor from SGE, apparently...

#define UNDO_MODEL_IN_DTOR 0
#define USE_JUCE_TEXTBUTTON 0

namespace Surge
{
namespace Overlays
{

/*
 * The binding text shown in each row. It draws exactly like a juce::Label, but it is a Tab stop
 * so screen reader users can hear the binding, and its accessible name says which action it
 * belongs to and why it might be blank.
 */
struct KeyBindingLabel : public juce::Label
{
    KeyBindingLabel() : juce::Label("Key Binding", "")
    {
        setAccessible(true);
        setWantsKeyboardFocus(true);
    }

    void setAccessibleName(const std::string &newName)
    {
        if (getTitle() == juce::String(newName))
        {
            return;
        }

        setTitle(newName);

        if (auto *handler = getAccessibilityHandler())
        {
            handler->notifyAccessibilityEvent(juce::AccessibilityEvent::titleChanged);
        }
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        // A plain handler reads the title we set rather than the visible (possibly blank) text
        return std::make_unique<juce::AccessibilityHandler>(*this,
                                                            juce::AccessibilityRole::staticText);
    }
};

struct KeyBindingsListRow : public juce::Component
{
    SurgeGUIEditor *editor{nullptr};
    Surge::GUI::KeyboardActions action;
    KeyBindingsOverlay *overlay;

    KeyBindingsListRow(Surge::GUI::KeyboardActions a, KeyBindingsOverlay *o, SurgeGUIEditor *ed)
        : action(a), overlay(o), editor(ed)
    {
        auto storage = editor->getStorage();

        active = std::make_unique<juce::ToggleButton>();
        active->setButtonText("");
        active->onStateChange = [this]() {
            editor->keyMapManager->bindings[action].active = active->getToggleState();
            resetValues();
        };
        active->setAccessible(true);
        active->setToggleState(editor->keyMapManager->bindings[action].active,
                               juce::dontSendNotification);
        active->setTitle(std::string("Toggle ") + Surge::GUI::keyboardActionDescription(action));
        active->setDescription(std::string("Toggle ") +
                               Surge::GUI::keyboardActionDescription(action));
        active->setColour(juce::ToggleButton::tickDisabledColourId,
                          editor->currentSkin->getColor(Colors::Dialog::Checkbox::Border));
        active->setColour(juce::ToggleButton::tickColourId,
                          editor->currentSkin->getColor(Colors::Dialog::Checkbox::Tick));

        addAndMakeVisible(*active);

        name = std::make_unique<juce::Label>("name", Surge::GUI::keyboardActionDescription(action));
        name->setColour(juce::Label::textColourId,
                        editor->currentSkin->getColor(Colors::MSEGEditor::Text));
        name->setFont(editor->currentSkin->fontManager->getLatoAtSize(9));
        name->setAccessible(true);
        addAndMakeVisible(*name);

        keyDesc = std::make_unique<KeyBindingLabel>();
        keyDesc->setFont(juce::Font(SST_JUCE_FONT_OPTIONS(10)));
        addAndMakeVisible(*keyDesc);

        reset = std::make_unique<Surge::Widgets::SelfDrawButton>("Reset");
        reset->setSkin(editor->currentSkin);
        reset->setStorage(storage);
        reset->setAccessible(true);
        reset->onClick = [this]() { resetToDefault(); };
        reset->setTitle(std::string("Reset ") + Surge::GUI::keyboardActionDescription(action));
        reset->setDescription(std::string("Reset ") +
                              Surge::GUI::keyboardActionDescription(action));

        addAndMakeVisible(*reset);

        learn = std::make_unique<Surge::Widgets::SelfDrawToggleButton>("Learn");
        learn->setSkin(editor->currentSkin);
        learn->setStorage(storage);
        learn->setAccessible(true);
        learn->setTitle(std::string("Learn ") + Surge::GUI::keyboardActionDescription(action));
        learn->setDescription(std::string("Learn ") +
                              Surge::GUI::keyboardActionDescription(action));

        learn->onToggle = [this]() {
            if (learn->getValue() > 0.5)
            {
                overlay->isLearning = true;
                overlay->learnAction = action;

                editor->enqueueAccessibleAnnouncement(
                    "Listening for new binding for " +
                    Surge::GUI::keyboardActionDescription(action));
            }
            else
            {
                if ((int)overlay->learnAction == (int)action)
                {
                    overlay->isLearning = false;
                    overlay->learnAction = -1;
                }
            }

            overlay->refreshRows();
        };

        addAndMakeVisible(*learn);

        // Tab order within the row, left to right. Without this JUCE sorts by Y first, and the
        // checkbox sits a few pixels lower than the other controls
        active->setExplicitFocusOrder(1);
        keyDesc->setExplicitFocusOrder(2);
        learn->setExplicitFocusOrder(3);
        reset->setExplicitFocusOrder(4);

        setAccessible(true);
        setTitle(Surge::GUI::keyboardActionDescription(action));
        setFocusContainerType(juce::Component::FocusContainerType::focusContainer);

        resetValues();
    }

    void paint(juce::Graphics &g) override
    {
        if ((int)action % 2 == 1)
        {
            g.fillAll(editor->currentSkin->getColor(Colors::FormulaEditor::Debugger::LightRow));
        }
        else
        {
            g.fillAll(editor->currentSkin->getColor(Colors::FormulaEditor::Debugger::Row));
        }
    }

    void resetValues()
    {
        name->setText(Surge::GUI::keyboardActionDescription(action), juce::dontSendNotification);

        auto act = editor->keyMapManager->bindings[action].active;
        active->setToggleState(act, juce::dontSendNotification);

        auto txtColor = editor->currentSkin->getColor(Colors::MSEGEditor::Text);

        if (act)
        {
            name->setColour(juce::Label::textColourId, txtColor);
            keyDesc->setColour(juce::Label::textColourId, txtColor);
        }
        else
        {
            keyDesc->setColour(juce::Label::textColourId, txtColor.withMultipliedAlpha(0.5));
            name->setColour(juce::Label::textColourId, txtColor.withMultipliedAlpha(0.5));
        }

        const auto &binding = editor->keyMapManager->bindings[action];
        const auto &dbinding = editor->keyMapManager->defaultBindings[action];

        reset->setDeactivated(binding == dbinding);

        auto desc = editor->getShortcutDescription(action);

        keyDesc->setText(desc, juce::dontSendNotification);
        keyDesc->setAccessibleName(Surge::GUI::keyboardActionDescription(action) +
                                   " shortcut: " + spokenBinding());

        bool isThisRowLearning = (overlay->isLearning && (int)overlay->learnAction == (int)action);

        learn->setToggleState(isThisRowLearning);
        learn->setValue(isThisRowLearning);

        repaint();
    }

    // The binding as a screen reader should hear it. Unlike the visible text, it is never blank
    std::string spokenBinding()
    {
        auto key = editor->getShortcutKeyDescription(action);

        if (key.empty())
        {
            return "none";
        }

        if (!editor->keyMapManager->bindings[action].active)
        {
            return key + ", disabled";
        }

        if (!editor->getUseKeyboardShortcuts())
        {
            return key + ", keyboard shortcuts are turned off";
        }

        return key;
    }

    void resetToDefault()
    {
        const auto &dbinding = editor->keyMapManager->defaultBindings[action];
        editor->keyMapManager->bindings[action] = dbinding;
        resetValues();

        editor->enqueueAccessibleAnnouncement(Surge::GUI::keyboardActionDescription(action) +
                                              " reset to default");
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(2);
        const auto h = r.getHeight() * 0.7;
        auto a1 = r.withSizeKeepingCentre(h + 2, h).withX(r.getX() + 4);
        auto at = r.withTrimmedLeft(r.getHeight());
        auto a2 = at.withTrimmedRight(120);
        auto a3 = at.withTrimmedLeft(at.getWidth() - 120);

        active->setBounds(a1);
        name->setBounds(a2.withWidth(220));
        keyDesc->setBounds(a2.withTrimmedLeft(220));
        learn->setBounds(a3.withWidth(60).reduced(1));
        reset->setBounds(a3.withTrimmedLeft(60).reduced(1));
    }

    std::unique_ptr<juce::ToggleButton> active;
    std::unique_ptr<juce::Label> name;
    std::unique_ptr<KeyBindingLabel> keyDesc;

    std::unique_ptr<Surge::Widgets::SelfDrawButton> reset;
    std::unique_ptr<Surge::Widgets::SelfDrawToggleButton> learn;
};

struct KeyBindingsViewport : public juce::Viewport
{
    KeyBindingsOverlay *overlay;

    explicit KeyBindingsViewport(KeyBindingsOverlay *o) : overlay(o)
    {
        // Like juce::ListBox, the viewport itself is not a tab stop; its rows are
        setWantsKeyboardFocus(false);
    }

    bool keyPressed(const juce::KeyPress &key) override
    {
        // These keys are used for actions elsewhere, so swallow them before they can be
        // learned as a binding, just like juce::ListBox did
        if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey ||
            key == juce::KeyPress::pageUpKey || key == juce::KeyPress::pageDownKey ||
            key == juce::KeyPress::homeKey || key == juce::KeyPress::endKey)
        {
            juce::Viewport::keyPressed(key);
            return true;
        }

        return juce::Viewport::keyPressed(key);
    }
};

struct KeyBindingsContent : public juce::Component
{
    KeyBindingsOverlay *overlay;

    explicit KeyBindingsContent(KeyBindingsOverlay *o) : overlay(o)
    {
        setAccessible(true);
        setTitle("Keyboard Shortcuts");
        setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
    }

    void resized() override
    {
        auto y = 0;

        for (auto &row : overlay->rows)
        {
            row->setBounds(0, y, getWidth(), KeyBindingsOverlay::rowHeight);
            y += KeyBindingsOverlay::rowHeight;
        }
    }
};

KeyBindingsOverlay::KeyBindingsOverlay(SurgeStorage *st, SurgeGUIEditor *ed)
    : storage(st), editor(ed)
{
    enum Tags
    {
        tag_vkb_layout
    };

    auto storage = editor->getStorage();

    setAccessible(true);
    setTitle("Keyboard Shortcut Editor");
    setDescription("Keyboard Shortcut Editor");
    setFocusContainerType(juce::Component::FocusContainerType::focusContainer);

    okS = std::make_unique<Surge::Widgets::SelfDrawButton>("OK");

    okS->onClick = [this]() {
        editor->keyMapManager->streamToXML();
        editor->setupKeymapManager();
        editor->closeOverlay(SurgeGUIEditor::KEYBINDINGS_EDITOR);
    };

    okS->setStorage(storage);
    okS->setAccessible(true);
    okS->setTitle("OK");
    addAndMakeVisible(*okS);

    cancelS = std::make_unique<Surge::Widgets::SelfDrawButton>("Cancel");

    cancelS->onClick = [this]() {
        // We need to restore to prior state here
        editor->setupKeymapManager();
        editor->closeOverlay(SurgeGUIEditor::KEYBINDINGS_EDITOR);
    };

    cancelS->setStorage(storage);
    cancelS->setAccessible(true);
    cancelS->setTitle("Cancel");
    addAndMakeVisible(*cancelS);

    resetAll = std::make_unique<Surge::Widgets::SelfDrawButton>("Reset All");

    resetAll->onClick = [this]() { this->resetAllToDefault(); };

    resetAll->setSkin(editor->currentSkin);
    resetAll->setStorage(storage);
    resetAll->setAccessible(true);
    resetAll->setTitle("Reset all shortcuts to default");
    addAndMakeVisible(*resetAll);

    std::string curVKBLayout = Surge::Storage::getUserDefaultValue(
        storage, Surge::Storage::VirtualKeyboardLayout, "QWERTY");

    vkbLayout = std::make_unique<Surge::Widgets::SelfDrawButton>("VKB Layout: " + curVKBLayout);

    vkbLayout->onClick = [this]() { this->createVKBLayoutMenu(); };

    vkbLayout->setSkin(editor->currentSkin);
    vkbLayout->setStorage(storage);
    vkbLayout->setAccessible(true);
    vkbLayout->setTitle("Select virtual keyboard layout");
    addAndMakeVisible(*vkbLayout);

    bindingContent = std::make_unique<KeyBindingsContent>(this);

    for (int i = 0; i < SurgeGUIEditor::keymap_t::numFuncs; ++i)
    {
        rows.push_back(
            std::make_unique<KeyBindingsListRow>((Surge::GUI::KeyboardActions)i, this, editor));
        bindingContent->addAndMakeVisible(*rows.back());
    }

    bindingViewport = std::make_unique<KeyBindingsViewport>(this);
    bindingViewport->setViewedComponent(bindingContent.get(), false);
    bindingViewport->setScrollBarsShown(true, false);
    bindingViewport->setSingleStepSizes(20, rowHeight);
    addAndMakeVisible(*bindingViewport);

    juce::Desktop::getInstance().addFocusChangeListener(this);
}

KeyBindingsOverlay::~KeyBindingsOverlay()
{
    juce::Desktop::getInstance().removeFocusChangeListener(this);

    // order matters here: the viewport refers to the content, which holds the rows
    bindingViewport.reset(nullptr);
    rows.clear();
    bindingContent.reset(nullptr);
}

void KeyBindingsOverlay::refreshRows()
{
    for (auto &row : rows)
    {
        row->resetValues();
    }
}

void KeyBindingsOverlay::globalFocusChanged(juce::Component *focusedComponent)
{
    if (!focusedComponent || !bindingContent->isParentOf(focusedComponent))
    {
        return;
    }

    // Find the row holding the focused control, then scroll just enough to show all of it
    auto *rowComp = focusedComponent;

    while (rowComp->getParentComponent() != bindingContent.get())
    {
        rowComp = rowComp->getParentComponent();
    }

    const auto top = rowComp->getY();
    const auto bottom = rowComp->getBottom();
    const auto viewTop = bindingViewport->getViewPositionY();
    const auto viewHeight = bindingViewport->getMaximumVisibleHeight();

    if (top < viewTop)
    {
        bindingViewport->setViewPosition(0, top);
    }
    else if (bottom > viewTop + viewHeight)
    {
        bindingViewport->setViewPosition(0, bottom - viewHeight);
    }
}

void KeyBindingsOverlay::resetAllToDefault()
{
    for (auto const &[k, b] : editor->keyMapManager->bindings)
    {
        editor->keyMapManager->bindings[k] = editor->keyMapManager->defaultBindings[k];
    }

    refreshRows();
}

void KeyBindingsOverlay::createVKBLayoutMenu()
{
    auto menu = juce::PopupMenu();
    auto storage = editor->getStorage();
    auto msurl = storage ? editor->helpURLForSpecial(storage, "workflow") : std::string();
    auto hurl = SurgeGUIEditor::fullyResolvedHelpURL(msurl);

    auto tcomp =
        std::make_unique<Surge::Widgets::MenuTitleHelpComponent>("Virtual Keyboard Layout", hurl);

    tcomp->setSkin(skin, associatedBitmapStore);
    tcomp->setCentered(false);

    auto hment = tcomp->getTitle();
    menu.addCustomItem(-1, std::move(tcomp), nullptr, hment);

    menu.addSeparator();

    std::string curVKBLayout = Surge::Storage::getUserDefaultValue(
        storage, Surge::Storage::VirtualKeyboardLayout, "QWERTY");

    for (auto item : editor->juceEditor->vkbLayouts)
    {
        menu.addItem(item.first, true, (curVKBLayout == item.first),
                     [this, item]() { changeVKBLayout(item.first); });
    }

    menu.showMenuAsync(editor->popupMenuOptions());
}

void KeyBindingsOverlay::changeVKBLayout(const std::string layout)
{
    const auto vkbl = editor->juceEditor->vkbLayouts;
    auto searchTerm = [&layout](const auto &x) { return x.first == layout; };
    auto search = std::find_if(vkbl.begin(), vkbl.end(), searchTerm);
    std::vector<Surge::GUI::KeyboardActions> conflicts;

    conflicts.clear();

    if (search != vkbl.end())
    {
        for (auto key : search->second)
        {
            // VKB layouts store keycodes as lowercase, but SST keybindings store them as uppercase
            // because of juce::KeyPress::getTextDescription()
            // see keyCodeToString() template instantiation in SurgeGUIEditor.h
            const auto kp = juce::KeyPress(juce::CharacterFunctions::toUpperCase(key),
                                           juce::ModifierKeys::noModifiers, 0);

            for (auto const &[k, b] : editor->keyMapManager->bindings)
            {
                if (b.matches(kp))
                {
                    conflicts.emplace_back(k);
                }
            }
        }
    }

    if (!conflicts.empty())
    {
        std::string keyNames;

        for (auto &b : conflicts)
        {
            keyNames += Surge::GUI::keyboardActionDescription(b) + " (" +
                        editor->getShortcutDescription(b) + ")\n";
        }

        storage->reportError(fmt::format("Selected virtual keyboard layout has conflicts with the "
                                         "following keyboard shortcuts:\n\n{}\nPlease modify these "
                                         "in order to be able to use this virtual keyboard layout!",
                                         keyNames),
                             "Virtual Keyboard Layout Conflict");
    }
    else
    {
        Surge::Storage::updateUserDefaultValue(editor->getStorage(),
                                               Surge::Storage::VirtualKeyboardLayout, layout);
        editor->juceEditor->setVKBLayout(layout);

        vkbLayout->setLabels({"VKB Layout: " + layout});
        vkbLayout->repaint();
    }
}

void KeyBindingsOverlay::paint(juce::Graphics &g)
{
    if (!skin)
    {
        return;
    }

    g.fillAll(skin->getColor(Colors::MSEGEditor::Background));

    auto r = getLocalBounds().withTrimmedTop(getHeight() - okCancelAreaHeight);
    g.setColour(skin->getColor(Colors::MSEGEditor::Panel));
    g.fillRect(r);
}

void KeyBindingsOverlay::resized()
{
    auto l = getLocalBounds().withTrimmedBottom(okCancelAreaHeight).reduced(margin);
    auto r = getLocalBounds().withTrimmedTop(getHeight() - okCancelAreaHeight);
    auto dialogCenter = getLocalBounds().getWidth() / 2;
    auto okRect = r.withTrimmedLeft(dialogCenter - btnWidth - margin)
                      .withWidth(btnWidth)
                      .withHeight(btnHeight);
    auto canRect =
        r.withTrimmedLeft(dialogCenter + margin).withWidth(btnWidth).withHeight(btnHeight);

    okRect.setCentre(okRect.getCentreX(), r.getY() + okCancelAreaHeight / 2);
    canRect.setCentre(canRect.getCentreX(), r.getY() + okCancelAreaHeight / 2);

    okS->setBounds(okRect);
    cancelS->setBounds(canRect);
    resetAll->setBounds(canRect.translated(175, 0).withWidth(58));
    vkbLayout->setBounds(okRect.translated(-183, 0).withWidth(138));

    // Size the content to the full list, then narrow it to leave room for the scroll bar
    bindingViewport->setBounds(l);
    bindingContent->setSize(l.getWidth(), (int)rows.size() * rowHeight);
    bindingContent->setSize(bindingViewport->getMaximumVisibleWidth(), bindingContent->getHeight());
}

void KeyBindingsOverlay::onSkinChanged()
{
    okS->setSkin(skin, associatedBitmapStore);
    cancelS->setSkin(skin, associatedBitmapStore);
    resetAll->setSkin(skin, associatedBitmapStore);
    vkbLayout->setSkin(skin, associatedBitmapStore);

    repaint();
}

bool KeyBindingsOverlay::keyPressed(const juce::KeyPress &key)
{
    using namespace Surge::GUI;

    if (isLearning)
    {
        // this is a copy in case we conflict with an existing keybinding
        auto newBinding = editor->keyMapManager->bindings[(KeyboardActions)learnAction];

        newBinding.type = SurgeGUIEditor::keymap_t::Binding::KEYCODE;
        newBinding.keyCode = key.getKeyCode();
        newBinding.modifier = 0;
#if SST_COMMAND_CTRL_SAME_KEY
        if (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown())
            newBinding.modifier |= SurgeGUIEditor::keymap_t::Modifiers::COMMAND;
#else
        if (key.getModifiers().isCommandDown())
            newBinding.modifier |= SurgeGUIEditor::keymap_t::Modifiers::COMMAND;
        if (key.getModifiers().isCtrlDown())
            newBinding.modifier |= SurgeGUIEditor::keymap_t::Modifiers::CONTROL;
#endif
        if (key.getModifiers().isShiftDown())
            newBinding.modifier |= SurgeGUIEditor::keymap_t::Modifiers::SHIFT;
        if (key.getModifiers().isAltDown())
            newBinding.modifier |= SurgeGUIEditor::keymap_t::Modifiers::ALT;

        KeyboardActions conflictedAction{KeyboardActions::n_kbdActions};

        for (auto const &[k, b] : editor->keyMapManager->bindings)
        {
            if (b == newBinding)
            {
                conflictedAction = k;
            }
        }

        // we've found a conflict
        if (conflictedAction < KeyboardActions::n_kbdActions)
        {
            // which row are we learning
            auto *rowComp = (learnAction >= 0 && learnAction < (int)rows.size())
                                ? rows[learnAction].get()
                                : nullptr;

            // which learn button we want to keep focus on
            focusedLearnComponent = rowComp ? rowComp->learn.get() : nullptr;

            std::string keyNames = Surge::GUI::keyboardActionDescription(conflictedAction) + " (" +
                                   editor->getShortcutDescription(conflictedAction) + ")\n";

            storage->reportError(
                fmt::format("The keyboard shortcut you have just entered is already assigned "
                            "to:\n\n{}\nDismiss this dialog and try again!",
                            keyNames),
                "Keyboard Shortcut Conflict");

            isLearning = true;

            editor->componentToFocusAfterAlertDismissal = focusedLearnComponent;

            return true;
        }
        else
        {
            auto &oldBinding = editor->keyMapManager->bindings[(KeyboardActions)learnAction];

            oldBinding = newBinding;

            editor->enqueueAccessibleAnnouncement(
                Surge::GUI::keyboardActionDescription((KeyboardActions)learnAction) + " bound to " +
                rows[learnAction]->spokenBinding());

            isLearning = false;
            learnAction = -1;

            focusedLearnComponent = nullptr;

            refreshRows();

            return true;
        }
    }

    return Component::keyPressed(key);
}

} // namespace Overlays
} // namespace Surge