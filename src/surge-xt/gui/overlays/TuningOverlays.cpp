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

#include <juce_gui_extra/juce_gui_extra.h>

#include "TuningOverlays.h"
#include "RuntimeFont.h"
#include "ScaleRotation.h"
#include "StringOps.h"
#include "SurgeStorage.h"
#include "UserDefaults.h"
#include "SurgeGUIUtils.h"
#include "SurgeGUIEditor.h"
#include "SurgeSynthEditor.h" // bit gross but so I can do DnD
#include "widgets/MenuCustomComponents.h"
#include "widgets/MultiSwitch.h"
#include "fmt/core.h"
#include <chrono>
#include "UnitConversions.h"

namespace Surge
{
namespace Overlays
{

static void escapeToOverlayWrapper(juce::Component *from)
{
    if (auto *olw = from->findParentComponentOfClass<OverlayWrapper>())
    {
        from->giveAwayKeyboardFocus();
        Surge::GUI::grabKeyboardFocusIfAllowed(olw);
    }
}

// A Viewport does not follow the keyboard, so a tab stop below the fold has to ask.
static void scrollIntoView(juce::Component *from)
{
    auto *vp = from->findParentComponentOfClass<juce::Viewport>();

    if (!vp || !vp->getViewedComponent())
    {
        return;
    }

    auto area = vp->getViewedComponent()->getLocalArea(from, from->getLocalBounds());
    auto view = vp->getViewArea();

    if (area.getY() < view.getY())
    {
        vp->setViewPosition(view.getX(), area.getY());
    }
    else if (area.getBottom() > view.getBottom())
    {
        vp->setViewPosition(view.getX(), area.getBottom() - view.getHeight());
    }
}

struct TuningTextEditor : juce::TextEditor
{
    TuningTextEditor(const std::string &lab, const std::string &un = "") : label(lab), unit(un)
    {
        setTitle(lab);
        Surge::Widgets::fixupJuceTextEditorAccessibility(*this);
    }

    // A tone can hold a ratio rather than cents, so the unit moves with the text.
    void setAccessibleUnit(const std::string &u) { unit = u; }

    void refreshAccessibleName(bool notify)
    {
#if MAC
        juce::ignoreUnused(notify);
#else
        auto val = getText().toStdString();

        setTitle(unit.empty() ? label + ": " + val : label + ": " + val + " " + unit);

        // setTitle() does not announce on its own, and we change it under the reader.
        if (notify)
        {
            if (auto *h = getAccessibilityHandler())
            {
                h->notifyAccessibilityEvent(juce::AccessibilityEvent::titleChanged);
            }
        }
#endif
    }

    // focusGained runs before the handler grabs focus, so the reader sees the refreshed name.
    void focusGained(juce::Component::FocusChangeType cause) override
    {
        refreshAccessibleName(false);
        scrollIntoView(this);
        juce::TextEditor::focusGained(cause);

        // Undo the select all on focus, which would otherwise highlight display only text
        if (isReadOnly())
        {
            setHighlightedRegion({});
        }
    }

    /*
     * JUCE's read-only still lets text be selected, copied and offered in a context menu.
     * Display only text is just there to be read, and a reader gets it through focus anyway.
     */
    void setDisplayOnly(bool b)
    {
        setReadOnly(b);
        setMouseCursor(b ? juce::MouseCursor::NormalCursor : juce::MouseCursor::IBeamCursor);

        if (b)
        {
            setHighlightedRegion({});
        }
    }

    bool keyPressed(const juce::KeyPress &key) override
    {
        if (!isReadOnly())
        {
            return juce::TextEditor::keyPressed(key);
        }

        // Read-only JUCE editors pass escape on, so leave the field the way an editable one does
        if (key.isKeyCode(juce::KeyPress::escapeKey) && onEscapeKey)
        {
            onEscapeKey();
            return true;
        }

        return false;
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::TextEditor::mouseDown(e);
        }
    }

    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::TextEditor::mouseDrag(e);
        }
    }

    void mouseUp(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::TextEditor::mouseUp(e);
        }
    }

    void mouseDoubleClick(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::TextEditor::mouseDoubleClick(e);
        }
    }

    std::string label, unit;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TuningTextEditor);
};

struct TuningControlGroup : juce::Component
{
    TuningControlGroup(const juce::String &title) : juce::Component(title)
    {
        setAccessible(true);
        setTitle(title);
        setDescription(title);
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
    }

    // One tab stop per switch, on its selected cell.
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<Surge::Widgets::SelectionCollapsingKeyboardFocusTraverser>();
    }

    std::function<void()> onGenerate{nullptr};

    bool keyPressed(const juce::KeyPress &key) override
    {
        if (onGenerate && key.getModifiers().isCommandDown() &&
            key.getKeyCode() == juce::KeyPress::returnKey)
        {
            onGenerate();
            return true;
        }

        return juce::Component::keyPressed(key);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TuningControlGroup);
};

struct TuningCodeEditor : juce::CodeEditorComponent
{
    TuningCodeEditor(juce::CodeDocument &d, juce::CodeTokeniser *t) : CodeEditorComponent(d, t) {}
    void handleEscapeKey() override { escapeToOverlayWrapper(this); }

    std::function<void()> onApply{nullptr};

    // As with TuningTextEditor, display only text can be scrolled through but not selected
    void setDisplayOnly(bool b)
    {
        setReadOnly(b);
        setMouseCursor(b ? juce::MouseCursor::NormalCursor : juce::MouseCursor::IBeamCursor);

        if (b)
        {
            deselectAll();
        }
    }

    bool keyPressed(const juce::KeyPress &key) override
    {
        if (Surge::Widgets::handleControlGroupFocusKey(this, key))
        {
            return true;
        }

        if (isReadOnly())
        {
            // Read-only JUCE editors pass escape on, so leave the way an editable one does
            if (key.isKeyCode(juce::KeyPress::escapeKey))
            {
                handleEscapeKey();
                return true;
            }

            // Plain keys only scroll, but shift extends a selection and command selects or copies
            auto mods = key.getModifiers();

            if (mods.isShiftDown() || mods.isCommandDown())
            {
                return false;
            }

            return juce::CodeEditorComponent::keyPressed(key);
        }

        if (onApply && key.getModifiers().isCommandDown() &&
            key.getKeyCode() == juce::KeyPress::returnKey)
        {
            onApply();
            return true;
        }

        return juce::CodeEditorComponent::keyPressed(key);
    }

    // A right click opens the context menu from mouseDown, so this covers that too
    void mouseDown(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::CodeEditorComponent::mouseDown(e);
        }
    }

    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::CodeEditorComponent::mouseDrag(e);
        }
    }

    void mouseUp(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::CodeEditorComponent::mouseUp(e);
        }
    }

    void mouseDoubleClick(const juce::MouseEvent &e) override
    {
        if (!isReadOnly())
        {
            juce::CodeEditorComponent::mouseDoubleClick(e);
        }
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TuningCodeEditor);
};

class TuningTableListBoxModel : public juce::TableListBoxModel,
                                public Surge::GUI::SkinConsumingComponent
{
  public:
    TuningOverlay *parent;
    TuningTableListBoxModel(TuningOverlay *p) : parent(p) {}
    ~TuningTableListBoxModel() { table = nullptr; }

    SurgeStorage *storage{nullptr};
    void setStorage(SurgeStorage *s)
    {
        storage = s;
        if (table)
            table->repaint();
    }

    void setTableListBox(juce::TableListBox *t) { table = t; }

    void setupDefaultHeaders(juce::TableListBox *table)
    {
        table->setHeaderHeight(12);
        table->setRowHeight(12);
        table->getHeader().addColumn("Note", 1, 30, 30, 30,
                                     juce::TableHeaderComponent::ColumnPropertyFlags::visible);
        table->getHeader().addColumn("Frequency (Hz)", 2, 50, 50, 50,
                                     juce::TableHeaderComponent::ColumnPropertyFlags::visible);
        table->getHeader().setPopupMenuActive(false);
    }

    virtual int getNumRows() override { return 128; }
    virtual void paintRowBackground(juce::Graphics &g, int rowNumber, int width, int height,
                                    bool rowIsSelected) override
    {
        if (!table)
            return;

        g.fillAll(skin->getColor(Colors::TuningOverlay::FrequencyKeyboard::Separator));
    }

    int mcoff{1};

    void setMiddleCOff(int m)
    {
        mcoff = m;

        if (table)
        {
            table->repaint();
        }
    }

    double frequencyForRow(int rowNumber) const { return tuning.frequencyForMidiNote(rowNumber); }

    struct TuningRowComp : juce::Component
    {
        TuningTableListBoxModel &parent;
        TuningRowComp(TuningTableListBoxModel &m) : parent(m) {}

        int rowNumber{0}, columnID{0};

        void paint(juce::Graphics &g) override
        {
            namespace clr = Colors::TuningOverlay::FrequencyKeyboard;
            auto skin = parent.skin;
            auto width = getWidth();
            auto height = getHeight();

            int noteInScale = rowNumber % 12;
            bool whitekey = true;
            bool noblack = false;

            if ((noteInScale == 1 || noteInScale == 3 || noteInScale == 6 || noteInScale == 8 ||
                 noteInScale == 10))
            {
                whitekey = false;
            }

            if (noteInScale == 4 || noteInScale == 11)
            {
                noblack = true;
            }

            // black key
            auto kbdColour = skin->getColor(clr::BlackKey);

            if (whitekey)
            {
                kbdColour = skin->getColor(clr::WhiteKey);
            }

            bool no = false;
            auto pressedColour = skin->getColor(clr::PressedKey);

            if (parent.notesOn[rowNumber])
            {
                no = true;
                kbdColour = pressedColour;
            }

            g.fillAll(kbdColour);

            if (!whitekey && columnID != 1)
            {
                g.setColour(skin->getColor(clr::Separator));
                // draw an inset top and bottom
                g.fillRect(0, 0, width - 1, 1);
                g.fillRect(0, height - 1, width - 1, 1);
            }

            int txtOff = 0;

            if (columnID == 1)
            {
                // black key
                if (!whitekey)
                {
                    txtOff = 10;
                    // "black key"
                    auto kbdColour = skin->getColor(clr::BlackKey);
                    auto kbc = skin->getColor(clr::WhiteKey);

                    g.setColour(kbc);
                    g.fillRect(-1, 0, txtOff, height + 2);

                    // OK so now check neighbors
                    if (rowNumber > 0 && parent.notesOn[rowNumber - 1])
                    {
                        g.setColour(pressedColour);
                        g.fillRect(0, 0, txtOff, height / 2);
                    }

                    if (rowNumber < 127 && parent.notesOn[rowNumber + 1])
                    {
                        g.setColour(pressedColour);
                        g.fillRect(0, height / 2, txtOff, height / 2 + 1);
                    }

                    g.setColour(skin->getColor(clr::BlackKey));
                    g.fillRect(0, height / 2, txtOff, 1);

                    if (no)
                    {
                        g.fillRect(txtOff, 0, width - 1 - txtOff, 1);
                        g.fillRect(txtOff, height - 1, width - 1 - txtOff, 1);
                        g.fillRect(txtOff, 0, 1, height - 1);
                    }
                }
            }

            auto fr = parent.frequencyForRow(rowNumber);

            std::string notenum, notename, display;

            g.setColour(skin->getColor(clr::Separator));
            g.fillRect(width - 1, 0, 1, height);

            if (noblack)
            {
                g.fillRect(0, height - 1, width, 1);
            }

            g.setColour(skin->getColor(clr::Text));

            if (no)
            {
                g.setColour(skin->getColor(clr::PressedKeyText));
            }

            int margin = 5;
            auto just_l = juce::Justification::centredLeft;
            auto just_r = juce::Justification::centredRight;

            switch (columnID)
            {
            case 1:
            {
                notenum = std::to_string(rowNumber);
                notename = noteInScale % 12 == 0
                               ? fmt::format("C{:d}", rowNumber / 12 - parent.mcoff)
                               : "";

                g.setFont(skin->fontManager->getLatoAtSize(7, juce::Font::bold));
                g.drawText(notename, 2 + txtOff, 0, width - margin, height, just_l, false);
                g.setFont(skin->fontManager->getLatoAtSize(7));
                g.drawText(notenum, 2 + txtOff, 0, width - txtOff - margin, height,
                           juce::Justification::centredRight, false);

                break;
            }
            case 2:
            {
                display = fmt::format("{:.2f}", fr);
                g.setFont(skin->fontManager->getLatoAtSize(8));
                g.drawText(display, 2 + txtOff, 0, width - margin, height, just_r, false);
                break;
            }
            }
        }

        void mouseDown(const juce::MouseEvent &event) override
        {
            parent.parent->editor->playNote(rowNumber, 90);
        }

        void mouseUp(const juce::MouseEvent &event) override
        {
            parent.parent->editor->releaseNote(rowNumber, 90);
        }
    };

    juce::Component *refreshComponentForCell(int rowNumber, int columnId, bool isRowSelected,
                                             juce::Component *existingComponentToUpdate) override
    {
        if (existingComponentToUpdate == nullptr)
            existingComponentToUpdate = new TuningRowComp(*this);

        auto trc = static_cast<TuningRowComp *>(existingComponentToUpdate);

        trc->rowNumber = rowNumber;
        trc->columnID = columnId;

        return existingComponentToUpdate;
    }

    void paintCell(juce::Graphics &, int rowNumber, int columnId, int width, int height,
                   bool rowIsSelected) override
    {
    }

    virtual void tuningUpdated(const Tunings::Tuning &newTuning)
    {
        tuning = newTuning;
        if (table)
            table->repaint();
    }

    Tunings::Tuning tuning;
    std::bitset<128> notesOn;
    std::unique_ptr<juce::PopupMenu> rmbMenu;
    juce::TableListBox *table{nullptr};
};

struct TuningTableListBox : juce::TableListBox
{
    TuningTableListBox(const juce::String &name, TuningTableListBoxModel *m)
        : juce::TableListBox(name, m)
    {
        setTitle("Tuning Table");
        setDescription("Tuning Table");

        // Rows are arrow keys, not tab, so the one stop we own stays put and group
        // navigation is how you leave
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
    }

    // One tab stop per switch, on its selected cell.
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<Surge::Widgets::SelectionCollapsingKeyboardFocusTraverser>();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TuningTableListBox);
};

class RadialScaleGraph;

class InfiniteKnob : public juce::Component, public Surge::GUI::SkinConsumingComponent
{
  public:
    InfiniteKnob() : juce::Component(), angle(0) {}

    virtual void mouseDown(const juce::MouseEvent &event) override
    {
        if (!storage || !Surge::GUI::showCursor(storage))
        {
            juce::Desktop::getInstance().getMainMouseSource().enableUnboundedMouseMovement(true);
        }

        lastDrag = 0;
        isDragging = true;
        repaint();
    }

    virtual void mouseDrag(const juce::MouseEvent &event) override
    {
        int d = -(event.getDistanceFromDragStartX() + event.getDistanceFromDragStartY());
        int diff = d - lastDrag;
        lastDrag = d;
        if (diff != 0)
        {
            float mul = 1.0;
            if (event.mods.isShiftDown())
            {
                mul = 0.05;
            }
            angle += diff * mul;
            onDragDelta(diff * mul);
            repaint();
        }
    }

    void mouseWheelMove(const juce::MouseEvent &event,
                        const juce::MouseWheelDetails &wheel) override
    {
        /*
         * If I choose based on horiz/vert it only works on trackpads, so just add
         */
        float delta = wheel.deltaX - (wheel.isReversed ? 1 : -1) * wheel.deltaY;
        if (delta == 0)
            return;

#if MAC
        float speed = 1.2;
#else
        float speed = 0.42666;
#endif
        if (event.mods.isShiftDown())
        {
            speed = speed / 10;
        }

        // This is calibrated to give us reasonable speed on a 0-1 basis from the slider
        // but in this widget '1' is the small motion so speed it up some
        speed *= 30;

        angle += delta * speed;
        onDragDelta(delta * speed);
        repaint();
    }

    virtual void mouseUp(const juce::MouseEvent &e) override
    {
        if (!storage || !Surge::GUI::showCursor(storage))
        {
            juce::Desktop::getInstance().getMainMouseSource().enableUnboundedMouseMovement(false);
            auto p = localPointToGlobal(e.mouseDownPosition);
            juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(p);
        }

        isDragging = false;
        repaint();
    }

    virtual void mouseDoubleClick(const juce::MouseEvent &e) override
    {
        onDoubleClick();
        angle = 0;
        repaint();
    }

    virtual void paint(juce::Graphics &g) override
    {
        if (!skin)
            return;

        namespace clr = Colors::TuningOverlay::RadialGraph;

        int w = getWidth();
        int h = getHeight();
        int b = std::min(w, h);
        float r = b / 2.0;
        float dx = (w - b) / 2.0;
        float dy = (h - b) / 2.0;

        g.saveState();
        g.addTransform(juce::AffineTransform::translation(dx, dy));
        g.addTransform(juce::AffineTransform::translation(r, r));
        g.addTransform(
            juce::AffineTransform::rotation(angle / 50.0 * 2.0 * juce::MathConstants<double>::pi));

        if (isHovered || hasKeyboardFocus(false))
        {
            g.setColour(skin->getColor(clr::KnobFillHover));
        }
        else
        {
            g.setColour(skin->getColor(clr::KnobFill));
        }

        g.fillEllipse(-(r - 3), -(r - 3), (r - 3) * 2, (r - 3) * 2);
        g.setColour(skin->getColor(clr::KnobBorder));
        g.drawEllipse(-(r - 3), -(r - 3), (r - 3) * 2, (r - 3) * 2, r / 5.0);

        if (enabled)
        {
            if (isPlaying)
            {
                g.setColour(skin->getColor(clr::KnobThumbPlayed));
            }
            else
            {
                g.setColour(skin->getColor(clr::KnobThumb));
            }

            g.drawLine(0, -(r - 1), 0, r - 1, r / 3.0);
        }

        g.restoreState();
    }

    bool isHovered = false;

    void mouseEnter(const juce::MouseEvent &e) override
    {
        isHovered = true;
        repaint();
    }

    void mouseExit(const juce::MouseEvent &e) override
    {
        isHovered = false;
        repaint();
    }

    // The highlight follows focus too, and a plain Component does not repaint when it moves.
    void focusGained(juce::Component::FocusChangeType cause) override
    {
        scrollIntoView(this);
        repaint();
    }

    void focusLost(juce::Component::FocusChangeType cause) override { repaint(); }

    // Opt in to the keyboard, and to a value the reader can read and write.
    void setupAccessibility(const std::string &label, std::function<double()> get,
                            std::function<void(double)> set)
    {
        onGetValue = std::move(get);
        onSetValue = std::move(set);

        setTitle(label);
        setAccessible(true);
        setWantsKeyboardFocus(true);
    }

    void notifyValueChanged()
    {
        if (auto *h = getAccessibilityHandler())
        {
            h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
        }
    }

    // A reader driven set lands on the same callbacks as the keys, so it needs the guard.
    void setValueFromAccessibility(double v)
    {
        auto sp = juce::Component::SafePointer(this);

        onSetValue(v);

        if (!sp)
        {
            return;
        }

        repaint();
        notifyValueChanged();
    }

    struct KnobValue : public juce::AccessibilityValueInterface
    {
        explicit KnobValue(InfiniteKnob *k) : knob(k) {}

        bool isReadOnly() const override { return false; }
        double getCurrentValue() const override { return knob->onGetValue(); }
        void setValue(double newValue) override { knob->setValueFromAccessibility(newValue); }

        // The tone beside us can read as a ratio, and there is no range to infer from, so
        // the unit has to be in the string.
        juce::String getCurrentValueAsString() const override
        {
            return fmt::format("{:.2f} cents", getCurrentValue());
        }

        void setValueAsString(const juce::String &newValue) override
        {
            setValue(newValue.getDoubleValue());
        }

        // A slider announces changes against the range interface, so unbounded cents have
        // to invent bounds past any usable scale or go unspoken. The step matches the keys.
        AccessibleValueRange getRange() const override { return {{-maxCents, maxCents}, 1.0}; }

        static constexpr double maxCents{12000.0};

        InfiniteKnob *knob;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KnobValue);
    };

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(
            *this, juce::AccessibilityRole::slider, juce::AccessibilityActions(),
            juce::AccessibilityHandler::Interfaces{std::make_unique<KnobValue>(this)});
    }

    // These callbacks reach setTuning(), which rebuilds the knobs when the tone count
    // changes, so check we outlived the edit before touching ourselves again.
    bool keyPressed(const juce::KeyPress &key) override
    {
        auto [action, mod] = Surge::Widgets::accessibleEditAction(key, storage);

        if (action == Surge::Widgets::Increase || action == Surge::Widgets::Decrease)
        {
            auto delta = (action == Surge::Widgets::Increase ? 1.f : -1.f) *
                         (mod == Surge::Widgets::Fine ? 0.05f : 1.f);
            auto sp = juce::Component::SafePointer(this);

            angle += delta;
            onDragDelta(delta);

            if (!sp)
            {
                return true;
            }

            repaint();
            notifyValueChanged();

            return true;
        }

        if (action == Surge::Widgets::ToDefault)
        {
            auto sp = juce::Component::SafePointer(this);

            onDoubleClick();

            if (!sp)
            {
                return true;
            }

            angle = 0;
            repaint();
            notifyValueChanged();

            return true;
        }

        return false;
    }

    int lastDrag = 0;
    bool isDragging = false;
    bool isPlaying{false};
    float angle;
    std::function<void(float)> onDragDelta = [](float f) {};
    std::function<void()> onDoubleClick = []() {};
    std::function<double()> onGetValue = []() { return 0.0; };
    std::function<void(double)> onSetValue = [](double v) {};
    bool enabled = true;
    SurgeStorage *storage{nullptr};
};

class RadialScaleGraph : public juce::Component,
                         public juce::TextEditor::Listener,
                         public juce::KeyListener,
                         public Surge::GUI::SkinConsumingComponent,
                         public Surge::GUI::IComponentTagValue::Listener
{
  public:
    bool keyPressed(const juce::KeyPress &key, juce::Component *originating) override
    {
        return Surge::Widgets::handleControlGroupFocusKey(originating, key);
    }

    // One tab stop per switch, on its selected cell.
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<Surge::Widgets::SelectionCollapsingKeyboardFocusTraverser>();
    }

    RadialScaleGraph(SurgeStorage *s) : storage(s)
    {
        // The tones and the graph mode are one group, so tab wraps across the pair and
        // group navigation is how you leave
        setAccessible(true);
        setTitle("Polar Editor");
        setDescription("Polar Editor");
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);

        toneList = std::make_unique<juce::Viewport>();
        toneInterior = std::make_unique<juce::Component>();
        toneList->setViewedComponent(toneInterior.get(), false);
        toneList->setTitle("Scale Tones");
        toneList->setDescription("Scale Tones");
        addAndMakeVisible(*toneList);

        radialModeKnob = std::make_unique<Surge::Widgets::MultiSwitchSelfDraw>();
        radialModeKnob->setSkin(skin, associatedBitmapStore);
        radialModeKnob->setStorage(storage);
        radialModeKnob->setRows(1);
        radialModeKnob->setColumns(2);
        radialModeKnob->setTag(78676);
        radialModeKnob->setTitle("Graph Mode");
        radialModeKnob->setDescription("Graph Mode");
        radialModeKnob->setLabels({"Radial", "Angular"});
        radialModeKnob->setAccessibleCellLabels({"Radial", "Angular"});
        radialModeKnob->addListener(this);
        addAndMakeVisible(*radialModeKnob);

        setTuning(Tunings::Tuning(Tunings::evenTemperament12NoteScale(), Tunings::tuneA69To(440)));
    }

    SurgeStorage *storage{nullptr};
    void setStorage(SurgeStorage *s)
    {
        storage = s;

        // The constructor builds these before the overlay has storage, so tell them now.
        radialModeKnob->setStorage(s);

        if (hideBtn)
        {
            hideBtn->setStorage(s);
        }

        for (const auto &tk : toneKnobs)
        {
            tk->storage = s;
        }

        if (storage)
        {
            displayMode = (DisplayMode)Surge::Storage::getUserDefaultValue(
                storage, Surge::Storage::DefaultKey::TuningPolarGraphMode, 1);
            switch (displayMode)
            {
            case DisplayMode::RADIAL:
                radialModeKnob->setValue(0.f);
                break;
            case DisplayMode::ANGULAR:
                radialModeKnob->setValue(1.f);
                break;
            }
        }
        repaint();
    }

    void setTuning(const Tunings::Tuning &t)
    {
        int priorLen = tuning.scale.count;
        tuning = t;
        scale = t.scale;

        if (toneEditors.empty() || priorLen != scale.count || toneEditors.size() != scale.count)
        {
            toneInterior->removeAllChildren();
            auto w = usedForSidebar - 10;
            auto m = 4;
            auto h = 20;
            auto labw = 18;

            toneInterior->setSize(w, (scale.count + 1) * (h + m));
            toneEditors.clear();
            toneKnobs.clear();
            toneLabels.clear();

            for (int i = 0; i < scale.count + 1; ++i)
            {
                auto totalR = juce::Rectangle<int>(m, i * (h + m) + m, w - 2 * m, h);

                auto tl = std::make_unique<juce::Label>("tone index");
                if (skin)
                {
                    tl->setFont(skin->fontManager->getLatoAtSize(9));
                }
                tl->setText(std::to_string(i), juce::NotificationType::dontSendNotification);
                tl->setBounds(totalR.withWidth(labw));
                tl->setJustificationType(juce::Justification::centredRight);
                toneInterior->addAndMakeVisible(*tl);
                toneLabels.push_back(std::move(tl));

                if (i == 0)
                {
                    auto tk = std::make_unique<InfiniteKnob>();
                    tk->storage = storage;

                    tk->setBounds(totalR.withX(totalR.getWidth() - h).withWidth(h).reduced(2));
                    tk->onDragDelta = [this](float f) {
                        selfEditGuard++;
                        onScaleRescaled(f);
                        selfEditGuard--;
                    };
                    tk->onDoubleClick = [this]() {
                        selfEditGuard++;
                        onScaleRescaledAbsolute(1200.0);
                        selfEditGuard--;
                    };
                    tk->setupAccessibility(
                        "Scale Rescale",
                        [this]() {
                            return scale.count > 0 ? scale.tones[scale.count - 1].cents : 0.0;
                        },
                        [this](double v) {
                            if (scale.count <= 0)
                            {
                                return;
                            }

                            selfEditGuard++;
                            onScaleRescaledAbsolute(v);
                            selfEditGuard--;
                        });
                    if (skin)
                        tk->setSkin(skin, associatedBitmapStore);
                    toneInterior->addAndMakeVisible(*tk);
                    tk->setVisible(!readOnly);
                    toneKnobs.push_back(std::move(tk));

                    hideBtn = std::make_unique<Surge::Widgets::MultiSwitchSelfDraw>();
                    hideBtn->setSkin(skin, associatedBitmapStore);
                    hideBtn->setStorage(storage);
                    hideBtn->setRows(1);
                    hideBtn->setColumns(1);
                    hideBtn->setTag(12345);
                    hideBtn->setLabels({"Hide"});
                    hideBtn->addListener(this);

                    // Masks the tone values on screen only, and a reader speaks them either way, so
                    // keep it out of both the tab order and the accessibility tree.
                    hideBtn->setWantsKeyboardFocus(false);
                    hideBtn->setAccessible(false);

                    hideBtn->setBounds(
                        totalR.withTrimmedLeft(labw + m).withTrimmedRight(h + m).reduced(3));

                    toneInterior->addAndMakeVisible(*hideBtn);
                }
                else
                {
                    auto te = std::make_unique<TuningTextEditor>("Tone " + std::to_string(i));
                    te->setBounds(totalR.withTrimmedLeft(labw + m).withTrimmedRight(h + m));
                    te->setJustification((juce::Justification::verticallyCentred));
                    if (skin)
                    {
                        te->setFont(skin->fontManager->getFiraMonoAtSize(9));
                    }
                    te->setIndents(4, (te->getHeight() - te->getTextHeight()) / 2);
                    te->setText(std::to_string(i), juce::NotificationType::dontSendNotification);
                    te->setEnabled(i != 0);
                    te->setDisplayOnly(readOnly);
                    te->addListener(this);
                    te->setSelectAllWhenFocused(true);

                    te->onEscapeKey = [t = te.get()]() { escapeToOverlayWrapper(t); };
                    te->addKeyListener(this);
                    toneInterior->addAndMakeVisible(*te);
                    toneEditors.push_back(std::move(te));

                    auto tk = std::make_unique<InfiniteKnob>();
                    tk->storage = storage;

                    tk->setBounds(totalR.withX(totalR.getWidth() - h).withWidth(h).reduced(2));
                    tk->onDragDelta = [this, i](float f) {
                        int idx = i;
                        if (idx == 0)
                            idx = scale.count;
                        auto ct = scale.tones[idx - 1].cents;
                        ct += f;
                        selfEditGuard++;
                        onToneChanged(idx - 1, ct);
                        selfEditGuard--;
                    };

                    tk->onDoubleClick = [this, i]() {
                        auto ri = scale.tones[scale.count - 1].cents;
                        auto nc = ri / scale.count * i;
                        selfEditGuard++;
                        onToneChanged(i - 1, nc);
                        selfEditGuard--;
                    };

                    tk->setupAccessibility(
                        "Tone " + std::to_string(i) + " Adjust",
                        [this, i]() {
                            return (i >= 1 && i <= scale.count) ? scale.tones[i - 1].cents : 0.0;
                        },
                        [this, i](double v) {
                            if (i < 1 || i > scale.count)
                            {
                                return;
                            }

                            selfEditGuard++;
                            onToneChanged(i - 1, v);
                            selfEditGuard--;
                        });

                    if (skin)
                        tk->setSkin(skin, associatedBitmapStore);
                    toneInterior->addAndMakeVisible(*tk);
                    tk->setVisible(!readOnly);
                    toneKnobs.push_back(std::move(tk));
                }
            }
        }

        for (int i = 0; i < scale.count; ++i)
        {
            auto td = fmt::format("{:.5f}", scale.tones[i].cents);
            auto isRatio = scale.tones[i].type == Tunings::Tone::kToneRatio;

            if (isRatio)
            {
                td = fmt::format("{:d}/{:d}", scale.tones[i].ratio_n, scale.tones[i].ratio_d);
            }
            toneEditors[i]->setText(td, juce::NotificationType::dontSendNotification);
            toneEditors[i]->setAccessibleUnit(isRatio ? "" : "cents");

            // Announce only the field the user is in. This loop also runs on every frame of a knob
            // drag.
            toneEditors[i]->refreshAccessibleName(toneEditors[i]->hasKeyboardFocus(false));
        }

        notesOn.clear();
        notesOn.resize(scale.count);
        for (int i = 0; i < scale.count; ++i)
            notesOn[i] = false;
        setNotesOn(bitset);

        if (selfEditGuard == 0)
        {
            // Someone dragged something onto me or something. Reset the tuning knobs
            for (const auto &tk : toneKnobs)
            {
                tk->angle = 0;
                tk->repaint();
            }
        }
    }

    // Tones can still be read, but the knobs and graph handles that edit them go
    bool readOnly{false};

    void setReadOnly(bool ro)
    {
        readOnly = ro;

        for (const auto &te : toneEditors)
        {
            te->setDisplayOnly(ro);
        }

        for (const auto &tk : toneKnobs)
        {
            tk->setVisible(!ro);
        }

        if (ro)
        {
            hotSpotIndex = -1;
            wheelHotSpotIndex = -1;
        }

        repaint();
    }

    bool centsShowing{true};

    enum struct DisplayMode
    {
        RADIAL,
        ANGULAR
    } displayMode{DisplayMode::RADIAL};

    void valueChanged(GUI::IComponentTagValue *p) override
    {
        if (p == hideBtn.get())
        {
            centsShowing = !centsShowing;
            for (const auto &t : toneEditors)
            {
                t->setPasswordCharacter(centsShowing ? 0 : 0x2022);
            }
            hideBtn->setLabels({centsShowing ? "Hide" : "Show"});
        }
        if (p == radialModeKnob.get())
        {
            if (p->getValue() > 0.5)
            {
                displayMode = DisplayMode::ANGULAR;
            }
            else
            {
                displayMode = DisplayMode::RADIAL;
            }
            if (storage)
            {
                Surge::Storage::updateUserDefaultValue(
                    storage, Surge::Storage::TuningPolarGraphMode, (int)displayMode);
            }
        }
        repaint();
    }

    void onSkinChanged() override
    {
        if (hideBtn)
        {
            hideBtn->setSkin(skin, associatedBitmapStore);
        }

        for (const auto &k : toneKnobs)
        {
            k->setSkin(skin, associatedBitmapStore);
        }

        for (const auto &tl : toneLabels)
        {
            tl->setFont(skin->fontManager->getLatoAtSize(9));
        }

        for (const auto &te : toneEditors)
        {
            te->setFont(skin->fontManager->getFiraMonoAtSize(9));
            // Work around a juce feature that replacing a font only works on new text
            auto gt = te->getText();
            te->setText("val", juce::dontSendNotification);
            te->setText(gt, juce::dontSendNotification);
        }

        radialModeKnob->setSkin(skin, associatedBitmapStore);
        setNotesOn(bitset);
        repaint();
    }

  private:
    void textEditorReturnKeyPressed(juce::TextEditor &editor) override;
    void textEditorFocusLost(juce::TextEditor &editor) override;

  public:
    virtual void paint(juce::Graphics &g) override;
    Tunings::Tuning tuning;
    Tunings::Scale scale;
    std::vector<juce::Rectangle<float>> screenHotSpots;
    int hotSpotIndex = -1, wheelHotSpotIndex = -1;
    double dInterval, centsAtMouseDown, angleAtMouseDown, dIntervalAtMouseDown;

    int selfEditGuard{0};

    juce::AffineTransform screenTransform, screenTransformInverted;
    std::function<void(int index, double)> onToneChanged = [](int, double) {};
    std::function<void(int index, const std::string &s)> onToneStringChanged =
        [](int, const std::string &) {};
    std::function<void(double)> onScaleRescaled = [](double) {};
    std::function<void(double)> onScaleRescaledAbsolute = [](double) {};
    // The overlay owns the scale and so builds the menu; we only say which degree was clicked
    std::function<void(int degree)> onShowRotationMenu = [](int) {};
    static constexpr int usedForSidebar = 185;

    std::unique_ptr<juce::Viewport> toneList;
    std::unique_ptr<juce::Component> toneInterior;
    std::vector<std::unique_ptr<TuningTextEditor>> toneEditors;
    std::vector<std::unique_ptr<juce::Label>> toneLabels;
    std::vector<std::unique_ptr<InfiniteKnob>> toneKnobs;
    std::unique_ptr<Surge::Widgets::MultiSwitchSelfDraw> hideBtn, radialModeKnob;

    void resized() override
    {
        auto rmh = 14;
        toneList->setBounds(0, 0, usedForSidebar, getHeight() - rmh - 4);

        auto knobBounds = juce::Rectangle<int>(0, getHeight() - rmh - 2, usedForSidebar - 20, rmh);
        auto moved = radialModeKnob->getBounds() != knobBounds;

        radialModeKnob->setBounds(knobBounds);

        // setupAccessibility() replaces the per cell overlays, so a cell holding focus is deleted
        // under the user. Only pay that when they are missing or have really moved.
        if (radialModeKnob->selectionComponents.empty() ||
            (moved && !radialModeKnob->hasKeyboardFocus(true)))
        {
            radialModeKnob->setupAccessibility();
        }
    }

    std::vector<bool> notesOn;
    std::bitset<128> bitset{0};
    void setNotesOn(const std::bitset<128> &bs)
    {
        namespace clr = Colors::TuningOverlay::RadialGraph;
        bitset = bs;

        for (int i = 0; i < scale.count; ++i)
        {
            notesOn[i] = false;
        }

        for (int i = 0; i < 128; ++i)
        {
            if (bitset[i])
            {
                notesOn[tuning.scalePositionForMidiNote(i)] = true;
            }
        }

        if (!skin)
        {
            return;
        }

        for (auto &a : toneKnobs)
        {
            a->isPlaying = false;
        }

        for (int i = 0; i < scale.count; ++i)
        {
            auto ni = (i + 1) % (scale.count);

            if (notesOn[ni])
            {
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::backgroundColourId,
                                          skin->getColor(clr::ToneLabelBackgroundPlayed));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::outlineColourId,
                                          skin->getColor(clr::ToneLabelBorderPlayed));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::focusedOutlineColourId,
                                          skin->getColor(clr::ToneLabelBorderPlayed));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::textColourId,
                                          skin->getColor(clr::ToneLabelTextPlayed));
                toneEditors[i]->applyColourToAllText(skin->getColor(clr::ToneLabelTextPlayed),
                                                     true);

                toneLabels[i + 1]->setColour(juce::Label::ColourIds::textColourId,
                                             skin->getColor(clr::ToneLabelPlayed));
                toneKnobs[i + 1]->isPlaying = true;

                if (i == scale.count - 1)
                {
                    toneLabels[0]->setColour(juce::Label::ColourIds::textColourId,
                                             skin->getColor(clr::ToneLabelPlayed));
                    toneKnobs[0]->isPlaying = true;
                }
            }
            else
            {
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::backgroundColourId,
                                          skin->getColor(clr::ToneLabelBackground));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::outlineColourId,
                                          skin->getColor(clr::ToneLabelBorder));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::focusedOutlineColourId,
                                          skin->getColor(clr::ToneLabelBorder));
                toneEditors[i]->setColour(juce::TextEditor::ColourIds::textColourId,
                                          skin->getColor(clr::ToneLabelText));
                toneEditors[i]->applyColourToAllText(skin->getColor(clr::ToneLabelText), true);

                toneLabels[i + 1]->setColour(juce::Label::ColourIds::textColourId,
                                             skin->getColor(clr::ToneLabel));
                if (i == scale.count - 1)
                    toneLabels[0]->setColour(juce::Label::ColourIds::textColourId,
                                             skin->getColor(clr::ToneLabel));
            }

            toneEditors[i]->repaint();
            toneLabels[i + 1]->repaint();
            toneLabels[0]->repaint();
        }

        toneInterior->repaint();
        toneList->repaint();
        repaint();
    }

    int whichSideOfZero = 0;

    juce::Point<float> lastDragPoint;
    void mouseMove(const juce::MouseEvent &e) override;
    void mouseDown(const juce::MouseEvent &e) override;
    void mouseDrag(const juce::MouseEvent &e) override;
    void mouseDoubleClick(const juce::MouseEvent &e) override;
    void mouseWheelMove(const juce::MouseEvent &event,
                        const juce::MouseWheelDetails &wheel) override;
};

void RadialScaleGraph::paint(juce::Graphics &g)
{
    namespace clr = Colors::TuningOverlay::RadialGraph;

    if (notesOn.size() != scale.count)
    {
        notesOn.clear();
        notesOn.resize(scale.count);

        for (int i = 0; i < scale.count; ++i)
        {
            notesOn[i] = 0;
        }
    }

    g.fillAll(skin->getColor(clr::Background));

    int w = getWidth() - usedForSidebar - 25;
    int h = getHeight();
    float r = std::min(w, h) / 2.1;
    float xo = (w - 2 * r) / 2.0;
    float yo = (h - 2 * r) / 2.0;
    double outerRadiusExtension = 0.4;

    g.saveState();

    screenTransform = juce::AffineTransform()
                          .scaled(1.0 / (1.0 + outerRadiusExtension * 1.1))
                          .scaled(r, -r)
                          .translated(r, r)
                          .translated(xo, yo)
                          .translated(usedForSidebar, 0);
    screenTransformInverted = screenTransform.inverted();

    g.addTransform(screenTransform);

    // We are now in a normal x y 0 1 coordinate system with 0, 0 at the center. Cool

    // So first things first - scan for range.
    double ETInterval = scale.tones.back().cents / scale.count;
    double dIntMin = 0, dIntMax = 0;
    double intMin = std::numeric_limits<double>::max(), intMax = std::numeric_limits<double>::min();
    double pCents = 0;
    std::vector<float> intervals; // between tone i and i-1

    for (int i = 0; i < scale.count; ++i)
    {
        auto t = scale.tones[i];
        auto c = t.cents;
        auto in = c - pCents;

        intMin = std::min(intMin, in);
        intMax = std::max(intMax, in);
        pCents = c;
        intervals.push_back(in);

        auto intervalDistance = (c - ETInterval * (i + 1)) / ETInterval;

        dIntMax = std::max(intervalDistance, dIntMax);
        dIntMin = std::min(intervalDistance, dIntMin);
    }

    // intmin < 0 flash warning in angular
    double range = std::max(0.01, std::max(dIntMax, -dIntMin / 2.0)); // twice as many inside rings
    int iRange = std::ceil(range);

    dInterval = outerRadiusExtension / iRange;

    double nup = iRange;
    double ndn = (int)(iRange * 1.6);

    // Now draw the interval circles
    if (displayMode == DisplayMode::RADIAL)
    {
        for (int i = -ndn; i <= nup; ++i)
        {
            if (i == 0)
            {
            }
            else
            {
                float pos = 1.0 * std::abs(i) / ndn;
                float cpos = std::max(0.f, pos);

                g.setColour(juce::Colour(110, 110, 120)
                                .interpolatedWith(getLookAndFeel().findColour(
                                                      juce::ResizableWindow::backgroundColourId),
                                                  cpos * 0.8));

                float rad = 1.0 + dInterval * i;

                g.drawEllipse(-rad, -rad, 2 * rad, 2 * rad, 0.01);
            }
        }

        for (int i = 0; i < scale.count; ++i)
        {
            double frac = 1.0 * i / (scale.count);
            double hfrac = 0.5 / scale.count;
            double sx = std::sin(frac * 2.0 * juce::MathConstants<double>::pi);
            double cx = std::cos(frac * 2.0 * juce::MathConstants<double>::pi);

            if (notesOn[i])
            {
                g.setColour(juce::Colour(255, 255, 255));
            }
            else
            {
                g.setColour(juce::Colour(110, 110, 120));
            }

            g.drawLine(0, 0, (1.0 + outerRadiusExtension) * sx, (1.0 + outerRadiusExtension) * cx,
                       0.01);

            if (centsShowing)
            {
                if (scale.count > 48)
                {
                    // we just don't have room to draw the intervals
                }
                auto rsf = 0.01;
                auto irsf = 1.0 / rsf;

                if (scale.count > 18)
                {
                    // draw them sideways
                    juce::Graphics::ScopedSaveState gs(g);
                    auto t = juce::AffineTransform()
                                 .scaled(-0.7, 0.7)
                                 .scaled(rsf, rsf)
                                 .rotated(juce::MathConstants<double>::pi)
                                 .translated(1.05, 0.0)
                                 .rotated((-frac + 0.25 - hfrac) * 2.0 *
                                          juce::MathConstants<double>::pi);

                    g.addTransform(t);
                    g.setColour(juce::Colours::white);
                    g.setFont(skin->fontManager->getLatoAtSize(0.1 * irsf));

                    auto msg = fmt::format("{:.2f}", intervals[i]);
                    auto tr =
                        juce::Rectangle<float>(0.f * irsf, -0.1f * irsf, 0.6f * irsf, 0.2f * irsf);

                    auto al = juce::Justification::centredLeft;
                    if (frac + hfrac > 0.5)
                    {
                        // left side rotated flip
                        g.addTransform(juce::AffineTransform()
                                           .rotated(juce::MathConstants<double>::pi)
                                           .translated(tr.getWidth(), 0));
                        al = juce::Justification::centredRight;
                    }
                    g.setColour(juce::Colours::white);
                    g.drawText(msg, tr, al);

                    // g.setColour(juce::Colours::red);
                    // g.drawRect(tr, 0.01 * irsf);
                    // g.setColour(juce::Colours::white);
                }
                else
                {
                    juce::Graphics::ScopedSaveState gs(g);

                    auto t = juce::AffineTransform()
                                 .scaled(-0.7, 0.7)
                                 .scaled(rsf, rsf)
                                 .rotated(juce::MathConstants<double>::pi / 2)
                                 .translated(1.05, 0.0)
                                 .rotated((-frac + 0.25 - hfrac) * 2.0 *
                                          juce::MathConstants<double>::pi);

                    g.addTransform(t);
                    g.setColour(juce::Colours::white);
                    g.setFont(skin->fontManager->getLatoAtSize(0.1 * irsf));

                    auto msg = fmt::format("{:.2f}", intervals[i]);
                    auto tr = juce::Rectangle<float>(-0.3f * irsf, -0.2f * irsf, 0.6f * irsf,
                                                     0.2f * irsf);

                    if (frac + hfrac >= 0.25 && frac + hfrac <= 0.75)
                    {
                        // underneath rotated flip
                        g.addTransform(juce::AffineTransform()
                                           .rotated(juce::MathConstants<double>::pi)
                                           .translated(0, -tr.getHeight()));
                    }

                    g.setColour(juce::Colours::white);
                    g.drawText(msg, tr, juce::Justification::centred);

                    // Useful to debug text layout
                    // g.setColour(juce::Colours::red);
                    // g.drawRect(tr, 0.01 * irsf);
                    // g.setColour(juce::Colours::white);
                }
            }

            g.saveState();
            auto rsf = 0.01;
            auto irsf = 1.0 / rsf;

            g.addTransform(juce::AffineTransform::rotation((-frac + 0.25) * 2.0 *
                                                           juce::MathConstants<double>::pi));
            g.addTransform(juce::AffineTransform::translation(1.0 + outerRadiusExtension, 0.0));
            g.addTransform(juce::AffineTransform::rotation(juce::MathConstants<double>::pi * 0.5));
            g.addTransform(juce::AffineTransform::scale(-1.0, 1.0));
            g.addTransform(juce::AffineTransform::scale(rsf, rsf));

            if (notesOn[i])
            {
                g.setColour(juce::Colour(255, 255, 255));
            }
            else
            {
                g.setColour(juce::Colour(200, 200, 240));
            }

            // tone labels
            juce::Rectangle<float> textPos(-0.05 * irsf, -0.115 * irsf, 0.1 * irsf, 0.1 * irsf);
            g.setFont(skin->fontManager->getLatoAtSize(0.075 * irsf));
            g.drawText(juce::String(i), textPos, juce::Justification::centred, 1);

            // PLease leave - useful for debugging bounding boxes
            // g.setColour(juce::Colours::red);
            // g.drawRect(textPos, 0.01 * irsf);
            // g.drawLine(textPos.getCentreX(), textPos.getY(),
            //           textPos.getCentreX(), textPos.getY() + textPos.getHeight(),
            //           0.01 * irsf);

            g.restoreState();
        }
    }
    else
    {
        for (int i = 0; i < scale.count; ++i)
        {
            double frac = 1.0 * i / (scale.count);
            double hfrac = 0.5 / scale.count;
            double sx = std::sin(frac * 2.0 * juce::MathConstants<double>::pi);
            double cx = std::cos(frac * 2.0 * juce::MathConstants<double>::pi);

            g.setColour(juce::Colour(90, 90, 100));

            float dash[2]{0.03f, 0.02f};
            g.drawDashedLine({0.f, 0.f, (float)sx, (float)cx}, dash, 2, 0.003);
        }
    }
    // Draw the ring at 1.0
    g.setColour(juce::Colour(255, 255, 255));
    g.drawEllipse(-1, -1, 2, 2, 0.01);

    // Then draw ellipses for each note
    screenHotSpots.clear();

    if (displayMode == DisplayMode::RADIAL)
    {
        for (int i = 1; i <= scale.count; ++i)
        {
            double frac = 1.0 * i / (scale.count);
            double sx = std::sin(frac * 2.0 * juce::MathConstants<double>::pi);
            double cx = std::cos(frac * 2.0 * juce::MathConstants<double>::pi);

            auto t = scale.tones[i - 1];
            auto c = t.cents;
            auto expectedC = scale.tones.back().cents / scale.count;

            auto rx = 1.0 + dInterval * (c - expectedC * i) / expectedC;
            float dx = 0.1, dy = 0.1;

            if (i == scale.count)
            {
                dx = 0.15;
                dy = 0.15;
            }

            float x0 = rx * sx - 0.5 * dx, y0 = rx * cx - 0.5 * dy;

            juce::Colour drawColour(200, 200, 200);

            // FIXME - this colormap is bad
            if (rx < 0.99)
            {
                // use a blue here
                drawColour = juce::Colour(200 * (1.0 - 0.6 * rx), 200 * (1.0 - 0.6 * rx), 200);
            }
            else if (rx > 1.01)
            {
                // Use a yellow here
                drawColour = juce::Colour(200, 200, 200 * (rx - 1.0));
            }

            auto originalDrawColor = drawColour;

            if (hotSpotIndex == i - 1)
            {
                drawColour = drawColour.brighter(0.6);
            }

            if (i == scale.count)
            {
                g.setColour(drawColour);
                g.fillEllipse(x0, y0, dx, dy);

                if (hotSpotIndex == i - 1)
                {
                    auto p = juce::Path();
                    if (whichSideOfZero < 0)
                    {
                        p.addArc(x0, y0, dx, dy, juce::MathConstants<float>::pi,
                                 juce::MathConstants<float>::twoPi);
                    }
                    else
                    {
                        p.addArc(x0, y0, dx, dy, 0, juce::MathConstants<float>::pi);
                    }
                    g.setColour(juce::Colour(200, 200, 100));
                    g.fillPath(p);
                }
            }
            else
            {
                g.setColour(drawColour);

                g.fillEllipse(x0, y0, dx, dy);

                if (hotSpotIndex != i - 1)
                {
                    g.setColour(drawColour.brighter(0.6));
                    g.drawEllipse(x0, y0, dx, dy, 0.01);
                }
            }

            if (notesOn[i % scale.count])
            {
                g.setColour(juce::Colour(255, 255, 255));
                g.drawEllipse(x0, y0, dx, dy, 0.02);
            }

            dx += x0;
            dy += y0;
            screenTransform.transformPoint(x0, y0);
            screenTransform.transformPoint(dx, dy);
            screenHotSpots.push_back(juce::Rectangle<float>(x0, dy, dx - x0, y0 - dy));
        }
    }
    else
    {
        g.setColour(juce::Colour(110, 110, 120).interpolatedWith(juce::Colours::black, 0.2));
        auto oor = outerRadiusExtension;
        outerRadiusExtension = oor; //* 0.95;
        g.drawEllipse(-1 - outerRadiusExtension, -1 - outerRadiusExtension,
                      2 + 2 * outerRadiusExtension, 2 + 2 * outerRadiusExtension, 0.005);

        g.setColour(juce::Colour(255, 255, 255));
        auto ps = 0.f;
        for (int i = 1; i <= scale.count; ++i)
        {
            auto dAngle = intervals[i - 1] / scale.tones.back().cents;
            auto dAnglePlus = intervals[i % scale.count] / scale.tones.back().cents;

            auto ca = ps + dAngle / 2;

            {
                juce::Graphics::ScopedSaveState gs(g);

                auto rot = fabs(dAngle) < 1.0 / 22.0;

                auto rsf = 0.01;
                auto irsf = 1.0 / rsf;
                auto t = juce::AffineTransform()
                             .scaled(-0.7, 0.7)
                             .scaled(rsf, rsf)
                             .rotated(juce::MathConstants<double>::pi * (rot ? -1.0 : 0.5))
                             .translated(1.05, 0)
                             .rotated((-ca + 0.25) * 2.0 * juce::MathConstants<double>::pi);

                g.addTransform(t);
                g.setColour(juce::Colours::white);
                auto fs = 0.1 * irsf;
                auto pushFac = 1.0;
                if (fabs(dAngle) < 0.02)
                {
                    pushFac = 1.03;
                    fs *= 0.75;
                }
                if (fabs(dAngle) < 0.012)
                {
                    pushFac = 1.07;
                    fs *= 0.8;
                }
                // and that's as far as we go
                g.setFont(skin->fontManager->getLatoAtSize(fs));

                auto msg = fmt::format("{:.2f}", intervals[i - 1]);
                auto tr =
                    juce::Rectangle<float>(-0.3f * irsf, -0.2f * irsf, 0.6f * irsf, 0.2f * irsf);
                if (rot)
                    tr = juce::Rectangle<float>(0.02f * irsf, -0.1f * irsf, 0.6f * irsf,
                                                0.2f * irsf);

                auto al = rot ? juce::Justification::centredLeft : juce::Justification::centred;
                if (rot && ca > 0.5)
                {
                    // left side rotated flip
                    g.addTransform(juce::AffineTransform()
                                       .rotated(juce::MathConstants<double>::pi)
                                       .translated(tr.getWidth() * pushFac, 0));
                    al = juce::Justification::centredRight;
                }
                if (!rot && ca > 0.25 && ca < 0.75)
                {
                    // underneat rotated flip
                    g.addTransform(juce::AffineTransform()
                                       .rotated(juce::MathConstants<double>::pi)
                                       .translated(0, -tr.getHeight()));
                }
                g.setColour(juce::Colours::white);
                if (centsShowing)
                    g.drawText(msg, tr, al);
                // Useful to debug text layout
                // g.setColour(rot ? juce::Colours::blue  : juce::Colours::red);
                // g.drawRect(tr, 0.01 * irsf);
                // g.setColour(juce::Colours::white);
            }

            ps += dAngle;

            {
                juce::Graphics::ScopedSaveState gs(g);
                g.addTransform(juce::AffineTransform::rotation((-ps + 0.25) * 2.0 *
                                                               juce::MathConstants<double>::pi));
                g.addTransform(juce::AffineTransform::translation(1.0 + oor, 0.0));
                auto angthresh = 0.013; // inside this rotate
                if ((fabs(dAngle) > angthresh && fabs(dAnglePlus) > angthresh) || (i < 10))
                {
                    g.addTransform(
                        juce::AffineTransform::rotation(juce::MathConstants<double>::pi * 0.5));
                }
                else
                {
                    g.addTransform(juce::AffineTransform::translation(0.05, 0.0));
                    if (ps < 0.5)
                    {
                        g.addTransform(
                            juce::AffineTransform::rotation(juce::MathConstants<double>::pi));
                    }
                }
                g.addTransform(juce::AffineTransform::scale(-1.0, 1.0));

                auto rsf = 0.01;
                auto irsf = 1.0 / rsf;
                g.addTransform(juce::AffineTransform::scale(rsf, rsf));

                if (i < notesOn.size() && notesOn[i])
                {
                    g.setColour(juce::Colour(255, 255, 255));
                }
                else
                {
                    g.setColour(juce::Colour(200, 200, 240));
                }

                // tone labels
                juce::Rectangle<float> textPos(-0.05 * irsf, -0.115 * irsf, 0.1 * irsf, 0.1 * irsf);
                auto fs = 0.075 * irsf;
                g.setFont(skin->fontManager->getLatoAtSize(fs));
                g.drawText(juce::String((i == scale.count ? 0 : i)), textPos,
                           juce::Justification::centred, 1);

                // Please leave -useful for debugginb  bounding boxes
                // g.setColour(juce::Colours::red);
                // g.drawRect(textPos, 0.01 * irsf);
                // g.drawLine(textPos.getCentreX(), textPos.getY(),
                //           textPos.getCentreX(), textPos.getY() + textPos.getHeight(),
                //           0.01 * irsf);
            }

            double sx = std::sin(ps * 2.0 * juce::MathConstants<double>::pi);
            double cx = std::cos(ps * 2.0 * juce::MathConstants<double>::pi);

            g.setColour(juce::Colour(110, 110, 120));
            g.drawLine(0, 0, (1.0 + outerRadiusExtension) * sx, (1.0 + outerRadiusExtension) * cx,
                       0.01);
            if (notesOn[i % scale.count])
            {
                g.setColour(juce::Colour(255, 255, 255));
                g.drawLine(0, 0, sx, cx, 0.02);
            }

            auto t = scale.tones[i - 1];
            auto c = t.cents;
            auto expectedC = scale.tones.back().cents / scale.count;

            auto rx = 1.0 + dInterval * (c - expectedC * i) / expectedC;

            float dx = 0.1, dy = 0.1;

            if (i == scale.count)
            {
                dx = 0.15;
                dy = 0.15;
            }

            auto drx = 1.0;
            float x0 = drx * sx - 0.5 * dx, y0 = drx * cx - 0.5 * dy;

            juce::Colour drawColour(200, 200, 200);

            // FIXME - this colormap is bad
            if (rx < 0.99)
            {
                // use a blue here
                drawColour = juce::Colour(200 * (1.0 - 0.6 * rx), 200 * (1.0 - 0.6 * rx), 200);
            }
            else if (rx > 1.01)
            {
                // Use a yellow here
                drawColour = juce::Colour(200, 200, 200 * (rx - 1.0));
            }

            auto originalDrawColor = drawColour;

            if (hotSpotIndex == i - 1)
            {
                drawColour = drawColour.brighter(0.6);
            }

            if (i == scale.count)
            {
                g.setColour(drawColour);
                g.fillEllipse(x0, y0, dx, dy);

                if (hotSpotIndex == i - 1)
                {
                    auto p = juce::Path();
                    if (whichSideOfZero < 0)
                    {
                        p.addArc(x0, y0, dx, dy, juce::MathConstants<float>::pi,
                                 juce::MathConstants<float>::twoPi);
                    }
                    else
                    {
                        p.addArc(x0, y0, dx, dy, 0, juce::MathConstants<float>::pi);
                    }
                    g.setColour(juce::Colour(200, 200, 100));
                    g.fillPath(p);
                }
            }
            else
            {
                g.setColour(drawColour);

                g.fillEllipse(x0, y0, dx, dy);

                if (hotSpotIndex != i - 1)
                {
                    g.setColour(drawColour.brighter(0.6));
                    g.drawEllipse(x0, y0, dx, dy, 0.01);
                }
            }

            if (notesOn[i % scale.count])
            {
                g.setColour(juce::Colour(255, 255, 255));
                g.drawEllipse(x0, y0, dx, dy, 0.02);
            }

            dx += x0;
            dy += y0;
            screenTransform.transformPoint(x0, y0);
            screenTransform.transformPoint(dx, dy);
            screenHotSpots.push_back(juce::Rectangle<float>(x0, dy, dx - x0, y0 - dy));
        }
    }
    g.restoreState();
}

struct IntervalMatrix : public juce::Component, public Surge::GUI::SkinConsumingComponent
{
    IntervalMatrix(TuningOverlay *o) : overlay(o)
    {
        // The matrix is one stop, so tab stays put and group navigation is how you leave.
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);

        viewport = std::make_unique<juce::Viewport>();
        intervalPainter = std::make_unique<IntervalPainter>(this);
        viewport->setViewedComponent(intervalPainter.get(), false);

        whatLabel = std::make_unique<juce::Label>("Interval");
        addAndMakeVisible(*whatLabel);

        explLabel = std::make_unique<juce::Label>("Interval");
        explLabel->setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(*explLabel);

        addAndMakeVisible(*viewport);

        setIntervalMode();
    };
    virtual ~IntervalMatrix() = default;

    // One tab stop per switch, on its selected cell.
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<Surge::Widgets::SelectionCollapsingKeyboardFocusTraverser>();
    }

    void setModeLabels(const std::string &what, const std::string &expl)
    {
        whatLabel->setText(what, juce::NotificationType::dontSendNotification);
        explLabel->setText(expl, juce::NotificationType::dontSendNotification);

        // The viewport is the only thing here which takes focus, so it names the region.
        viewport->setTitle(what);
        viewport->setDescription(expl);
    }

    void setRotationMode()
    {
        setModeLabels("Scale Rotation Intervals",
                      "If you shift the scale root to note N, show the interval to note M");
        intervalPainter->mode = IntervalMatrix::IntervalPainter::ROTATION;

        intervalPainter->setSizeFromTuning();
        repaint();
    }

    void setTrueKeyboardMode()
    {
        setModeLabels("True Keyboard Display",
                      "Show intervals between any played keys in realtime");
        intervalPainter->mode = IntervalMatrix::IntervalPainter::TRUE_KEYS;

        intervalPainter->setSizeFromTuning();
        repaint();
    }

    void setIntervalMode()
    {
        setModeLabels(
            "Interval Between Notes",
            "Given any two notes in the loaded scale, show the interval in cents between them");
        intervalPainter->mode = IntervalMatrix::IntervalPainter::INTERV;

        intervalPainter->setSizeFromTuning();
        repaint();
    }

    void setIntervalRelativeMode()
    {
        setModeLabels("Interval to Equal Division",
                      "Given any two notes in the loaded scale, show the distance to the "
                      "equal division interval");
        intervalPainter->mode = IntervalMatrix::IntervalPainter::DIST;

        intervalPainter->setSizeFromTuning();
        repaint();
    }

    std::vector<float> rcents;

    void setTuning(const Tunings::Tuning &t)
    {
        tuning = t;
        setNotesOn(bitset);

        float lastc = 0;
        rcents.clear();
        rcents.push_back(0);
        for (auto &t : t.scale.tones)
        {
            rcents.push_back(t.cents);
            lastc = t.cents;
        }
        for (auto &t : t.scale.tones)
        {
            rcents.push_back(t.cents + lastc);
        }
        intervalPainter->setSizeFromTuning();
        intervalPainter->repaint();
    }

    struct IntervalPainter : public juce::Component, public Surge::GUI::SkinConsumingComponent
    {
        enum Mode
        {
            INTERV,
            DIST,
            ROTATION,
            TRUE_KEYS
        } mode{INTERV};
        IntervalPainter(IntervalMatrix *m) : matrix(m) {}

        static constexpr int cellH{14}, cellW{35};
        void setSizeFromTuning()
        {
            if (mode == TRUE_KEYS)
            {
                setSize(matrix->viewport->getBounds().getWidth() - 4,
                        matrix->viewport->getBounds().getHeight() - 4);
            }
            else
            {
                auto ic = matrix->tuning.scale.count + 2;
                auto nh = ic * cellH;
                auto nw = ic * cellW;

                setSize(nw, nh);
            }
        }

        void paintTrueKeys(juce::Graphics &g)
        {
            namespace clr = Colors::TuningOverlay::Interval;
            g.fillAll(skin->getColor(clr::Background));

            auto &bs = matrix->bitset;

            int numNotes{0};
            for (int i = 0; i < bs.size(); ++i)
                numNotes += bs[i];

            g.setFont(skin->fontManager->getLatoAtSize(9));

            if (numNotes == 0)
            {
                g.setColour(skin->getColor(clr::HeatmapZero));
                return;
            }

            int oct_offset = 1;
            if (matrix->overlay->storage)
                oct_offset = Surge::Storage::getUserDefaultValue(matrix->overlay->storage,
                                                                 Surge::Storage::MiddleC, 1);

            auto bx = getLocalBounds().withTrimmedTop(15).reduced(2);
            auto xpos = bx.getX();
            auto ypos = bx.getY();

            auto colWidth = 45;
            auto rowHeight = 20;

            auto noteName = [oct_offset](int nn) {
                std::string s = get_notename(nn, oct_offset);
                s += " (" + std::to_string(nn) + ")";
                return s;
            };
            {
                int hpos = xpos + 2 * colWidth;
                for (int i = 0; i < bs.size(); ++i)
                {
                    if (bs[i])
                    {
                        g.setColour(skin->getColor(clr::HeatmapZero));
                        g.drawText(noteName(i), hpos, ypos, colWidth, rowHeight,
                                   juce::Justification::centred);
                        hpos += colWidth;
                    }
                }
            }

            ypos += rowHeight;

            auto noteToFreq = [this](auto note) -> float {
                return matrix->tuning.frequencyForMidiNote(note);
            };

            auto noteToPitch = [this](auto note) -> float {
                return matrix->tuning.logScaledFrequencyForMidiNote(note);
            };

            for (int i = 0; i < bs.size(); ++i)
            {
                if (bs[i])
                {
                    auto hpos = xpos;
                    g.setColour(skin->getColor(clr::HeatmapZero));
                    g.drawText(noteName(i), hpos, ypos, colWidth, rowHeight,
                               juce::Justification::centredLeft);
                    hpos += colWidth;
                    g.drawText(fmt::format("{:.2f}Hz", noteToFreq(i)), hpos, ypos, colWidth,
                               rowHeight, juce::Justification::centredLeft);
                    hpos += colWidth;

                    auto pitch0 = noteToPitch(i);

                    for (int j = 0; j < bs.size(); ++j)
                    {
                        if (bs[j])
                        {
                            auto bx = juce::Rectangle<int>(hpos, ypos, colWidth, rowHeight);
                            if (i != j)
                            {
                                g.setColour(skin->getColor(clr::HeatmapZero));
                                g.fillRect(bx);
                                g.setColour(juce::Colours::darkgrey);
                                g.drawRect(bx, 1);
                                g.setColour(skin->getColor(clr::IntervalText));
                                auto pitch = noteToPitch(j);
                                g.drawText(fmt::format("{:.2f}", 1200 * (pitch0 - pitch)), bx,
                                           juce::Justification::centred);
                            }
                            else
                            {
                                g.setColour(juce::Colours::darkgrey);
                                g.fillRect(bx);
                            }
                            hpos += colWidth;
                        }
                    }

                    ypos += rowHeight;
                }
            }
        }
        void paint(juce::Graphics &g) override
        {
            if (!skin)
                return;

            if (mode == TRUE_KEYS)
            {
                paintTrueKeys(g);
                return;
            }
            namespace clr = Colors::TuningOverlay::Interval;
            g.fillAll(skin->getColor(clr::Background));
            auto ic = matrix->tuning.scale.count;
            int mt = ic + 2;
            g.setFont(skin->fontManager->getLatoAtSize(9));
            for (int i = 0; i < mt; ++i)
            {
                bool noi = i > 0 ? matrix->notesOn[i - 1] : false;
                for (int j = 0; j < mt; ++j)
                {
                    bool noj = j > 0 ? matrix->notesOn[j - 1] : false;
                    bool isHovered = false;
                    if ((i == hoverI && j == hoverJ) || (i == 0 && j == hoverJ) ||
                        (i == hoverI && j == 0))
                    {
                        isHovered = true;
                    }
                    auto bx = juce::Rectangle<float>(i * cellW, j * cellH, cellW - 1, cellH - 1);
                    if ((i == 0 || j == 0) && (i + j))
                    {
                        auto no = false;
                        if (i > 0)
                            no = no || matrix->notesOn[i - 1];
                        if (j > 0)
                            no = no || matrix->notesOn[j - 1];

                        if (no)
                            g.setColour(skin->getColor(clr::NoteLabelBackgroundPlayed));
                        else
                            g.setColour(skin->getColor(clr::NoteLabelBackground));
                        g.fillRect(bx);

                        auto lb = std::to_string(i + j - 1);

                        if (isHovered && no)
                            g.setColour(skin->getColor(clr::NoteLabelForegroundHoverPlayed));
                        if (isHovered)
                            g.setColour(skin->getColor(clr::NoteLabelForegroundHover));
                        else if (no)
                            g.setColour(skin->getColor(clr::NoteLabelForegroundPlayed));
                        else
                            g.setColour(skin->getColor(clr::NoteLabelForeground));
                        g.drawText(lb, bx, juce::Justification::centred);
                    }
                    else if (i == j && mode != ROTATION)
                    {
                        g.setColour(juce::Colours::darkgrey);
                        g.fillRect(bx);
                        if (mode == ROTATION && i != 0)
                        {
                            g.setColour(skin->getColor(clr::IntervalSkipped));
                            g.drawText("0", bx, juce::Justification::centred);
                        }
                    }
                    else if (i > j && mode != ROTATION)
                    {
                        auto centsi = 0.0;
                        auto centsj = 0.0;
                        if (i > 1)
                            centsi = matrix->tuning.scale.tones[i - 2].cents;
                        if (j > 1)
                            centsj = matrix->tuning.scale.tones[j - 2].cents;

                        auto cdiff = centsi - centsj;
                        auto disNote = i - j;
                        auto lastTone =
                            matrix->tuning.scale.tones[matrix->tuning.scale.count - 1].cents;
                        auto evenStep = lastTone / matrix->tuning.scale.count;
                        auto desCents = disNote * evenStep;

                        // ToDo: Skin these endpoints
                        if (fabs(cdiff - desCents) < 0.1)
                        {
                            g.setColour(skin->getColor(clr::HeatmapZero));
                        }
                        else if (cdiff < desCents)
                        {
                            // we are flat of even
                            auto dist = std::min((desCents - cdiff) / evenStep, 1.0);
                            auto c1 = skin->getColor(clr::HeatmapNegFar);
                            auto c2 = skin->getColor(clr::HeatmapNegNear);
                            g.setColour(c1.interpolatedWith(c2, 1.0 - dist));
                        }
                        else
                        {
                            auto dist = std::min(-(desCents - cdiff) / evenStep, 1.0);
                            auto b = 1.0 - dist;
                            auto c1 = skin->getColor(clr::HeatmapPosFar);
                            auto c2 = skin->getColor(clr::HeatmapPosNear);
                            g.setColour(c1.interpolatedWith(c2, b));
                        }

                        if (noi && noj)
                        {
                            g.setColour(skin->getColor(clr::NoteLabelBackgroundPlayed));
                        }
                        g.fillRect(bx);

                        auto displayCents = cdiff;
                        if (mode == DIST)
                            displayCents = cdiff - desCents;
                        auto lb = fmt::format("{:.1f}", displayCents);
                        if (isHovered)
                            g.setColour(skin->getColor(clr::IntervalTextHover));
                        else
                            g.setColour(skin->getColor(clr::IntervalText));
                        g.drawText(lb, bx, juce::Justification::centred);
                    }
                    else if (mode == ROTATION && i > 0 && j > 0)
                    {
                        auto centsi = matrix->rcents[j - 1];
                        auto centsj = matrix->rcents[i + j - 2];
                        auto cdiff = centsj - centsi;

                        auto disNote = i - 1;
                        auto lastTone =
                            matrix->tuning.scale.tones[matrix->tuning.scale.count - 1].cents;
                        auto evenStep = lastTone / matrix->tuning.scale.count;
                        auto desCents = disNote * evenStep;

                        juce::Colour bg;
                        if (fabs(cdiff - desCents) < 0.1)
                        {
                            bg = (skin->getColor(clr::HeatmapZero));
                        }
                        else if (cdiff < desCents)
                        {
                            // we are flat of even
                            auto dist = std::min((desCents - cdiff) / evenStep, 1.0);
                            auto r = (1.0 - dist);
                            auto c1 = skin->getColor(clr::HeatmapNegFar);
                            auto c2 = skin->getColor(clr::HeatmapNegNear);
                            bg = (c1.interpolatedWith(c2, r));
                        }
                        else
                        {
                            auto dist = std::min(-(desCents - cdiff) / evenStep, 1.0);
                            auto b = 1.0 - dist;
                            auto c1 = skin->getColor(clr::HeatmapPosFar);
                            auto c2 = skin->getColor(clr::HeatmapPosNear);
                            bg = (c1.interpolatedWith(c2, b));
                        }
                        if (i == mt - 1 || i == 1)
                            bg = skin->getColor(clr::HeatmapZero).withAlpha(0.9f);

                        g.setColour(bg);
                        g.fillRect(bx);

                        juce::Colour fg;
                        if (isHovered)
                            fg = skin->getColor(clr::IntervalTextHover);
                        else
                            fg = skin->getColor(clr::IntervalText);
                        if (i == mt - 1 || i == 1)
                            fg = fg.withAlpha(0.7f);

                        g.setColour(fg);
                        g.drawText(fmt::format("{:.1f}", cdiff), bx, juce::Justification::centred);
                    }
                }
            }
        }

        int hoverI{-1}, hoverJ{-1};

        // Dragging a cell edits the scale, which a read-only editor must not do
        bool isReadOnly() const { return matrix->overlay->mtsMode; }

        juce::Point<float> lastMousePos;
        /*
         * Each row of the grid belongs to one degree, and the left hand header labels it, so
         * that is the degree a right click offers to rotate to. The header row along the top
         * labels itself by column instead, so there we read the column.
         */
        int degreeAt(const juce::Point<float> &here) const
        {
            auto i = (int)std::floor(here.x / cellW);
            auto j = (int)std::floor(here.y / cellH);

            return (j == 0) ? i - 1 : j - 1;
        }

        void mouseDown(const juce::MouseEvent &e) override
        {
            if (mode == TRUE_KEYS || isReadOnly())
            {
                return;
            }

            if (e.mods.isPopupMenu())
            {
                matrix->overlay->showRotationMenu(degreeAt(e.position));
                return;
            }

            if (!Surge::GUI::showCursor(matrix->overlay->storage))
            {
                juce::Desktop::getInstance().getMainMouseSource().enableUnboundedMouseMovement(
                    true);
            }
            lastMousePos = e.position;
        }
        void mouseUp(const juce::MouseEvent &e) override
        {
            // A right click opened the context menu and never captured the mouse, so there is
            // nothing here to undo
            if (mode == TRUE_KEYS || isReadOnly() || e.mods.isPopupMenu())
            {
                return;
            }

            if (!Surge::GUI::showCursor(matrix->overlay->storage))
            {
                juce::Desktop::getInstance().getMainMouseSource().enableUnboundedMouseMovement(
                    false);
                auto p = localPointToGlobal(e.mouseDownPosition);
                juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(p);
            }
            // show
        }
        void mouseDrag(const juce::MouseEvent &e) override
        {
            if (mode == TRUE_KEYS || isReadOnly() || e.mods.isPopupMenu())
            {
                return;
            }

            auto dPos = e.position.getY() - lastMousePos.getY();
            dPos = -dPos;
            auto speed = 0.5;
            if (e.mods.isShiftDown())
                speed = 0.05;
            dPos = dPos * speed;
            lastMousePos = e.position;

            if (mode == ROTATION)
            {
                if (hoverI > 1 && hoverI <= matrix->tuning.scale.count)
                {
                    int tonI = (hoverI - 1 + hoverJ - 2);

                    tonI = tonI % matrix->tuning.scale.count;
                    matrix->overlay->onToneChanged(tonI,
                                                   matrix->tuning.scale.tones[tonI].cents + dPos);
                }
            }
            else
            {
                auto i = hoverI;
                if (i > 1)
                {
                    auto centsi = matrix->tuning.scale.tones[i - 2].cents + dPos;
                    matrix->overlay->onToneChanged(i - 2, centsi);
                }
            }
        }

        void mouseDoubleClick(const juce::MouseEvent &e) override
        {
            // Hover still tracks the grid cells in True Keys, but there is no scale to edit there
            if (mode == TRUE_KEYS || isReadOnly())
            {
                return;
            }

            if (mode == ROTATION)
            {
                if (hoverI > 0 && hoverJ > 0)
                {
                    int tonI = (hoverI - 1 + hoverJ - 1) % matrix->tuning.scale.count;
                    matrix->overlay->onToneChanged(
                        tonI, (hoverI + hoverJ - 1) *
                                  matrix->tuning.scale.tones[matrix->tuning.scale.count - 1].cents /
                                  matrix->tuning.scale.count);
                }
            }
            else
            {
                if (hoverI > 1 && hoverI > hoverJ)
                {
                    int tonI = (hoverI - 2) % matrix->tuning.scale.count;
                    matrix->overlay->onToneChanged(
                        tonI, (hoverI - 1) *
                                  matrix->tuning.scale.tones[matrix->tuning.scale.count - 1].cents /
                                  matrix->tuning.scale.count);
                }
            }
        }
        void mouseEnter(const juce::MouseEvent &e) override { repaint(); }

        void mouseExit(const juce::MouseEvent &e) override
        {
            hoverI = -1;
            hoverJ = -1;
            repaint();

            setMouseCursor(juce::MouseCursor::NormalCursor);
        }

        void mouseMove(const juce::MouseEvent &e) override
        {
            if (setupHoverFrom(e.position))
                repaint();
            if (mode != TRUE_KEYS && !isReadOnly() && hoverI >= 1 &&
                hoverI <= matrix->tuning.scale.count && hoverJ >= 1 &&
                hoverJ <= matrix->tuning.scale.count && hoverI > hoverJ)
            {
                setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
            }
            else
            {
                setMouseCursor(juce::MouseCursor::NormalCursor);
            }
        }

        bool setupHoverFrom(const juce::Point<float> &here)
        {
            int ohi = hoverI, ohj = hoverJ;

            //  auto bx = juce::Rectangle<int>(i * cellW, j * cellH, cellW - 1, cellH - 1);
            // box x is i*cellW to i*cellW + cellW
            // box x / cellW is i to i + 1
            // floor(box x / cellW ) is i
            hoverI = floor(here.x / cellW);
            hoverJ = floor(here.y / cellH);
            if (ohi != hoverI || ohj != hoverJ)
            {
                return true;
            }
            return false;
        }

        IntervalMatrix *matrix;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(IntervalPainter);
    };

    void resized() override
    {
        auto br = getLocalBounds().reduced(2);
        auto tr = br.withHeight(25);
        auto vr = br.withTrimmedTop(25);
        whatLabel->setBounds(tr);
        explLabel->setBounds(tr);
        viewport->setBounds(vr);
        intervalPainter->setSizeFromTuning();
    }

    void onSkinChanged() override
    {
        intervalPainter->setSkin(skin, associatedBitmapStore);
        whatLabel->setFont(skin->fontManager->getLatoAtSize(12, juce::Font::bold));
        explLabel->setFont(skin->fontManager->getLatoAtSize(8));
    }
    std::vector<bool> notesOn;
    std::bitset<128> bitset{0};
    void setNotesOn(const std::bitset<128> &bs)
    {
        bitset = bs;
        notesOn.resize(tuning.scale.count + 1);
        for (int i = 0; i < tuning.scale.count; ++i)
            notesOn[i] = false;
        notesOn[tuning.scale.count] = notesOn[0];

        for (int i = 0; i < 128; ++i)
        {
            if (bitset[i])
            {
                notesOn[tuning.scalePositionForMidiNote(i)] = true;
            }
        }
        intervalPainter->repaint();
        repaint();
    }

    void paint(juce::Graphics &g) override
    {
        if (!skin)
            return;
        g.fillAll(skin->getColor(Colors::TuningOverlay::Interval::Background));
    }

    std::unique_ptr<IntervalPainter> intervalPainter;
    std::unique_ptr<juce::Viewport> viewport;
    std::unique_ptr<juce::Label> whatLabel;
    std::unique_ptr<juce::Label> explLabel;

    Tunings::Tuning tuning;
    TuningOverlay *overlay{nullptr};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(IntervalMatrix);
};

void RadialScaleGraph::mouseMove(const juce::MouseEvent &e)
{
    // The hover highlight only marks a handle to drag
    if (readOnly)
    {
        return;
    }

    int owso = whichSideOfZero;
    int ohsi = hotSpotIndex;
    hotSpotIndex = -1;
    int h = 0;
    for (auto r : screenHotSpots)
    {
        if (r.contains(e.getPosition().toFloat()))
        {
            hotSpotIndex = h;
            if (h == scale.count - 1)
            {
                if (e.position.x < r.getCentreX())
                {
                    whichSideOfZero = -1;
                }
                else
                {
                    whichSideOfZero = 1;
                }
            }
        }
        h++;
    }

    if (hotSpotIndex >= 0)
        wheelHotSpotIndex = hotSpotIndex;

    if (ohsi != hotSpotIndex || owso != whichSideOfZero)
        repaint();
}
void RadialScaleGraph::mouseDown(const juce::MouseEvent &e)
{
    if (readOnly)
    {
        return;
    }

    if (e.mods.isPopupMenu())
    {
        // Node n draws tone n, and away from any node we are on the root, which can only
        // mirror
        onShowRotationMenu(hotSpotIndex + 1);
        return;
    }

    if (hotSpotIndex == -1)
    {
        centsAtMouseDown = 0;
        angleAtMouseDown = 0;
    }
    else
    {
        centsAtMouseDown = scale.tones[hotSpotIndex].cents;
        angleAtMouseDown = toneKnobs[hotSpotIndex + 1]->angle;
        dIntervalAtMouseDown = dInterval;
    }
    lastDragPoint = e.position;
}

void RadialScaleGraph::mouseDrag(const juce::MouseEvent &e)
{
    if (!readOnly && !e.mods.isPopupMenu() && hotSpotIndex != -1)
    {
        float dr = 0;
        auto mdp = e.getMouseDownPosition().toFloat();
        auto xd = mdp.getX();
        auto yd = mdp.getY();
        screenTransformInverted.transformPoint(xd, yd);

        auto mp = e.getPosition().toFloat();
        auto x = mp.getX();
        auto y = mp.getY();
        screenTransformInverted.transformPoint(x, y);

        auto lx = lastDragPoint.getX();
        auto ly = lastDragPoint.getY();
        screenTransformInverted.transformPoint(lx, ly);

        if (displayMode == DisplayMode::RADIAL)
        {
            dr = -sqrt(xd * xd + yd * yd) + sqrt(x * x + y * y);

            auto speed = 0.7;
            if (e.mods.isShiftDown())
                speed = speed * 0.1;
            dr = dr * speed;

            toneKnobs[hotSpotIndex + 1]->angle = angleAtMouseDown + 100 * dr / dIntervalAtMouseDown;
            toneKnobs[hotSpotIndex + 1]->repaint();
            selfEditGuard++;
            if (hotSpotIndex == scale.count - 1 && whichSideOfZero > 0)
            {
                auto ct = e.mods.isShiftDown() ? 0.05 : 1;
                onScaleRescaled(dr > 0 ? ct : -ct);
            }
            else
            {
                onToneChanged(hotSpotIndex, centsAtMouseDown + 100 * dr / dIntervalAtMouseDown);
            }
            selfEditGuard--;
        }
        else
        {
            auto xy2ph = [](auto x, auto y) {
                float res{0};
                if (fabs(x) < 0.001)
                {
                    res = (y > 0) ? 1 : -1;
                }
                else
                {
                    res = atan(y / x) / M_PI;
                    if (x > 0)
                        res = 0.5 - res;
                    else
                        res = 1.5 - res;
                }
                return res / 2.0;
            };
            auto phsDn = xy2ph(xd, yd);
            auto phsMs = xy2ph(x, y);

            toneKnobs[hotSpotIndex + 1]->angle = angleAtMouseDown + 100 * dr / dIntervalAtMouseDown;
            toneKnobs[hotSpotIndex + 1]->repaint();
            selfEditGuard++;
            if (hotSpotIndex == scale.count - 1 && whichSideOfZero > 0)
            {
                auto ct = e.mods.isShiftDown() ? 0.05 : 1;
                onScaleRescaled((ly - y) > 0 ? ct : -ct);
            }
            else if (hotSpotIndex == scale.count - 1)
            {
                auto diff = (y - ly);
                auto ct = e.mods.isShiftDown() ? 0.01 : 0.2;
                onToneChanged(hotSpotIndex, (1.0 + ct * diff) * scale.tones.back().cents);
            }
            else
            {
                onToneChanged(hotSpotIndex, phsMs * scale.tones.back().cents);
            }
            selfEditGuard--;
        }
        lastDragPoint = e.position;
    }
}

void RadialScaleGraph::mouseDoubleClick(const juce::MouseEvent &e)
{
    if (!readOnly && !e.mods.isPopupMenu() && hotSpotIndex != -1)
    {
        auto newCents = (hotSpotIndex + 1) * scale.tones[scale.count - 1].cents / scale.count;
        toneKnobs[hotSpotIndex + 1]->angle = 0;
        toneKnobs[hotSpotIndex + 1]->repaint();
        selfEditGuard++;
        onToneChanged(hotSpotIndex, newCents);
        selfEditGuard--;
    }
}

void RadialScaleGraph::mouseWheelMove(const juce::MouseEvent &event,
                                      const juce::MouseWheelDetails &wheel)
{
    if (!readOnly && wheelHotSpotIndex != -1)
    {
        float delta = wheel.deltaX - (wheel.isReversed ? 1 : -1) * wheel.deltaY;
        if (delta == 0)
            return;

#if MAC
        float speed = 1.2;
#else
        float speed = 0.42666;
#endif
        if (event.mods.isShiftDown())
        {
            speed = speed / 10;
        }

        // This is calibrated to give us reasonable speed on a 0-1 basis from the slider
        // but in this widget '1' is the small motion so speed it up some
        auto dr = speed * delta;

        toneKnobs[wheelHotSpotIndex + 1]->angle =
            toneKnobs[wheelHotSpotIndex + 1]->angle + 100 * dr / dInterval;
        toneKnobs[wheelHotSpotIndex + 1]->repaint();
        auto newCents = scale.tones[wheelHotSpotIndex].cents + 100 * dr / dInterval;

        selfEditGuard++;
        onToneChanged(wheelHotSpotIndex, newCents);
        selfEditGuard--;
    }
}
void RadialScaleGraph::textEditorReturnKeyPressed(juce::TextEditor &editor)
{
    if (readOnly)
    {
        return;
    }

    for (int i = 0; i <= scale.count - 1; ++i)
    {
        if (&editor == toneEditors[i].get())
        {
            selfEditGuard++;
            onToneStringChanged(i, editor.getText().toStdString());
            selfEditGuard--;
        }
    }
}

void RadialScaleGraph::textEditorFocusLost(juce::TextEditor &editor)
{
    editor.setHighlightedRegion(juce::Range(-1, -1));
}

struct SCLKBMDisplay : public juce::Component,
                       Surge::GUI::SkinConsumingComponent,
                       juce::TextEditor::Listener,
                       juce::KeyListener,
                       juce::CodeDocument::Listener
{
    bool keyPressed(const juce::KeyPress &key, juce::Component *originating) override
    {
        return Surge::Widgets::handleControlGroupFocusKey(originating, key);
    }

    // Return submits the generator row you are in, the same as pressing its button.
    void textEditorReturnKeyPressed(juce::TextEditor &editor) override
    {
        if (&editor == evenDivOf.get() || &editor == evenDivInto.get())
        {
            edoGo->onClick();
        }
        else if (&editor == kbmStart.get() || &editor == kbmConstant.get() ||
                 &editor == kbmFreq.get())
        {
            kbmGo->onClick();
        }
    }

    SCLKBMDisplay(TuningOverlay *o) : overlay(o)
    {
        auto newGroup = [](juce::Component &parent, const std::string &title) {
            auto res = std::make_unique<juce::Component>(title);
            res->setAccessible(true);
            res->setTitle(title);
            res->setDescription(title);
            res->setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
            parent.addAndMakeVisible(*res);
            return res;
        };

        auto newControlGroup = [](juce::Component &parent, const std::string &title) {
            auto res = std::make_unique<TuningControlGroup>(title);
            parent.addAndMakeVisible(*res);
            return res;
        };

        sclGroup = newGroup(*this, "Scala Scale");
        kbmGroup = newGroup(*this, "Keyboard Mapping");

        // Tab indents inside a code editor, so these rows need a group stop of their own.
        sclControls = newControlGroup(*sclGroup, "Scale Generator");
        kbmControls = newControlGroup(*kbmGroup, "Mapping Generator");

        sclDocument = std::make_unique<juce::CodeDocument>();
        sclDocument->addListener(this);
        sclTokeniser = std::make_unique<SCLKBMTokeniser>();
        scl = std::make_unique<TuningCodeEditor>(*sclDocument, sclTokeniser.get());
        scl->setLineNumbersShown(false);
        scl->setScrollbarThickness(8);
        scl->setTitle("Scala Scale");
        scl->setDescription("Scala Scale");
        scl->onApply = [this]() { applyEdits(); };
        sclGroup->addAndMakeVisible(*scl);

        kbmDocument = std::make_unique<juce::CodeDocument>();
        kbmDocument->addListener(this);
        kbmTokeniser = std::make_unique<SCLKBMTokeniser>(false);

        kbm = std::make_unique<TuningCodeEditor>(*kbmDocument, kbmTokeniser.get());
        kbm->setLineNumbersShown(false);
        kbm->setScrollbarThickness(8);
        kbm->setTitle("Keyboard Mapping");
        kbm->setDescription("Keyboard Mapping");
        kbm->onApply = [this]() { applyEdits(); };
        kbmGroup->addAndMakeVisible(*kbm);

        auto newTE = [this](juce::Component &parent, const std::string &title,
                            const std::string &initial, const std::string &unit = "") {
            auto res = std::make_unique<TuningTextEditor>(title, unit);
            res->setText(initial, juce::dontSendNotification);
            res->setJustification((juce::Justification::verticallyCentred));
            parent.addAndMakeVisible(*res);
            res->addListener(this);
            res->addKeyListener(this);
            res->setSelectAllWhenFocused(true);
            res->onEscapeKey = [t = res.get()]() { escapeToOverlayWrapper(t); };
            return res;
        };

        auto newL = [](juce::Component &parent, const std::string &s) {
            auto res = std::make_unique<juce::Label>(s, s);
            res->setText(s, juce::dontSendNotification);
            parent.addAndMakeVisible(*res);
            return res;
        };

        evenDivOfL = newL(*sclControls, "Divide");
        evenDivOf = newTE(*sclControls, "Divide", "2");

        evenDivIntoL = newL(*sclControls, "into");
        evenDivInto = newTE(*sclControls, "Into Steps", "12");

        evenDivStepsL = newL(*sclControls, "steps");

        edoGo = std::make_unique<Surge::Widgets::SelfDrawButton>("Generate");
        edoGo->setStorage(overlay->storage);
        edoGo->setHeightOfOneImage(13);
        edoGo->setSkin(skin, associatedBitmapStore);
        edoGo->setTitle("Generate Scale");
        edoGo->setDescription("Generate Scale");
        edoGo->onClick = [this]() {
            auto txt = evenDivOf->getText();

            try
            {
                if (txt.contains(".") || txt.contains(","))
                {
                    auto spanct = std::atof(evenDivOf->getText().toRawUTF8());
                    auto num = std::atoi(evenDivInto->getText().toRawUTF8());

                    this->overlay->onNewSCLKBM(Tunings::evenDivisionOfCentsByM(spanct, num).rawText,
                                               kbmDocument->getAllContent().toStdString());
                }
                else if (txt.contains("/"))
                {
                    auto tt = Tunings::toneFromString(txt.toStdString());
                    auto spanct = tt.cents;
                    auto num = std::atoi(evenDivInto->getText().toRawUTF8());

                    this->overlay->onNewSCLKBM(
                        Tunings::evenDivisionOfCentsByM(spanct, num, txt.toStdString()).rawText,
                        kbmDocument->getAllContent().toStdString());
                }
                else
                {
                    auto span = std::atoi(evenDivOf->getText().toRawUTF8());
                    auto num = std::atoi(evenDivInto->getText().toRawUTF8());

                    this->overlay->onNewSCLKBM(Tunings::evenDivisionOfSpanByM(span, num).rawText,
                                               kbmDocument->getAllContent().toStdString());
                }
            }
            catch (const Tunings::TuningError &e)
            {
                overlay->storage->reportError(e.what(), "Tuning Error");
            }
        };
        sclControls->addAndMakeVisible(*edoGo);
        sclControls->onGenerate = [this]() { edoGo->onClick(); };

        kbmStartL = newL(*kbmControls, "Root:");
        kbmStart = newTE(*kbmControls, "Root Note", "60");

        kbmConstantL = newL(*kbmControls, "Constant:");
        kbmConstant = newTE(*kbmControls, "Constant Note", "69");

        kbmFreqL = newL(*kbmControls, "Freq:");
        kbmFreq = newTE(*kbmControls, "Constant Frequency", "440", "Hz");

        kbmGo = std::make_unique<Surge::Widgets::SelfDrawButton>("Generate");
        kbmGo->setStorage(overlay->storage);
        kbmGo->setHeightOfOneImage(13);
        kbmGo->setSkin(skin, associatedBitmapStore);
        kbmGo->setTitle("Generate Mapping");
        kbmGo->setDescription("Generate Mapping");
        kbmGo->onClick = [this]() {
            auto start = std::atoi(kbmStart->getText().toRawUTF8());
            auto constant = std::atoi(kbmConstant->getText().toRawUTF8());
            auto freq = std::atof(kbmFreq->getText().toRawUTF8());

            try
            {
                this->overlay->onNewSCLKBM(
                    sclDocument->getAllContent().toStdString(),
                    Tunings::startScaleOnAndTuneNoteTo(start, constant, freq).rawText);
            }
            catch (const Tunings::TuningError &e)
            {
                overlay->storage->reportError(e.what(), "Tuning Error");
            }
        };
        kbmControls->addAndMakeVisible(*kbmGo);
        kbmControls->onGenerate = [this]() { kbmGo->onClick(); };
    }

    struct SCLKBMTokeniser : public juce::CodeTokeniser
    {
        enum
        {
            token_Error,
            token_Comment,
            token_Text,
            token_Cents,
            token_Ratio,
            token_Playing
        };

        bool isSCL{false};
        SCLKBMTokeniser(bool s = true) : isSCL(s) {}

        int readNextToken(juce::CodeDocument::Iterator &source) override
        {
            auto firstChar = source.peekNextChar();
            if (firstChar == '!')
            {
                source.skipToEndOfLine();
                return token_Comment;
            }
            if (!isSCL)
            {
                source.skipToEndOfLine();
                return token_Text;
            }
            source.skipWhitespace();
            auto nc = source.nextChar();
            while (nc >= '0' && nc <= '9' && nc)
            {
                nc = source.nextChar();
            }
            source.previousChar(); // in case we are just numbers
            source.skipToEndOfLine();

            auto ln = source.getLine();
            int toneIdx = -1;
            if (toneToLine.find(ln) != toneToLine.end())
            {
                toneIdx = toneToLine[ln];
            }

            if (toneIdx >= 0 && toneIdx < scale.count)
            {
                if (notesOn.size() == scale.count)
                {
                    auto ni = (toneIdx + scale.count + 1) % scale.count;
                    if (notesOn[ni])
                        return token_Playing;
                }
                const auto &tone = scale.tones[toneIdx];
                if (tone.type == Tunings::Tone::kToneCents)
                    return token_Cents;
                if (tone.type == Tunings::Tone::kToneRatio)
                    return token_Ratio;
            }
            return token_Text;
        }

        std::vector<bool> notesOn;
        Tunings::Scale scale;
        std::unordered_map<int, int> toneToLine;
        void setScale(const Tunings::Scale &s)
        {
            scale = s;
            toneToLine.clear();
            int idx = 0;
            for (const auto &t : scale.tones)
            {
                toneToLine[t.lineno] = idx++;
            }
        }

        void setNotesOn(const std::vector<bool> &no) { notesOn = no; }
        juce::CodeEditorComponent::ColourScheme getDefaultColourScheme() override
        {
            struct Type
            {
                const char *name;
                uint32_t colour;
            };

            // clang-format off
            const Type types[] = {
                {"Error", 0xffcc0000},
                {"Comment", 0xffff0000},
                {"Text", 0xFFFF0000},
                {"Cents", 0xFFFF0000},
                {"Ratio", 0xFFFF0000},
                {"Played", 0xFFFF0000 }
            };
            // clang-format on

            juce::CodeEditorComponent::ColourScheme cs;

            for (auto &t : types)
                cs.set(t.name, juce::Colour(t.colour));

            return cs;
        }
    };

    std::vector<bool> notesOn;
    std::bitset<128> bitset{0};
    void setNotesOn(const std::bitset<128> &bs)
    {
        bitset = bs;
        notesOn.resize(tuning.scale.count);
        for (int i = 0; i < tuning.scale.count; ++i)
            notesOn[i] = false;

        for (int i = 0; i < 128; ++i)
        {
            if (bitset[i])
            {
                notesOn[tuning.scalePositionForMidiNote(i)] = true;
            }
        }

        if (sclTokeniser)
            sclTokeniser->setNotesOn(notesOn);
        if (scl)
            scl->retokenise(0, -1);
        repaint();
    }

    std::unique_ptr<juce::CodeDocument> sclDocument, kbmDocument;
    std::unique_ptr<SCLKBMTokeniser> sclTokeniser, kbmTokeniser;

    Tunings::Tuning tuning;

    // We are built before the overlay has storage, so tell the buttons once it arrives.
    void setStorage(SurgeStorage *s)
    {
        edoGo->setStorage(s);
        kbmGo->setStorage(s);
    }

    // Restore the caret, so a retune leaves it where the user was editing.
    static void replaceKeepingCaret(TuningCodeEditor *ed, juce::CodeDocument *doc,
                                    const std::string &text)
    {
        auto pos = ed->getCaretPos();
        auto line = pos.getLineNumber();
        auto col = pos.getIndexInLine();

        doc->replaceAllContent(text);

        // The new text can be shorter, but Position clamps to what the document has.
        ed->moveCaretTo(juce::CodeDocument::Position(*doc, line, col), false);
    }

    void setTuning(const Tunings::Tuning &t)
    {
        tuning = t;
        sclTokeniser->setScale(t.scale);
        replaceKeepingCaret(scl.get(), sclDocument.get(), t.scale.rawText);
        replaceKeepingCaret(kbm.get(), kbmDocument.get(), t.keyboardMapping.rawText);
        setApplyEnabled(false);
    }

    // Save Scale and Export HTML take the text out, and the generator rows only exist to edit
    bool readOnly{false};

    void setReadOnly(bool ro)
    {
        readOnly = ro;
        scl->setDisplayOnly(ro);
        kbm->setDisplayOnly(ro);
        sclControls->setVisible(!ro);
        kbmControls->setVisible(!ro);

        // The overlay sets its mode before its skin, and layout needs the skin's fonts. The
        // first real bounds lay us out anyway.
        if (skin)
        {
            resized();
        }

        repaint();
    }

    // Apply commits the documents, so compare them rather than reading the button state.
    bool hasUnappliedEdits() const
    {
        return sclDocument->getAllContent().toStdString() != tuning.scale.rawText ||
               kbmDocument->getAllContent().toStdString() != tuning.keyboardMapping.rawText;
    }

    void resized() override
    {
        auto w = getWidth();
        auto h = getHeight();

        sclGroup->setBounds(0, 0, w / 2, h);
        kbmGroup->setBounds(w / 2, 0, w - w / 2, h);

        auto b =
            juce::Rectangle<int>(0, 0, w / 2, h).reduced(3, 3).withTrimmedBottom(readOnly ? 0 : 20);

        scl->setBounds(b);
        kbm->setBounds(b);

        auto r = juce::Rectangle<int>(0, h - 21, w / 2, 20);

        sclControls->setBounds(r);
        kbmControls->setBounds(r.withWidth(w - w / 2));

        auto row = r.withZeroOrigin();
        auto s = row.withTrimmedLeft(2);

        auto nxt = [&s](int p) {
            auto q = s.withWidth(p);
            s = s.withTrimmedLeft(p);
            return q.reduced(0, 2);
        };

        evenDivOfL->setBounds(nxt(37));
        evenDivOf->setBounds(nxt(80));
        evenDivIntoL->setBounds(nxt(30));
        evenDivInto->setBounds(nxt(40));
        evenDivStepsL->setBounds(nxt(30));
        edoGo->setBounds(nxt(50));

        s = row.withTrimmedLeft(2);
        kbmStartL->setBounds(nxt(30));
        kbmStart->setBounds(nxt(50));
        kbmConstantL->setBounds(nxt(50));
        kbmConstant->setBounds(nxt(50));
        kbmFreqL->setBounds(nxt(30));
        kbmFreq->setBounds(nxt(50));
        s = s.translated(3, 0);
        kbmGo->setBounds(nxt(50));

        auto teProps = [this](const auto &te) {
            te->setFont(skin->fontManager->getFiraMonoAtSize(9));
            te->setJustification((juce::Justification::verticallyCentred));
            te->setIndents(4, (te->getHeight() - te->getTextHeight()) / 2);
        };

        teProps(evenDivOf);
        teProps(evenDivInto);
        teProps(kbmStart);
        teProps(kbmConstant);
        teProps(kbmFreq);
    }

    void setApplyEnabled(bool b);
    void applyEdits();

    void codeDocumentTextInserted(const juce::String &newText, int insertIndex) override
    {
        setApplyEnabled(true);
    }
    void codeDocumentTextDeleted(int startIndex, int endIndex) override { setApplyEnabled(true); }

    void paint(juce::Graphics &g) override
    {
        namespace clr = Colors::TuningOverlay::SCLKBM;
        g.fillAll(skin->getColor(clr::Background));
        g.setColour(skin->getColor(clr::Editor::Border));
        g.drawRect(getLocalArea(scl.get(), scl->getLocalBounds()).expanded(1), 2);
        g.drawRect(getLocalArea(kbm.get(), kbm->getLocalBounds()).expanded(1), 2);
    }

    // Only the two documents are what Apply commits, so the generator fields leave it alone.
    void textEditorFocusLost(juce::TextEditor &editor) override
    {
        editor.setHighlightedRegion(juce::Range(-1, -1));
    }

    void onSkinChanged() override
    {
        namespace clr = Colors::TuningOverlay::SCLKBM::Editor;
        scl->setColour(juce::CodeEditorComponent::ColourIds::backgroundColourId,
                       skin->getColor(clr::Background));
        kbm->setColour(juce::CodeEditorComponent::ColourIds::backgroundColourId,
                       skin->getColor(clr::Background));
        edoGo->setSkin(skin, associatedBitmapStore);
        kbmGo->setSkin(skin, associatedBitmapStore);
        for (auto t : {scl.get(), kbm.get()})
        {
            auto cs = t->getColourScheme();

            cs.set("Comment", skin->getColor(clr::Comment));
            cs.set("Text", skin->getColor(clr::Text));
            cs.set("Cents", skin->getColor(clr::Cents));
            cs.set("Ratio", skin->getColor(clr::Ratio));
            cs.set("Played", skin->getColor(clr::Played));

            t->setColourScheme(cs);
        }

        namespace qclr = Colors::TuningOverlay::RadialGraph;

        for (const auto &r : {evenDivIntoL.get(), evenDivOfL.get(), evenDivStepsL.get(),
                              kbmStartL.get(), kbmConstantL.get(), kbmFreqL.get()})
        {
            r->setColour(juce::Label::textColourId, skin->getColor(qclr::ToneLabelText));
            r->setFont(skin->fontManager->getLatoAtSize(9));
        }

        for (const auto &r :
             {evenDivInto.get(), evenDivOf.get(), kbmStart.get(), kbmConstant.get(), kbmFreq.get()})
        {
            r->setFont(skin->fontManager->getLatoAtSize(9));

            r->setColour(juce::TextEditor::ColourIds::backgroundColourId,
                         skin->getColor(qclr::ToneLabelBackground));
            r->setColour(juce::TextEditor::ColourIds::outlineColourId,
                         skin->getColor(qclr::ToneLabelBorder));
            r->setColour(juce::TextEditor::ColourIds::focusedOutlineColourId,
                         skin->getColor(qclr::ToneLabelBorder));
            r->setColour(juce::TextEditor::ColourIds::textColourId,
                         skin->getColor(qclr::ToneLabelText));
            r->applyColourToAllText(skin->getColor(qclr::ToneLabelText), true);

            // Work around a buglet that the text editor applies fonts only to newly inserted
            // text after setFont
            auto t = r->getText();
            r->setText("--", juce::dontSendNotification);
            r->setText(t, juce::dontSendNotification);
        }

        scl->setFont(skin->fontManager->getFiraMonoAtSize(9));
        kbm->setFont(skin->fontManager->getFiraMonoAtSize(9));
    }

    std::function<void(const std::string &scl, const std::string &kbl)> onTextChanged =
        [](auto a, auto b) {};

    // One half each: the editor plus its generator row, which is its own group stop.
    std::unique_ptr<juce::Component> sclGroup, kbmGroup;
    std::unique_ptr<TuningControlGroup> sclControls, kbmControls;

    std::unique_ptr<TuningCodeEditor> scl;
    std::unique_ptr<TuningCodeEditor> kbm;
    TuningOverlay *overlay{nullptr};

    std::unique_ptr<juce::Label> evenDivOfL, evenDivIntoL, evenDivStepsL;
    std::unique_ptr<TuningTextEditor> evenDivOf, evenDivInto;
    std::unique_ptr<Surge::Widgets::SelfDrawButton> edoGo;

    std::unique_ptr<juce::Label> kbmStartL, kbmConstantL, kbmFreqL;
    std::unique_ptr<TuningTextEditor> kbmStart, kbmConstant, kbmFreq;
    std::unique_ptr<Surge::Widgets::SelfDrawButton> kbmGo;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SCLKBMDisplay);
};

struct TuningControlArea : public juce::Component,
                           public Surge::GUI::SkinConsumingComponent,
                           public Surge::GUI::IComponentTagValue::Listener
{
    enum tags
    {
        tag_select_tab = 0x475200,
        tag_export_html,
        tag_save_scl,
        tag_apply_sclkbm,
        tag_open_library
    };
    TuningOverlay *overlay{nullptr};
    TuningControlArea(TuningOverlay *ol) : overlay(ol)
    {
        setAccessible(true);
        setTitle("Controls");
        setDescription("Controls");
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
    }

    // One tab stop per switch, on its selected cell.
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<Surge::Widgets::SelectionCollapsingKeyboardFocusTraverser>();
    }

    void resized() override
    {
        if (skin)
            rebuild();
    }

    void rebuild()
    {
        int labelHeight = 12;
        int buttonHeight = 14;
        int numfieldHeight = 12;
        int margin = 2;
        int xpos = 10;

        removeAllChildren();
        auto h = getHeight();

        // Nothing calls showEditor() after a rebuild, so its rules for the mode dependent
        // controls have to be reapplied here
        auto editMode =
            overlay->storage->getPatch().dawExtraState.editor.tuningOverlayState.editMode;

        {
            int marginPos = xpos + margin;
            int btnWidth = 280;
            int ypos = 1 + labelHeight + margin;

            selectL = newL("Edit Mode");
            selectL->setBounds(xpos, 1, 100, labelHeight);
            addAndMakeVisible(*selectL);

            auto editModes = std::vector<std::string>{"Scala",    "Polar",    "Interval",
                                                      "To Equal", "Rotation", "True Keys"};

            selectS = std::make_unique<Surge::Widgets::MultiSwitchSelfDraw>();
            auto btnrect = juce::Rectangle<int>(marginPos, ypos - 1, btnWidth, buttonHeight);

            selectS->setBounds(btnrect);
            selectS->setStorage(overlay->storage);
            selectS->setTitle("Edit Mode");
            selectS->setDescription("Edit Mode");
            selectS->setLabels(editModes);
            selectS->addListener(this);
            selectS->setDraggable(true);
            selectS->setTag(tag_select_tab);
            selectS->setHeightOfOneImage(buttonHeight);
            selectS->setRows(1);
            selectS->setColumns(6);
            selectS->setDraggable(true);
            selectS->setSkin(skin, associatedBitmapStore);
            selectS->setValue(editMode / 5.f);
            selectS->setAccessibleCellLabels(editModes);
            selectS->setExplicitFocusOrder(10);
            addAndMakeVisible(*selectS);
            selectS->setupAccessibility();
            xpos += btnWidth + 10;
        }

        {
            int marginPos = xpos + margin;
            int btnWidth = 65;
            int ypos = 1 + labelHeight + margin;

            actionL = newL("Actions");
            actionL->setBounds(xpos, 1, 100, labelHeight);
            addAndMakeVisible(*actionL);

            auto ma = [&](const std::string &l, tags t, int focusOrder) {
                auto res = std::make_unique<Surge::Widgets::MultiSwitchSelfDraw>();
                auto btnrect = juce::Rectangle<int>(marginPos, ypos - 1, btnWidth, buttonHeight);

                res->setBounds(btnrect);
                res->setStorage(overlay->storage);
                res->setTitle(l);
                res->setDescription(l);
                res->setLabels({l});
                res->addListener(this);
                res->setTag(t);
                res->setHeightOfOneImage(buttonHeight);
                res->setRows(1);
                res->setColumns(1);
                res->setDraggable(false);
                res->setSkin(skin, associatedBitmapStore);
                res->setValue(0);
                res->setExplicitFocusOrder(focusOrder);
                return res;
            };

            savesclS = ma("Save Scale", tag_save_scl, 20);
            addAndMakeVisible(*savesclS);
            marginPos += btnWidth + 5;

            exportS = ma("Export HTML", tag_export_html, 30);
            addAndMakeVisible(*exportS);
            marginPos += btnWidth + 5;

            // Under MTS-ESP there is nothing to load a tuning into and nothing to apply
            libraryS.reset();
            applyS.reset();

            if (!overlay->mtsMode)
            {
                libraryS = ma("Tuning Library", tag_open_library, 40);
                addAndMakeVisible(*libraryS);
                marginPos += btnWidth + 5;

                applyS = ma("Apply", tag_apply_sclkbm, 50);
                addAndMakeVisible(*applyS);
                applyS->setEnabled(applyEnabled);
                applyS->setVisible(editMode == 0);
            }

            xpos += btnWidth + 5;
        }
    }

    // rebuild() destroys applyS, so its enabled state has to live out here.
    bool applyEnabled{false};

    void setApplyEnabled(bool b)
    {
        applyEnabled = b;

        if (applyS)
        {
            applyS->setEnabled(b);
            applyS->repaint();
        }
    }

    std::unique_ptr<juce::Label> newL(const std::string &s)
    {
        auto res = std::make_unique<juce::Label>(s, s);
        res->setText(s, juce::dontSendNotification);
        res->setFont(skin->fontManager->getLatoAtSize(9, juce::Font::bold));
        res->setColour(juce::Label::textColourId, skin->getColor(Colors::MSEGEditor::Text));
        return res;
    }

    void valueChanged(GUI::IComponentTagValue *c) override
    {
        auto tag = (tags)(c->getTag());
        switch (tag)
        {
        case tag_select_tab:
        {
            int m = c->getValue() * 5;
            overlay->showEditor(m);
            selectS->repaint();
        }
        break;
        case tag_save_scl:
        {
            auto *sck = overlay->sclKbmDisplay.get();

            if (sck && sck->hasUnappliedEdits())
            {
                overlay->storage->reportError(
                    "You have unapplied changes in your SCL/KBM. Please apply them before saving!",
                    "Notification");
                break;
            }
            fileChooser = std::make_unique<juce::FileChooser>("Save SCL", juce::File(), "*.scl");
            fileChooser->launchAsync(
                juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                    juce::FileBrowserComponent::warnAboutOverwriting,
                [this](const juce::FileChooser &c) {
                    auto result = c.getResults();

                    if (result.isEmpty() || result.size() > 1)
                    {
                        return;
                    }

                    auto fsp = fs::path{result[0].getFullPathName().toStdString()};
                    fsp = fsp.replace_extension(".scl");

                    std::ofstream ofs(fsp);
                    if (ofs.is_open())
                    {
                        ofs << overlay->tuning.scale.rawText;
                        ofs.close();
                    }
                    else
                    {
                        overlay->storage->reportError(
                            "Unable to save Scala file to " + fsp.u8string() + "!", "Write Error");
                    }
                });
        }
        break;
        case tag_open_library:
        {
            auto path = overlay->storage->datapath / "tuning_library";
            if (!Surge::GUI::openFileOrFolder(path))
            {
                overlay->storage->reportError(
                    "The folder " + path_to_string(path) +
                        " does not exist. It seems that your Surge factory data folder is "
                        "missing.\n\n"
                        "Please run the Surge installer to set up the factory data.",
                    "Load Error");
            }
        }
        break;
        case tag_export_html:
        {
            if (overlay && overlay->editor)
            {
                overlay->editor->showHTML(overlay->editor->tuningToHtml());
            }
        }
        break;
        case tag_apply_sclkbm:
            applySclKbm();
            break;
        }
    }

    // The documents decide whether there is anything to commit, since re-applying identical text
    // would push an undo entry for nothing.
    void applySclKbm()
    {
        auto *sck = overlay->sclKbmDisplay.get();

        if (sck && sck->hasUnappliedEdits())
        {
            // onNewSCLKBM pushes the undo entry, the same as it does for the generators
            sck->onTextChanged(sck->sclDocument->getAllContent().toStdString(),
                               sck->kbmDocument->getAllContent().toStdString());
        }

        // A failed parse leaves the documents diverged, so ask again rather than assuming
        // the commit took. Otherwise the close dialog warns about edits the button says
        // are already applied.
        setApplyEnabled(sck && sck->hasUnappliedEdits());
    }

    std::unique_ptr<juce::Label> selectL, intervalL, actionL;
    std::unique_ptr<Surge::Widgets::MultiSwitchSelfDraw> selectS, intervalS, exportS, savesclS,
        libraryS, applyS;
    std::unique_ptr<juce::FileChooser> fileChooser;

    void paint(juce::Graphics &g) override { g.fillAll(skin->getColor(Colors::MSEGEditor::Panel)); }

    void onSkinChanged() override { rebuild(); }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TuningControlArea);
};

void SCLKBMDisplay::setApplyEnabled(bool b) { overlay->controlArea->setApplyEnabled(b); }

void SCLKBMDisplay::applyEdits() { overlay->controlArea->applySclKbm(); }

TuningOverlay::TuningOverlay()
{
    tuning = Tunings::Tuning(Tunings::evenTemperament12NoteScale(),
                             Tunings::startScaleOnAndTuneNoteTo(60, 60, Tunings::MIDI_0_FREQ * 32));
    tuningKeyboardTableModel = std::make_unique<TuningTableListBoxModel>(this);
    tuningKeyboardTableModel->tuningUpdated(tuning);
    tuningKeyboardTable =
        std::make_unique<TuningTableListBox>("Tuning", tuningKeyboardTableModel.get());
    tuningKeyboardTableModel->setTableListBox(tuningKeyboardTable.get());
    tuningKeyboardTableModel->setupDefaultHeaders(tuningKeyboardTable.get());
    addAndMakeVisible(*tuningKeyboardTable);

    tuningKeyboardTable->getViewport()->setScrollBarsShown(true, false);
    tuningKeyboardTable->getViewport()->setViewPositionProportionately(0.0, 48.0 / 127.0);

    sclKbmDisplay = std::make_unique<SCLKBMDisplay>(this);
    sclKbmDisplay->onTextChanged = [this](const std::string &s, const std::string &k) {
        this->onNewSCLKBM(s, k);
    };

    radialScaleGraph = std::make_unique<RadialScaleGraph>(this->storage);
    radialScaleGraph->onToneChanged = [this](int note, double d) { this->onToneChanged(note, d); };
    radialScaleGraph->onToneStringChanged = [this](int note, const std::string &d) {
        this->onToneStringChanged(note, d);
    };
    radialScaleGraph->onScaleRescaled = [this](double d) { this->onScaleRescaled(d); };
    radialScaleGraph->onScaleRescaledAbsolute = [this](double d) {
        this->onScaleRescaledAbsolute(d);
    };
    radialScaleGraph->onShowRotationMenu = [this](int degree) { this->showRotationMenu(degree); };

    intervalMatrix = std::make_unique<IntervalMatrix>(this);

    controlArea = std::make_unique<TuningControlArea>(this);
    addAndMakeVisible(*controlArea);

    addChildComponent(*sclKbmDisplay);
    sclKbmDisplay->setVisible(true);

    addChildComponent(*radialScaleGraph);
    radialScaleGraph->setVisible(false);

    addChildComponent(*intervalMatrix);
    intervalMatrix->setVisible(false);
}

void TuningOverlay::setStorage(SurgeStorage *s)
{
    storage = s;
    radialScaleGraph->setStorage(s);
    tuningKeyboardTableModel->setStorage(s);
    sclKbmDisplay->setStorage(s);
    bool isOddsoundOnAsClient =
        storage->oddsound_mts_active_as_client && storage->oddsound_mts_client;
    setMTSMode(isOddsoundOnAsClient);
}

TuningOverlay::~TuningOverlay() = default;

void TuningOverlay::resized()
{
    auto t = getTransform().inverted();
    auto h = getHeight();
    auto w = getWidth();

    int kbWidth = 87;
    int ctrlHeight = 35;

    t.transformPoint(w, h);

    tuningKeyboardTable->setBounds(0, 0, kbWidth, h);
    tuningKeyboardTable->getHeader().setColour(
        juce::TableHeaderComponent::ColourIds::highlightColourId, juce::Colours::transparentWhite);

    auto contentArea = juce::Rectangle<int>(kbWidth, 0, w - kbWidth, h - ctrlHeight);

    sclKbmDisplay->setBounds(contentArea);
    radialScaleGraph->setBounds(contentArea);
    intervalMatrix->setBounds(contentArea);
    controlArea->setBounds(kbWidth, h - ctrlHeight, w - kbWidth, ctrlHeight);

    // it's a bit of a hack to put this here but by this point I'm all set up
    if (storage)
    {
        auto mcoff = Surge::Storage::getUserDefaultValue(storage, Surge::Storage::MiddleC, 1);
        tuningKeyboardTableModel->setMiddleCOff(mcoff);

        showEditor(storage->getPatch().dawExtraState.editor.tuningOverlayState.editMode);
    }
}

void TuningOverlay::showEditor(int which)
{
    jassert(which >= 0 && which <= 5);
    if (controlArea->applyS)
    {
        if (which == 0)
            controlArea->applyS->setVisible(true);
        else
            controlArea->applyS->setVisible(false);
    }
    sclKbmDisplay->setVisible(which == 0);
    radialScaleGraph->setVisible(which == 1);
    intervalMatrix->setVisible(which >= 2);
    if (which == 2)
    {
        intervalMatrix->setIntervalMode();
    }
    if (which == 3)
    {
        intervalMatrix->setIntervalRelativeMode();
    }
    if (which == 4)
    {
        intervalMatrix->setRotationMode();
    }
    if (which == 5)
    {
        intervalMatrix->setTrueKeyboardMode();
    }

    if (storage)
    {
        storage->getPatch().dawExtraState.editor.tuningOverlayState.editMode = which;
    }
}

std::optional<std::pair<std::string, std::string>> TuningOverlay::getPreCloseChickenBoxMessage()
{
    if (sclKbmDisplay && sclKbmDisplay->hasUnappliedEdits())
    {
        return std::make_pair("Close Tuning Editor",
                              "Do you really want to close the tuning editor? Any "
                              "changes that were not applied will be lost!");
    }

    return std::nullopt;
}

std::vector<juce::Component *> TuningOverlay::getGroupNavigationComponents()
{
    // Left to right: the tuning table, the editor pane, then the controls. Scala mode
    // splits its pane into scale and the kbm halves. The wrapper drops any group
    // with nothing focusable in it, so the hidden panes and the generator rows hidden in
    // MTS-ESP mode take care of themselves.
    auto *table = tuningKeyboardTable.get();

    if (sclKbmDisplay->isVisible())
    {
        // Each editor and its generator row stand alone here. Listing the halves instead
        // would swallow the rows, since a group is matched by focus anywhere beneath it.
        return {table,
                sclKbmDisplay->scl.get(),
                sclKbmDisplay->sclControls.get(),
                sclKbmDisplay->kbm.get(),
                sclKbmDisplay->kbmControls.get(),
                controlArea.get()};
    }

    if (radialScaleGraph->isVisible())
    {
        return {table, radialScaleGraph.get(), controlArea.get()};
    }

    return {table, intervalMatrix.get(), controlArea.get()};
}

/*
 * Under MTS-ESP the subviews don't offer to edit, but the tuning we show is only a picture of
 * what the source sends, so make certain no stray path writes it into our own tuning either.
 */
void TuningOverlay::onToneChanged(int tone, double newCentsValue)
{
    if (storage && !mtsMode)
    {
        editor->undoManager()->pushTuning(storage->currentTuning);
        storage->currentScale.tones[tone].type = Tunings::Tone::kToneCents;
        storage->currentScale.tones[tone].cents = newCentsValue;
        recalculateScaleText();
    }
}

void TuningOverlay::onScaleRescaled(double scaleBy)
{
    if (!storage || mtsMode)
        return;

    editor->undoManager()->pushTuning(storage->currentTuning);

    /*
     * OK so we want a 1 cent move on top so that is top -> top+1 for scaleBy = 1
     * top ( 1 + x * scaleBy ) = top+1
     * x = top+1/top-1 since scaleBy is 1 in non shift mode
     */
    auto tCents = std::max(storage->currentScale.tones[storage->currentScale.count - 1].cents, 1.0);
    double sFactor = (tCents + 1) / tCents - 1;

    double scale = (1.0 + sFactor * scaleBy);
    // smallest compression is 20 cents
    static constexpr float smallestRepInterval{100};
    if (tCents <= smallestRepInterval && scaleBy < 0)
    {
        scale = smallestRepInterval / tCents;
    }

    for (auto &t : storage->currentScale.tones)
    {
        t.type = Tunings::Tone::kToneCents;
        t.cents *= scale;
    }
    recalculateScaleText();
}

void TuningOverlay::onScaleRescaledAbsolute(double riTo)
{
    if (!storage || mtsMode)
        return;

    editor->undoManager()->pushTuning(storage->currentTuning);

    /*
     * OK so we want a 1 cent move on top so that is top -> top+1 for scaleBy = 1
     * top ( 1 + x * scaleBy ) = top+1
     * x = top+1/top-1 since scaleBy is 1 in non shift mode
     */
    auto tCents = std::max(storage->currentScale.tones[storage->currentScale.count - 1].cents, 1.0);

    double scale = riTo / tCents;
    for (auto &t : storage->currentScale.tones)
    {
        t.type = Tunings::Tone::kToneCents;
        t.cents *= scale;
    }
    recalculateScaleText();
}

void TuningOverlay::onScaleRotated(int degree, bool invert)
{
    if (!storage || mtsMode)
        return;

    editor->undoManager()->pushTuning(storage->currentTuning);

    storage->currentScale = Surge::Tuning::rotateScale(storage->currentScale, degree, invert);
    recalculateScaleText();
}

void TuningOverlay::showRotationMenu(int degree)
{
    if (!storage || mtsMode || !editor)
        return;

    auto menu = juce::PopupMenu();
    auto hurl = SurgeGUIEditor::fullyResolvedHelpURL(
        SurgeGUIEditor::helpURLForSpecial(storage, "tun-menu"));
    auto tcomp = std::make_unique<Surge::Widgets::MenuTitleHelpComponent>("Scale", hurl);

    tcomp->setSkin(skin, associatedBitmapStore);

    auto hment = tcomp->getTitle();

    menu.addCustomItem(-1, std::move(tcomp), nullptr, hment);
    menu.addSeparator();

    menu.addItem(Surge::GUI::toOSCase("Invert Scale"), [this]() { onScaleRotated(0, true); });

    /*
     * Rotating to the root, or to the degree which closes the scale, leaves it exactly where
     * it started, so those degrees offer the mirror on its own.
     */
    if (degree > 0 && degree < storage->currentScale.count)
    {
        menu.addSeparator();

        menu.addItem(Surge::GUI::toOSCase(fmt::format("Rotate Scale to Degree {}", degree)),
                     [this, degree]() { onScaleRotated(degree, false); });
        menu.addItem(
            Surge::GUI::toOSCase(fmt::format("Rotate and Invert Scale to Degree {}", degree)),
            [this, degree]() { onScaleRotated(degree, true); });
    }

    menu.showMenuAsync(editor->popupMenuOptions());
}

void TuningOverlay::onToneStringChanged(int tone, const std::string &newStringValue)
{
    if (storage && !mtsMode)
    {
        editor->undoManager()->pushTuning(storage->currentTuning);
        try
        {
            auto parsed = Tunings::toneFromString(newStringValue);
            storage->currentScale.tones[tone] = parsed;
            recalculateScaleText();
        }
        catch (Tunings::TuningError &e)
        {
            storage->reportError(e.what(), "Tuning Tone Conversion");
        }
    }
}

void TuningOverlay::onNewSCLKBM(const std::string &scl, const std::string &kbm)
{
    if (!storage || mtsMode)
        return;

    try
    {
        auto s = Tunings::parseSCLData(scl);
        auto k = Tunings::parseKBMData(kbm);

        // Only once the text parses, so a rejected edit leaves no undo entry for a tuning
        // that never changed. Still before the retune, since undo restores what we replace.
        editor->undoManager()->pushTuning(storage->currentTuning);

        storage->retuneAndRemapToScaleAndMapping(s, k);
        storage->markHostStateChanged();
        setTuning(storage->currentTuning);
    }
    catch (const Tunings::TuningError &e)
    {
        storage->reportError(e.what(), "Tuning Error");
    }
}

void TuningOverlay::setMidiOnKeys(const std::bitset<128> &keys)
{
    tuningKeyboardTableModel->notesOn = keys;
    tuningKeyboardTable->repaint();
    radialScaleGraph->setNotesOn(keys);
    intervalMatrix->setNotesOn(keys);
    sclKbmDisplay->setNotesOn(keys);
}

void TuningOverlay::recalculateScaleText()
{
    std::ostringstream oss;
    oss << "! Scale generated by tuning editor\n"
        << storage->currentScale.description << "\n"
        << storage->currentScale.count << "\n"
        << "! \n";
    for (int i = 0; i < storage->currentScale.count; ++i)
    {
        auto tn = storage->currentScale.tones[i];
        if (tn.type == Tunings::Tone::kToneRatio)
        {
            oss << tn.ratio_n << "/" << tn.ratio_d << "\n";
        }
        else
        {
            oss << std::fixed << std::setprecision(5) << tn.cents << "\n";
        }
    }

    try
    {
        auto str = oss.str();
        storage->retuneToScale(Tunings::parseSCLData(str));
        storage->markHostStateChanged();
        setTuning(storage->currentTuning);
    }
    catch (const Tunings::TuningError &e)
    {
    }
    resetParentTitle();
}

void TuningOverlay::setTuning(const Tunings::Tuning &t)
{
    tuning = t;
    tuningKeyboardTableModel->tuningUpdated(tuning);
    sclKbmDisplay->setTuning(t);
    radialScaleGraph->setTuning(t);
    intervalMatrix->setTuning(t);

    resetParentTitle();
    repaint();
}

void TuningOverlay::resetParentTitle()
{
    // Under MTS-ESP the scale name is the one the source sends
    setEnclosingParentTitle((mtsMode ? "Tuning Visualizer - " : "Tuning Editor - ") +
                            tuning.scale.name);

    if (getParentComponent())
        getParentComponent()->repaint();
}

void TuningOverlay::onSkinChanged()
{
    tuningKeyboardTableModel->setSkin(skin, associatedBitmapStore);
    tuningKeyboardTable->repaint();

    sclKbmDisplay->setSkin(skin, associatedBitmapStore);
    radialScaleGraph->setSkin(skin, associatedBitmapStore);

    intervalMatrix->setSkin(skin, associatedBitmapStore);

    controlArea->setSkin(skin, associatedBitmapStore);
}

void TuningOverlay::onTearOutChanged(bool isTornOut) { doDnD = isTornOut; }
bool TuningOverlay::isInterestedInFileDrag(const juce::StringArray &files)
{
    if (!doDnD)
        return false;
    if (editor)
        return editor->juceEditor->isInterestedInFileDrag(files);
    return false;
}
void TuningOverlay::filesDropped(const juce::StringArray &files, int x, int y)
{
    if (!doDnD)
        return;
    if (editor)
        editor->juceEditor->filesDropped(files, x, y);
}

void TuningOverlay::setMTSMode(bool isMTSOn)
{
    mtsMode = isMTSOn;

    // The source owns the tuning, so every view can show it but none may edit it
    radialScaleGraph->setReadOnly(isMTSOn);
    sclKbmDisplay->setReadOnly(isMTSOn);

    // Which action buttons exist depends on the mode, and a rebuild is how they change
    if (controlArea && skin)
    {
        controlArea->rebuild();
    }

    resetParentTitle();
    resized();
}

} // namespace Overlays
} // namespace Surge
