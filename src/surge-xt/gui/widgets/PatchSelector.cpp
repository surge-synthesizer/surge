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

#include "PatchSelector.h"
#include "SurgeStorage.h"
#include "SurgeGUIUtils.h"
#include "SurgeGUIEditor.h"
#include "RuntimeFont.h"
#include "UserDefaults.h"
#include "widgets/MenuCustomComponents.h"
#include "overlays/PatchStoreDialog.h"
#include "PatchDB.h"
#include "fmt/core.h"
#include "SurgeJUCEHelpers.h"
#include "AccessibleHelpers.h"
#include "sst/plugininfra/strnatcmp.h"

/*
 * It is an arbitrary number that we set as an ID for patch menu items.
 * It is not necessarily to be unique among all menu items, only among a sub menu, so it can
 * be a constant.
 */
static constexpr int ID_TO_PRESELECT_MENU_ITEMS = 636133;

namespace Surge
{
namespace Widgets
{

struct PatchDBTypeAheadProvider : public TypeAheadDataProvider,
                                  public Surge::GUI::SkinConsumingComponent
{
    SurgeStorage *storage{nullptr};
    PatchSelector *selector{nullptr};

    PatchDBTypeAheadProvider(PatchSelector *s) : selector(s) {}

    std::vector<PatchStorage::PatchDB::patchRecord> lastSearchResult;
    std::vector<int> searchFor(const std::string &s) override
    {
        lastSearchResult = storage->patchDB->queryFromQueryString(s);
        std::vector<int> res(lastSearchResult.size());
        std::iota(res.begin(), res.end(), 0);
        selector->searchUpdated();
        return res;
    }
    std::string textBoxValueForIndex(int idx) override
    {
        if (idx >= 0 && idx < lastSearchResult.size())
            return lastSearchResult[idx].name;
        return "<<ERROR>>";
    }

    std::string accessibleTextForIndex(int idx) override
    {
        if (idx >= 0 && idx < lastSearchResult.size())
            return lastSearchResult[idx].name + " in " + lastSearchResult[idx].cat;
        return "<<ERROR>>";
    }

    int getRowHeight() override { return 28; }
    int getDisplayedRows() override { return 11; }

    juce::Colour rowBg{juce::Colours::white}, hlRowBg{juce::Colours::lightblue},
        rowText{juce::Colours::black}, hlRowText{juce::Colours::red},
        rowSubText{juce::Colours::orange}, hlRowSubText{juce::Colours::hotpink},
        divider{juce::Colours::orchid};

    void paintDataItem(int searchIndex, juce::Graphics &g, int width, int height,
                       bool rowIsSelected) override
    {
        bool isMouseOver = selector->typeAhead->isRowMouseOver(searchIndex);

        g.fillAll(rowBg);
        if (rowIsSelected)
        {
            auto r = juce::Rectangle<int>(0, 0, width, height - 0.5);
            g.setColour(hlRowBg);
            g.fillRect(r);
        }
        else if (isMouseOver)
        {
            auto r = juce::Rectangle<int>(0, 0, width, height - 0.5);
            g.setColour(hlRowBg.withAlpha(0.3f));
            g.fillRect(r);
        }

        auto marginVertical = 3;

        g.setFont(skin->fontManager->getLatoAtSize(11));
        if (searchIndex >= 0 && searchIndex < lastSearchResult.size())
        {
            auto pr = lastSearchResult[searchIndex];
            auto r = juce::Rectangle<int>(4, marginVertical - 2, width - 8, height);
            if (rowIsSelected)
                g.setColour(hlRowText);
            else
                g.setColour(rowText);
            g.drawText(pr.name, r, juce::Justification::topLeft);

            if (rowIsSelected)
                g.setColour(hlRowSubText.withAlpha(0.8f));
            else
                g.setColour(rowSubText.withAlpha(0.8f));
            g.setFont(skin->fontManager->getLatoAtSize(8));

            auto rLower = juce::Rectangle<int>(4, 0, width - 8, height - marginVertical);
            r.translate(0, -marginVertical * 2);
            g.drawText(pr.cat, rLower, juce::Justification::bottomLeft);
            g.drawText(pr.author, rLower, juce::Justification::bottomRight);
        }
        g.setColour(divider.withAlpha(0.8f));
        g.drawLine(0, height - 0.5, width, height - 0.5, 0.5);
    }

    void paintOverChildren(juce::Graphics &g, const juce::Rectangle<int> &bounds) override {}
};

struct PatchSelector::TB : juce::Component
{
    SurgeStorage *storage{nullptr};
    TB(const std::string &s)
    {
        setAccessible(true);
        setWantsKeyboardFocus(true);
        setTitle(s);
        setDescription(s);
    }
    void paint(juce::Graphics &g) override
    {
        /* Useful for debugging
        g.setColour(juce::Colours::blue);
        g.drawRect(getLocalBounds(), 1);
         */
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu() && onMenu())
        {
            return;
        }
        onPress();
    }

    void mouseEnter(const juce::MouseEvent &e) override { onEnterExit(true); }

    void mouseExit(const juce::MouseEvent &e) override { onEnterExit(false); }

    bool keyPressed(const juce::KeyPress &e) override
    {
        auto [action, mod] = Surge::Widgets::accessibleEditAction(e, storage);
        if (action == OpenMenu)
        {
            return onMenu();
        }
        if (action == Return)
        {
            return onPress();
        }
        return false;
    }

    std::function<void(bool)> onEnterExit = [](auto b) {};
    std::function<bool()> onMenu = []() { return false; }, onPress = []() { return false; };

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(
            *this, juce::AccessibilityRole::button,
            juce::AccessibilityActions().addAction(juce::AccessibilityActionType::press,
                                                   [this]() {}));
    }
};

PatchSelector::PatchSelector() : juce::Component(), WidgetBaseMixin<PatchSelector>(this)
{
    patchDbProvider = std::make_unique<PatchDBTypeAheadProvider>(this);
    typeAhead = std::make_unique<Surge::Widgets::TypeAhead>("Patch select", patchDbProvider.get());
    typeAhead->setVisible(false);
    typeAhead->addTypeAheadListener(this);

    addChildComponent(*typeAhead);

    searchButton = std::make_unique<TB>("Open patch search");
    searchButton->onEnterExit = [w = juce::Component::SafePointer(this)](bool b) {
        if (w)
        {
            w->searchHover = b;
            w->favoritesHover = false;
            w->repaint();
        }
    };
    searchButton->onPress = [w = juce::Component::SafePointer(this)]() {
        if (w)
        {
            if (!w->storage->userDataPathValid)
            {
                auto sge = w->firstListenerOfType<SurgeGUIEditor>();
                if (sge)
                    sge->messageBox("Search is not available without a writable user folder!",
                                    "Search Not Available");
            }
            else
            {
                w->typeaheadButtonPressed();
            }
        }
        return true;
    };
    addAndMakeVisible(*searchButton);

    favoriteButton = std::make_unique<TB>("Favorites");
    addAndMakeVisible(*favoriteButton);
    favoriteButton->onEnterExit = [w = juce::Component::SafePointer(this)](bool b) {
        if (w)
        {
            w->searchHover = false;
            w->favoritesHover = b;
            w->repaint();
        }
    };
    favoriteButton->onPress = [w = juce::Component::SafePointer(this)]() {
        if (w)
        {
            if (!w->storage->userDataPathValid)
            {
                auto sge = w->firstListenerOfType<SurgeGUIEditor>();
                if (sge)
                    sge->messageBox("Favorites are not available without a writable user folder!",
                                    "Favorites Not Available");
            }
            else
            {
                w->toggleFavoriteStatus();
            }
        }
        return true;
    };
    favoriteButton->onMenu = [w = juce::Component::SafePointer(this)]() {
        if (w)
        {
            w->showFavoritesMenu();
        }
        return true;
    };

    setWantsKeyboardFocus(true);
};
PatchSelector::~PatchSelector() { typeAhead->removeTypeAheadListener(this); };

void PatchSelector::setStorage(SurgeStorage *s)
{
    storage = s;
    storage->patchDB->initialize();
    patchDbProvider->storage = s;
    searchButton.get()->storage = s;
    favoriteButton.get()->storage = s;
}

void PatchSelector::paint(juce::Graphics &g)
{
    auto pbrowser = getLocalBounds();

    auto cat = getLocalBounds().withTrimmedLeft(3).withWidth(150).withHeight(getHeight() * 0.5);
    auto auth = getLocalBounds();

    if (skin->getVersion() >= 2)
    {
        const int authMargin = 3;
        const int maxAuthWidth = 180;

        cat = cat.translated(0, getHeight() * 0.5);
        auth = auth.withTrimmedRight(authMargin)
                   .withWidth(maxAuthWidth)
                   .translated(getWidth() - maxAuthWidth - authMargin, 0)
                   .withTop(cat.getY())
                   .withHeight(cat.getHeight());
    }
    else
    {
        auth = cat;
        auth = auth.translated(0, pbrowser.getHeight() / 2);

        cat = cat.translated(0, 1);
        auth = auth.translated(0, -1);
    }

    // favorites rect
    {
        juce::Graphics::ScopedSaveState gs(g);
        g.reduceClipRegion(favoritesRect);
        auto img = associatedBitmapStore->getImage(IDB_FAVORITE_BUTTON);
        int yShift = 13 * ((favoritesHover ? 1 : 0) + (isFavorite ? 2 : 0));
        img->drawAt(g, favoritesRect.getX(), favoritesRect.getY() - yShift, 1.0);
    }

    // search rect
    {
        juce::Graphics::ScopedSaveState gs(g);
        g.reduceClipRegion(searchRect);
        auto img = associatedBitmapStore->getImage(IDB_SEARCH_BUTTON);
        int yShift = 13 * ((searchHover ? 1 : 0) + (isTypeaheadSearchOn ? 2 : 0));
        img->drawAt(g, searchRect.getX(), searchRect.getY() - yShift, 1.0);
    }

    // patch name
    if (!isTypeaheadSearchOn)
    {
        auto catsz = SST_STRING_WIDTH_FLOAT(skin->fontManager->displayFont, category);
        auto authsz = SST_STRING_WIDTH_FLOAT(skin->fontManager->displayFont, author);

        auto catszwith =
            SST_STRING_WIDTH_FLOAT(skin->fontManager->displayFont, "Category: " + category);
        auto authszwith = SST_STRING_WIDTH_FLOAT(skin->fontManager->displayFont, "By: " + author);
        auto mainsz = SST_STRING_WIDTH_FLOAT(skin->fontManager->patchNameFont, pname);

        bool useCatAndBy{false}, alignTop{false};

        /*
         * Would the main text overlap with the category or author if we add "Category: " or "By: "?
         * That's the same as if the category with + half the size is less that the width / 2.
         * Add a 3 px extra buffer too just to stop exact hits
         */
        if ((catszwith + mainsz / 2) < getWidth() / 2 - 3 &&
            (authszwith + mainsz / 2) < getWidth() / 2 - 3)
        {
            useCatAndBy = true;
        }

        /*
         * Alternately if the category without and the name clash then the name will
         * draw fitted but since the rectangles overlap we need to push it to the top
         * of the box
         */
        if ((catsz + mainsz / 2) > getWidth() / 2 || (authsz + mainsz / 2) > getWidth() / 2)
        {
            alignTop = true;
        }

        auto pnRect =
            pbrowser.withLeft(searchRect.getRight()).withRight(favoritesRect.getX()).reduced(4, 0);

        g.setFont(skin->fontManager->patchNameFont);

        auto uname = pname;

        if (isDirty)
        {
            uname += "*";
        }

        juce::Colour tc = skin->getColor(Colors::PatchBrowser::TextHover);

        if (!browserHover || tc == juce::Colours::transparentBlack)
        {
            tc = skin->getColor(Colors::PatchBrowser::Text);
        }

        g.setColour(tc);

        g.drawFittedText(uname, pnRect,
                         alignTop ? juce::Justification::centredTop : juce::Justification::centred,
                         1, 0.1);

        // category/author name
        g.setFont(skin->fontManager->displayFont);

        g.drawText((useCatAndBy ? "Category: " : "") + category, cat,
                   juce::Justification::centredLeft);
        g.drawText((useCatAndBy ? "By: " : "") + author, auth,
                   skin->getVersion() >= 2 ? juce::Justification::centredRight
                                           : juce::Justification::centredLeft);
    }

    // search result text
    if (typeAhead->lbox->isVisible())
    {
        auto res = patchDbProvider->lastSearchResult.size();
        std::string txt;

        if (res <= 0)
        {
            txt = "No results";
        }
        else
        {
            txt = fmt::format("{:d} result{:s}", res, (res > 1 ? "s" : ""));
        }

        auto tc = skin->getColor(Colors::PatchBrowser::Text);
        g.setColour(tc);
        g.setFont(skin->fontManager->displayFont);

        auto rect = juce::Rectangle(20, -12, 70, 40);
        g.drawText(txt, rect, juce::Justification::centredLeft);
    }
}

void PatchSelector::resized()
{
    auto fsize = 15;

    favoritesRect = getLocalBounds()
                        .withTrimmedBottom(getHeight() - fsize)
                        .withTrimmedLeft(getWidth() - fsize)
                        .reduced(1, 1)
                        .translated(-2, 1);
    favoriteButton->setBounds(favoritesRect);
    searchRect = getLocalBounds()
                     .withTrimmedBottom(getHeight() - fsize)
                     .withWidth(fsize)
                     .reduced(1, 1)
                     .translated(2, 1);
    searchButton->setBounds(searchRect);

    auto tad = getLocalBounds().reduced(fsize, 0).translated(0, -2);

    typeAhead->setBounds(tad);
}

void PatchSelector::mouseEnter(const juce::MouseEvent &)
{
    browserHover = true;
    repaint();
}

void PatchSelector::mouseMove(const juce::MouseEvent &e)
{
    auto pfh = favoritesHover;
    favoritesHover = false;

    if (favoritesRect.contains(e.position.toInt()))
    {
        browserHover = false;
        favoritesHover = true;
    }

    auto psh = searchHover;
    searchHover = false;

    if (searchRect.contains(e.position.toInt()))
    {
        browserHover = false;
        searchHover = true;
    }

    if (!favoritesHover && !searchHover && !browserHover)
    {
        browserHover = true;
        repaint();
    }

    if (favoritesHover != pfh || searchHover != psh)
    {
        repaint();
    }
}

void PatchSelector::mouseDown(const juce::MouseEvent &e)
{
    if (e.mods.isMiddleButtonDown())
    {
        notifyControlModifierClicked(e.mods);
        return;
    }

    if (favoritesRect.contains(e.position.toInt()))
    {
        if (e.mods.isPopupMenu())
        {
            showFavoritesMenu();
            return;
        }
        else
        {
            toggleFavoriteStatus();
        }
        return;
    }

    if (e.mods.isShiftDown() || searchRect.contains(e.position.toInt()))
    {
        typeaheadButtonPressed();
        return;
    }

    stuckHover = true;
    showClassicMenu(e.mods.isPopupMenu(), e.mods.isCommandDown());
}

void PatchSelector::openPatchBrowser()
{
    auto sge = firstListenerOfType<SurgeGUIEditor>();

    if (sge)
    {
        sge->showOverlay(SurgeGUIEditor::PATCH_BROWSER);
    }
}
void PatchSelector::showClassicMenu(bool single_category, bool userOnly)
{
    auto contextMenu = juce::PopupMenu();
    int main_e = 0;
    bool has_3rdparty = false;
    int last_category = current_category;
    auto patch_cat_size = storage->patch_category.size();
    int tutorialCat = -1, midiPCCat = -1;

    bool anyUser = false;
    for (auto &c : storage->patch_category)
    {
        if (!c.isFactory && c.numberOfPatchesInCategoryAndChildren)
        {
            anyUser = true;
        }
    }
    if (userOnly && !anyUser)
    {
        userOnly = false;
    }

    if (single_category)
    {
        /*
        ** in the init scenario we don't have a category yet. Our two choices are
        ** don't pop up the menu or pick one. I choose to pick one. If I can
        ** find the one called "Init" use that. Otherwise pick 0.
        */
        int rightMouseCategory = current_category;

        if (current_category < 0)
        {
            if (storage->patchCategoryOrdering.size() == 0)
            {
                return;
            }

            for (auto c : storage->patchCategoryOrdering)
            {
                if (_stricmp(storage->patch_category[c].name.c_str(), "Init") == 0)
                {
                    rightMouseCategory = c;
                }
            }

            if (rightMouseCategory < 0)
            {
                rightMouseCategory = storage->patchCategoryOrdering[0];
            }
        }

        // get just the category name and not the path leading to it
        std::string menuName = storage->patch_category[rightMouseCategory].name;

        if (menuName.find_last_of("\\/") != std::string::npos)
        {
            menuName = menuName.substr(menuName.find_last_of("\\/") + 1);
        }

        std::transform(menuName.begin(), menuName.end(), menuName.begin(), ::toupper);

        Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(
            contextMenu, "PATCHES (" + menuName + ")");

        populatePatchMenuForCategory(rightMouseCategory, contextMenu, single_category, main_e,
                                     false);
    }
    else
    {
        bool addedFavorites = false;
        if (!userOnly && patch_cat_size && storage->firstThirdPartyCategory > 0)
        {
            Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(contextMenu,
                                                                            "FACTORY PATCHES");
        }

        for (int i = (userOnly ? storage->firstUserCategory : 0); i < patch_cat_size; i++)
        {
            if (i == storage->firstThirdPartyCategory || i == storage->firstUserCategory)
            {
                std::string txt;
                bool favs = false;

                if (i == storage->firstThirdPartyCategory && storage->firstUserCategory != i)
                {
                    txt = "THIRD PARTY PATCHES";
                    contextMenu.addColumnBreak();
                    Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(contextMenu,
                                                                                    txt);
                }
                else if (anyUser)
                {
                    favs = true;
                    txt = "USER PATCHES";
                    contextMenu.addColumnBreak();
                    Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(contextMenu,
                                                                                    txt);
                }

                if (favs && optionallyAddFavorites(contextMenu, false))
                {
                    contextMenu.addSeparator();
                    addedFavorites = true;
                }
            }

            // remap index to the corresponding category in alphabetical order.
            int c = storage->patchCategoryOrdering[i];

            if (storage->patch_category[c].isFactory &&
                storage->patch_category[c].name == "Tutorials")
            {
                tutorialCat = c;
            }
            else if (!storage->patch_category[c].isFactory &&
                     storage->patch_category[c].name == storage->midiProgramChangePatchesSubdir)
            {
                midiPCCat = c;
            }
            else
            {
                populatePatchMenuForCategory(c, contextMenu, single_category, main_e, true);
            }
        }

        if (!addedFavorites)
        {
            optionallyAddFavorites(contextMenu, true);
        }
    }

    if (midiPCCat >= 0 &&
        storage->patch_category[midiPCCat].numberOfPatchesInCategoryAndChildren > 0)
    {
        contextMenu.addSeparator();
        populatePatchMenuForCategory(midiPCCat, contextMenu, single_category, main_e, true);
    }

    contextMenu.addColumnBreak();
    Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(contextMenu, "FUNCTIONS");

    auto sge = firstListenerOfType<SurgeGUIEditor>();

    Surge::GUI::addMenuItemWithShortcut(
        contextMenu, Surge::GUI::toOSCase("Initialize Patch"),
        sge->getShortcutDescription(Surge::GUI::KeyboardActions::INITIALIZE_PATCH),
        [this]() { loadInitPatch(); });

    // Loading a patch straight off disk leaves current_category at -1 and current_patch stale,
    // since such a patch has no entry in the patch list to point at. There is nothing sensible to
    // store as the default patch in that case, so grey the item out rather than indexing the
    // category vector at -1.
    const bool canSetDefaultPatch =
        current_patch >= 0 && current_patch < storage->patch_list.size() && current_category >= 0 &&
        current_category < storage->patch_category.size();

    contextMenu.addItem(
        Surge::GUI::toOSCase("Set Current Patch as Default"), canSetDefaultPatch, false, [this]() {
            Surge::Storage::updateUserDefaultValue(storage, Surge::Storage::InitialPatchName,
                                                   storage->patch_list[current_patch].name);

            Surge::Storage::updateUserDefaultValue(storage, Surge::Storage::InitialPatchCategory,
                                                   storage->patch_category[current_category].name);

            Surge::Storage::updateUserDefaultValue(
                storage, Surge::Storage::InitialPatchCategoryType,
                storage->patch_category[current_category].isFactory ? "Factory" : "User");

            storage->initPatchName = Surge::Storage::getUserDefaultValue(
                storage, Surge::Storage::InitialPatchName, "Init Saw");
            storage->initPatchCategory = Surge::Storage::getUserDefaultValue(
                storage, Surge::Storage::InitialPatchCategory, "Templates");
            storage->initPatchCategoryType = Surge::Storage::getUserDefaultValue(
                storage, Surge::Storage::InitialPatchCategoryType, "Factory");
        });

    contextMenu.addSeparator();

    if (sge)
    {
        Surge::GUI::addMenuItemWithShortcut(
            contextMenu, Surge::GUI::toOSCase("Save Patch"),
            sge->getShortcutDescription(Surge::GUI::KeyboardActions::SAVE_PATCH),
            [this, sge]() { sge->showOverlay(SurgeGUIEditor::SAVE_PATCH); });

        contextMenu.addItem(Surge::GUI::toOSCase("Load Patch from File..."), [this, sge]() {
            auto patchPath = storage->userPatchesPath;

            patchPath = Surge::Storage::getUserDefaultPath(storage, Surge::Storage::LastPatchPath,
                                                           patchPath);

            sge->fileChooser = std::make_unique<juce::FileChooser>(
                "Select Patch to Load", juce::File(path_to_string(patchPath)), "*.fxp");

            sge->fileChooser->launchAsync(
                juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this, patchPath, sge](const juce::FileChooser &c) {
                    sge->undoManager()->pushPatch();
                    auto ress = c.getResults();
                    if (ress.size() != 1)
                        return;

                    auto res = c.getResult();
                    auto rString = res.getFullPathName().toStdString();

                    std::cout << "queuePatchFileLoad: " << rString << std::endl;
                    sge->queuePatchFileLoad(rString);

                    auto dir =
                        string_to_path(res.getParentDirectory().getFullPathName().toStdString());

                    if (dir != patchPath)
                    {
                        Surge::Storage::updateUserDefaultPath(storage,
                                                              Surge::Storage::LastPatchPath, dir);
                    }
                });
        });

        contextMenu.addSeparator();

        if (isUser)
        {
            contextMenu.addItem(Surge::GUI::toOSCase("Rename Patch..."), [this, sge]() {
                sge->showOverlay(SurgeGUIEditor::SAVE_PATCH, [this,
                                                              sge](Overlays::OverlayComponent *co) {
                    auto psd = dynamic_cast<Surge::Overlays::PatchStoreDialog *>(co);
                    if (!psd)
                        return;
                    psd->setIsRename(true);
                    psd->setEnclosingParentTitle("Rename Patch");
                    const auto priorPath = storage->patch_list[current_patch].path;
                    psd->onOK = [this, sge, priorPath](const fs::path &savedPath) {
                        /*
                         * The save above has already queued the new path for indexing, so
                         * queueing the removal of the old one behind it is correctly ordered
                         * by construction. That means we can remove the file immediately
                         * instead of waiting for the indexer to drain first, and we don't
                         * need a full rescan for the database to notice it is gone.
                         */
                        bool respelled = false;

                        try
                        {
                            if (fs::exists(priorPath) && fs::equivalent(priorPath, savedPath))
                            {
                                // saved over itself, for example to change only the comment
                                if (priorPath.filename() == savedPath.filename())
                                {
                                    return;
                                }

                                // only the letter case is new, so the save kept the old file name
                                fs::rename(priorPath, savedPath);
                                respelled = true;
                            }
                            else
                            {
                                fs::remove(priorPath);
                            }
                        }
                        catch (const fs::filesystem_error &e)
                        {
                            std::ostringstream oss;
                            oss << "Experienced filesystem error while renaming patch " << e.what();
                            storage->reportError(oss.str(), "Filesystem Error");
                            return;
                        }

                        storage->patchDB->erasePatchByPath(priorPath.u8string());
                        storage->refresh_patchlist();

                        if (respelled)
                        {
                            // the save could not queue the new path, as it was not in the list yet
                            storage->initializePatchDb(true);
                        }

                        // removing the old file can shift the index the save has just set
                        for (int i = 0; i < storage->patch_list.size(); ++i)
                        {
                            if (storage->patch_list[i].path == savedPath)
                            {
                                sge->synth->patchid = i;
                                sge->synth->current_category_id = storage->patch_list[i].category;
                                break;
                            }
                        }
                    };
                });
            });

            contextMenu.addItem(Surge::GUI::toOSCase("Delete Patch"), [this, sge]() {
                auto onOk = [this]() {
                    const auto path = storage->patch_list[current_patch].path;

                    try
                    {
                        fs::remove(path);
                    }
                    catch (const fs::filesystem_error &e)
                    {
                        std::ostringstream oss;
                        oss << "Experienced filesystem error while deleting patch " << e.what();
                        storage->reportError(oss.str(), "Filesystem Error");
                        return;
                    }

                    // Tell the database directly rather than making it rescan to find out
                    storage->patchDB->erasePatchByPath(path.u8string());
                    storage->refresh_patchlist();
                    isUser = false;
                };

                sge->alertOKCancel("Delete Patch",
                                   std::string("Do you really want to delete\n") +
                                       storage->patch_list[current_patch].path.u8string() +
                                       "?\nThis cannot be undone!",
                                   onOk);
            });
        }

        contextMenu.addSeparator();

#if INCLUDE_PATCH_BROWSER
        Surge::GUI::addMenuItemWithShortcut(
            contextMenu, Surge::GUI::toOSCase("Patch Database..."),
            sge->getShortcutDescription(Surge::GUI::KeyboardActions::TOGGLE_PATCH_BROWSER),
            [this, sge]() { sge->showOverlay(SurgeGUIEditor::PATCH_BROWSER); });
#endif
    }

    contextMenu.addItem(Surge::GUI::toOSCase("Refresh Patch Browser"),
                        [this]() { this->storage->refresh_patchlist(); });

    contextMenu.addSeparator();

    if (current_patch >= 0 && current_patch < storage->patch_list.size() &&
        storage->patch_list[current_patch].category >= storage->firstUserCategory)
    {
        Surge::GUI::addRevealFile(contextMenu, storage->patch_list[current_patch].path);
    }

    contextMenu.addItem(Surge::GUI::toOSCase("Open User Patches Folder..."),
                        [this]() { Surge::GUI::openFileOrFolder(this->storage->userPatchesPath); });

    contextMenu.addItem(Surge::GUI::toOSCase("Open Factory Patches Folder..."), [this]() {
        Surge::GUI::openFileOrFolder(this->storage->datapath / "patches_factory");

        if (!Surge::GUI::openFileOrFolder(this->storage->datapath / "patches_factory"))
        {
            storage->reportError(
                "The folder " + path_to_string(storage->datapath) +
                    " does not exist. It seems that your Surge factory patches folder is "
                    "missing.\n\n"
                    "Please run the Surge installer to set up the factory patches.",
                "Load Error");
        }
    });

    contextMenu.addItem(Surge::GUI::toOSCase("Open Third Party Patches Folder..."), [this]() {
        if (!Surge::GUI::openFileOrFolder(this->storage->datapath / "patches_3rdparty"))
        {
            storage->reportError(
                "The folder " + path_to_string(storage->datapath) +
                    " does not exist. It seems that your Surge third party patches folder is "
                    "missing.\n\n"
                    "Please run the Surge installer to set up the third party patches.",
                "Load Error");
        }
    });

    // Only offered once periodic backups have actually written something, so people who never
    // turned the option on don't get a menu entry pointing at a folder that isn't there. The
    // error_code overload, since the throwing one would take an unreadable or disconnected path
    // and turn it into an exception thrown while building a menu.
    std::error_code ec;

    if (fs::is_directory(storage->userBackupsPath, ec))
    {
        contextMenu.addItem(Surge::GUI::toOSCase("Open Backups Folder..."), [this]() {
            Surge::GUI::openFileOrFolder(this->storage->userBackupsPath);
        });
    }

    contextMenu.addSeparator();

    populateBackupsMenu(contextMenu);

    if (tutorialCat >= 0)
    {
        populatePatchMenuForCategory(tutorialCat, contextMenu, single_category, main_e, true);
    }

    if (sge)
    {
        contextMenu.addSeparator();

        auto hu = sge->helpURLForSpecial("patch-browser");
        auto lurl = hu;

        if (hu != "")
        {
            lurl = sge->fullyResolvedHelpURL(hu);
        }

        auto hmen = std::make_unique<Surge::Widgets::MenuTitleHelpComponent>("Patch Browser", lurl);

        hmen->setSkin(skin, associatedBitmapStore);
        hmen->setCentered(false);
        auto hment = hmen->getTitle();
        contextMenu.addCustomItem(-1, std::move(hmen), nullptr, hment);
    }

    auto o = juce::PopupMenu::Options();

    if (sge)
    {
        o = sge->popupMenuOptions(getBounds().getBottomLeft())
                .withInitiallySelectedItem(ID_TO_PRESELECT_MENU_ITEMS);
    }

    contextMenu.showMenuAsync(o, [that = juce::Component::SafePointer(this)](int) {
        if (that)
        {
            that->stuckHover = false;
            that->endHover();
        }
    });
}

bool PatchSelector::optionallyAddFavorites(juce::PopupMenu &p, bool addColumnBreak,
                                           bool addToSubMenu)
{
    auto &favs = storage->favoritesOrdering;

    if (favs.empty())
    {
        return false;
    }

    if (addColumnBreak)
    {
        p.addColumnBreak();
        Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(p, "FAVORITES");
    }

    if (addToSubMenu)
    {
        auto subMenu = juce::PopupMenu();

        for (auto idx : favs)
        {
            subMenu.addItem(juce::CharPointer_UTF8(storage->patch_list[idx].name.c_str()),
                            [this, idx]() { this->loadPatchWithDirtyCheck(idx, true); });
        }

        subMenu.addSeparator();
        subMenu.addItem(Surge::GUI::toOSCase("Export favorites to..."),
                        [this]() { exportFavorites(); });
        subMenu.addItem(Surge::GUI::toOSCase("Load favorites from..."),
                        [this]() { importFavorites(); });

        p.addSubMenu("Favorites", subMenu);
    }
    else
    {
        for (auto idx : favs)
        {
            p.addItem(juce::CharPointer_UTF8(storage->patch_list[idx].name.c_str()),
                      [this, idx]() { this->loadPatchWithDirtyCheck(idx, true); });
        }
        p.addSeparator();
        p.addItem(Surge::GUI::toOSCase("Export favorites to..."), [this]() { exportFavorites(); });
        p.addItem(Surge::GUI::toOSCase("Load favorites from..."), [this]() { importFavorites(); });
    }

    return true;
}

void PatchSelector::exportFavorites()
{
    auto favoritesCallback = [this](const juce::FileChooser &c) {
        auto isSubDir = [](auto p, auto root) {
            while (p != fs::path() && p != p.parent_path())
            {
                if (p == root)
                {
                    return true;
                }
                p = p.parent_path();
            }
            return false;
        };

        auto result = c.getResults();

        if (result.isEmpty() || result.size() > 1)
        {
            return;
        }

        auto fsp = fs::path{result[0].getFullPathName().toStdString()};
        fsp = fsp.replace_extension(".surgefav");

        std::ofstream ofs(fsp);

        for (auto p : storage->patch_list)
        {
            if (p.isFavorite)
            {
                auto q = p.path;
                if (isSubDir(q, storage->datapath))
                {
                    q = q.lexically_relative(storage->datapath);
                    ofs << "FACTORY:" << q.u8string() << std::endl;
                }
                else if (isSubDir(q, storage->userPatchesPath))
                {
                    q = q.lexically_relative(storage->userPatchesPath);
                    ofs << "USER:" << q.u8string() << std::endl;
                }
            }
        }
        ofs.close();
    };
    auto sge = firstListenerOfType<SurgeGUIEditor>();
    if (!sge)
        return;
    sge->fileChooser =
        std::make_unique<juce::FileChooser>("Export Favorites", juce::File(), "*.surgefav");
    sge->fileChooser->launchAsync(juce::FileBrowserComponent::saveMode |
                                      juce::FileBrowserComponent::canSelectFiles |
                                      juce::FileBrowserComponent::warnAboutOverwriting,
                                  favoritesCallback);
}

void PatchSelector::importFavorites()
{
    auto importCallback = [this](const juce::FileChooser &c) {
        auto result = c.getResults();

        if (result.isEmpty() || result.size() > 1)
        {
            return;
        }

        auto fsp = fs::path{result[0].getFullPathName().toStdString()};
        fsp = fsp.replace_extension(".surgefav");

        std::ifstream ifs(fsp);

        std::set<fs::path> imports;

        for (std::string line; getline(ifs, line);)
        {
            if (line.find("FACTORY:") == 0)
            {
                auto q = storage->datapath / fs::path(line.substr(std::string("FACTORY:").size()));
                imports.insert(q);
            }
            else if (line.find("USER:") == 0)
            {
                auto q =
                    storage->userPatchesPath / fs::path(line.substr(std::string("USER:").size()));
                imports.insert(q);
            }
        }

        int i = 0;
        auto sge = firstListenerOfType<SurgeGUIEditor>();
        if (!sge)
            return;
        bool refresh = false;
        for (auto p : storage->patch_list)
        {
            if (!p.isFavorite && imports.find(p.path) != imports.end())
            {
                sge->setSpecificPatchAsFavorite(i, true);
                refresh = true;
            }
            i++;
        }

        if (refresh)
            sge->queue_refresh = true;

        ifs.close();
    };
    auto sge = firstListenerOfType<SurgeGUIEditor>();
    if (!sge)
        return;
    sge->fileChooser =
        std::make_unique<juce::FileChooser>("Import Favorites", juce::File(), "*.surgefav");
    sge->fileChooser->launchAsync(juce::FileBrowserComponent::canSelectFiles, importCallback);
}

/*
 * Fills in one level of the periodic patch backups tree: the backups sitting directly in dir, then
 * a submenu per subdirectory. It recurses because a patch category can itself be nested, as third
 * party patches are - Malfunction/Leads and the like - and the backup writer mirrors those levels
 * as real directories. Sorted the same way the rest of the patch browser is, so that backups read
 * like every other menu here rather than in reverse.
 *
 * added counts what went in. The return says whether the backup currently loaded is somewhere in
 * this branch, so the caller can tick and preselect its way down to it.
 */
static bool addBackupsFromDir(const fs::path &dir, juce::PopupMenu &into, SurgeGUIEditor *sge,
                              const fs::path &loaded, int &added)
{
    std::vector<fs::path> files, subdirs;

    try
    {
        for (const auto &f : fs::directory_iterator(dir))
        {
            if (fs::is_directory(f))
            {
                subdirs.push_back(f.path());
            }
            else if (_stricmp(path_to_string(f.path().extension()).c_str(), ".fxp") == 0)
            {
                files.push_back(f.path());
            }
        }
    }
    catch (const fs::filesystem_error &)
    {
        return false;
    }

    auto byName = [](const fs::path &a, const fs::path &b) {
        return strnatcasecmp(path_to_string(a.filename()).c_str(),
                             path_to_string(b.filename()).c_str()) < 0;
    };

    std::sort(files.begin(), files.end(), byName);
    std::sort(subdirs.begin(), subdirs.end(), byName);

    bool anyChecked = false;

    for (const auto &f : files)
    {
        auto name = path_to_string(f.stem());

        // storage->lastLoadedPatch is set to the file path by both file load paths, so this is
        // how a backup - which has no patch list entry to point at - gets its checkmark.
        const bool isLoaded = !loaded.empty() && f == loaded;

        anyChecked |= isLoaded;

        // Loading a backup is a patch load like any other, so it warns over unsaved changes and
        // lands on the undo stack (queuePatchFileLoad pushes it). Not as a preset though: a backup
        // is Surge's own patch coming home, so the name and category it carries are the right ones.
        auto item = juce::PopupMenu::Item(juce::CharPointer_UTF8(name.c_str()))
                        .setEnabled(true)
                        .setTicked(isLoaded)
                        .setAction([sge, f]() {
                            sge->loadPatchWithDirtyCheck(
                                [sge, f]() { sge->queuePatchFileLoad(f.u8string(), false); });
                        });

        if (isLoaded)
        {
            item.setID(ID_TO_PRESELECT_MENU_ITEMS);
        }

        into.addItem(item);

        if (++added % 32 == 0)
        {
            into.addColumnBreak();
        }
    }

    for (const auto &d : subdirs)
    {
        juce::PopupMenu sub;
        int inSub = 0;
        const bool checkedKid = addBackupsFromDir(d, sub, sge, loaded, inSub);

        if (inSub > 0)
        {
            auto name = path_to_string(d.filename());

            if (checkedKid)
            {
                into.addSubMenu(juce::CharPointer_UTF8(name.c_str()), sub, true, nullptr, true,
                                ID_TO_PRESELECT_MENU_ITEMS);
                anyChecked = true;
            }
            else
            {
                into.addSubMenu(juce::CharPointer_UTF8(name.c_str()), sub);
            }

            added++;
        }
    }

    return anyChecked;
}

bool PatchSelector::populateBackupsMenu(juce::PopupMenu &contextMenu)
{
    auto sge = firstListenerOfType<SurgeGUIEditor>();

    if (!sge)
    {
        return false;
    }

    /*
     * The backups folder deliberately lives outside the patch library, so it is never walked by
     * refresh_patchlist() and never lands in the patch database. That keeps timestamped backups
     * out of the categories and out of patch search, at the price of having to list the folder
     * live, here, every time the menu opens.
     */
    std::error_code ec;

    if (!fs::is_directory(storage->userBackupsPath, ec))
    {
        return false;
    }

    juce::PopupMenu backupsMenu;
    int total = 0;
    const bool anyChecked = addBackupsFromDir(storage->userBackupsPath, backupsMenu, sge,
                                              storage->lastLoadedPatch, total);

    if (total == 0)
    {
        return false;
    }

    if (anyChecked)
    {
        contextMenu.addSubMenu(Surge::GUI::toOSCase("Backups"), backupsMenu, true, nullptr, true,
                               ID_TO_PRESELECT_MENU_ITEMS);
    }
    else
    {
        contextMenu.addSubMenu(Surge::GUI::toOSCase("Backups"), backupsMenu);
    }

    return true;
}

bool PatchSelector::populatePatchMenuForCategory(int c, juce::PopupMenu &contextMenu,
                                                 bool single_category, int &main_e, bool rootCall)
{
    bool amIChecked = false;
    PatchCategory cat = storage->patch_category[c];

    // stop it going in the top menu which is a straight iteration
    if (rootCall && !cat.isRoot)
    {
        return false;
    }

    // don't do empty categories
    if (cat.numberOfPatchesInCategoryAndChildren == 0)
    {
        return false;
    }

    int splitcount = 256;

    // Go through the whole patch list in alphabetical order and filter
    // out only the patches that belong to the current category.
    std::vector<int> ctge;

    for (auto p : storage->patchOrdering)
    {
        if (storage->patch_list[p].category == c)
        {
            ctge.push_back(p);
        }
    }

    // Divide categories with more entries than splitcount into subcategories f.ex. bass (1, 2) etc
    int n_subc = 1 + (std::max(2, (int)ctge.size()) - 1) / splitcount;

    for (int subc = 0; subc < n_subc; subc++)
    {
        std::string name;
        juce::PopupMenu availMenu;
        juce::PopupMenu *subMenu;

        if (single_category)
        {
            subMenu = &contextMenu;
        }
        else
        {
            subMenu = &availMenu;
        }

        int sub = 0;

        for (int i = subc * splitcount; i < std::min((subc + 1) * splitcount, (int)ctge.size());
             i++)
        {
            int p = ctge[i];

            name = storage->patch_list[p].name;

            bool thisCheck = false;

            // current_category is -1 when the loaded patch came from a file rather than from the
            // patch list - a periodic backup, a Load Patch from File, a drag and drop - in which
            // case current_patch still points at whatever was loaded before it. Ticking that would
            // claim we are sitting on a patch we are not.
            if (p == current_patch && current_category >= 0)
            {
                thisCheck = true;
                amIChecked = true;
            }

            bool isFav = storage->patch_list[p].isFavorite;
            auto item = juce::PopupMenu::Item(name).setEnabled(true).setTicked(thisCheck).setAction(
                [this, p]() { this->loadPatchWithDirtyCheck(p); });

            if (thisCheck)
                item.setID(ID_TO_PRESELECT_MENU_ITEMS);

            if (isFav && associatedBitmapStore)
            {
                auto img = associatedBitmapStore->getImage(IDB_FAVORITE_MENU_ICON);
                if (img && img->getDrawableButUseWithCaution())
                    item.setImage(img->getDrawableButUseWithCaution()->createCopy());
            }
            subMenu->addItem(item);
            sub++;

            if (sub != 0 && sub % 32 == 0)
            {
                subMenu->addColumnBreak();

                if (single_category)
                {
                    Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(*subMenu, "");
                }
            }
        }

        for (auto &childcat : cat.children)
        {
            // this isn't the best approach but it works
            int idx = 0;

            for (auto &cc : storage->patch_category)
            {
                if (cc.name == childcat.name && cc.internalid == childcat.internalid)
                {
                    break;
                }

                idx++;
            }

            bool checkedKid = populatePatchMenuForCategory(idx, *subMenu, false, main_e, false);

            if (checkedKid)
            {
                amIChecked = true;
            }
        }

        // get just the category name and not the path leading to it
        std::string menuName = storage->patch_category[c].name;

        if (menuName.find_last_of(PATH_SEPARATOR) != std::string::npos)
        {
            menuName = menuName.substr(menuName.find_last_of(PATH_SEPARATOR) + 1);
        }

        if (n_subc > 1)
        {
            name = fmt::format("{} {}", menuName, subc + 1);
        }
        else
        {
            name = menuName;
        }

        if (!single_category)
        {
            if (amIChecked)
                contextMenu.addSubMenu(name, *subMenu, true, nullptr, amIChecked,
                                       ID_TO_PRESELECT_MENU_ITEMS);
            else
                contextMenu.addSubMenu(name, *subMenu, true, nullptr, amIChecked);
        }

        main_e++;
    }

    return amIChecked;
}

void PatchSelector::loadPatch(int id) { loadPatch(id, false); }

void PatchSelector::loadPatchWithDirtyCheck(int id, bool fromFavorites)
{
    auto sge = firstListenerOfType<SurgeGUIEditor>();

    if (sge)
    {
        sge->loadPatchWithDirtyCheck([this, id, fromFavorites]() { loadPatch(id, fromFavorites); });
    }
    else
    {
        loadPatch(id, fromFavorites);
    }
}

void PatchSelector::loadPatch(int id, bool fromFavorites)
{
    if (id >= 0)
    {
        auto sge = firstListenerOfType<SurgeGUIEditor>();
        if (sge)
        {
            sge->undoManager()->pushPatch();
            sge->synth->patchSelectedFromFavorites = fromFavorites;
        }

        enqueue_sel_id = id;
        notifyValueChanged();
    }
}

void PatchSelector::loadInitPatch()
{
    const auto id = storage->findInitPatchIndex();

    if (id >= 0)
    {
        loadPatch(id);
    }
}

int PatchSelector::getCurrentPatchId() const { return current_patch; }

int PatchSelector::getCurrentCategoryId() const { return current_category; }

void PatchSelector::itemSelected(int providerIndex, bool dontCloseTypeAhead)
{
    auto sr = patchDbProvider->lastSearchResult[providerIndex];
    auto sge = firstListenerOfType<SurgeGUIEditor>();

    if (dontCloseTypeAhead)
        toggleTypeAheadSearch(false);

    if (sge)
    {
        sge->queuePatchFileLoad(sr.file);
    }
}

void PatchSelector::itemFocused(int providerIndex)
{
#if WINDOWS
    auto sge = firstListenerOfType<SurgeGUIEditor>();
    if (!sge)
        return;

    auto sr = patchDbProvider->lastSearchResult[providerIndex];
    auto doAcc = Surge::Storage::getUserDefaultValue(
        storage, Surge::Storage::UseNarratorAnnouncementsForPatchTypeahead, true);
    if (doAcc)
    {
        sge->enqueueAccessibleAnnouncement(sr.name + " in " + sr.cat);
    }
#endif
}

void PatchSelector::idle() { wasTypeaheadCanceledSinceLastIdle = false; }

void PatchSelector::typeaheadCanceled()
{
    wasTypeaheadCanceledSinceLastIdle = true;
    toggleTypeAheadSearch(false);
}

void PatchSelector::onSkinChanged()
{
    auto transBlack = juce::Colours::black.withAlpha(0.f);
    typeAhead->setColour(juce::TextEditor::outlineColourId, transBlack);
    typeAhead->setColour(juce::TextEditor::backgroundColourId, transBlack);
    typeAhead->setColour(juce::TextEditor::focusedOutlineColourId, transBlack);
    typeAhead->setFont(skin->fontManager->patchNameFont);
    typeAhead->setIndents(4, (typeAhead->getHeight() - typeAhead->getTextHeight()) / 2);

    typeAhead->setColour(juce::TextEditor::textColourId,
                         skin->getColor(Colors::Dialog::Entry::Text));
    typeAhead->setColour(juce::TextEditor::highlightedTextColourId,
                         skin->getColor(Colors::Dialog::Entry::Text));
    typeAhead->setColour(juce::TextEditor::highlightColourId,
                         skin->getColor(Colors::Dialog::Entry::Focus));

    typeAhead->setColour(Surge::Widgets::TypeAhead::ColourIds::borderid,
                         skin->getColor(Colors::PatchBrowser::TypeAheadList::Border));
    typeAhead->setColour(Surge::Widgets::TypeAhead::ColourIds::emptyBackgroundId,
                         skin->getColor(Colors::PatchBrowser::TypeAheadList::Background));

    patchDbProvider->rowBg = skin->getColor(Colors::PatchBrowser::TypeAheadList::Background);
    patchDbProvider->rowText = skin->getColor(Colors::PatchBrowser::TypeAheadList::Text);
    patchDbProvider->hlRowBg =
        skin->getColor(Colors::PatchBrowser::TypeAheadList::HighlightBackground);
    patchDbProvider->hlRowText = skin->getColor(Colors::PatchBrowser::TypeAheadList::HighlightText);
    patchDbProvider->rowSubText = skin->getColor(Colors::PatchBrowser::TypeAheadList::SubText);
    patchDbProvider->hlRowSubText =
        skin->getColor(Colors::PatchBrowser::TypeAheadList::HighlightSubText);
    patchDbProvider->divider = skin->getColor(Colors::PatchBrowser::TypeAheadList::Separator);

    patchDbProvider->setSkin(skin, associatedBitmapStore);
}

void PatchSelector::toggleTypeAheadSearch(bool b)
{
    isTypeaheadSearchOn = b;
    auto *sge = firstListenerOfType<SurgeGUIEditor>();

    if (isTypeaheadSearchOn)
    {
        bool enable = true;
        auto txt = pname;
        if (!typeAhead->lastSearch.empty())
            txt = typeAhead->lastSearch;

        storage->initializePatchDb();

        if (storage->patchDB->numberOfJobsOutstanding() > 0)
        {
            enable = false;
            txt = "Updating patch database: " +
                  std::to_string(storage->patchDB->numberOfJobsOutstanding()) + " items left";
        }

        bool patchStickySearchbox = Surge::Storage::getUserDefaultValue(
            storage, Surge::Storage::RetainPatchSearchboxAfterLoad, true);

        typeAhead->dismissMode = patchStickySearchbox
                                     ? TypeAhead::DISMISS_ON_CMD_RETURN_RETAIN_ON_RETURN
                                     : TypeAhead::DISMISS_ON_RETURN_RETAIN_ON_CMD_RETURN;

        typeAhead->setJustification(juce::Justification::centred);
        typeAhead->setIndents(4, (typeAhead->getHeight() - typeAhead->getTextHeight()) / 2);
        typeAhead->setText(txt, juce::NotificationType::dontSendNotification);

        if (!typeAhead->isVisible() && sge)
        {
            sge->vkbForward++;
        }

        typeAhead->setVisible(true);
        typeAhead->setEnabled(enable);

        Surge::GUI::grabKeyboardFocusIfAllowed(typeAhead.get());
        typeAhead->selectAll();

        if (!enable)
        {
            juce::Timer::callAfterDelay(250, [that = juce::Component::SafePointer(this)]() {
                if (that)
                    that->enableTypeAheadIfReady();
            });
        }
        else
        {
            typeAhead->searchAndShowListBox();
        }
    }
    else
    {
        if (typeAhead->isVisible() && sge)
        {
            sge->vkbForward--;
        }

        typeAhead->closeListBox();
        typeAhead->setVisible(false);
    }
    repaint();
    return;
}

void PatchSelector::enableTypeAheadIfReady()
{
    if (!isTypeaheadSearchOn)
        return;

    bool enable = true;
    auto txt = pname;
    if (!typeAhead->lastSearch.empty())
        txt = typeAhead->lastSearch;

    if (storage->patchDB->numberOfJobsOutstanding() > 0)
    {
        enable = false;
        txt = "Updating patch database: " +
              std::to_string(storage->patchDB->numberOfJobsOutstanding()) + " items left";
    }

    bool patchStickySearchbox = Surge::Storage::getUserDefaultValue(
        storage, Surge::Storage::RetainPatchSearchboxAfterLoad, true);

    typeAhead->dismissMode = patchStickySearchbox
                                 ? TypeAhead::DISMISS_ON_CMD_RETURN_RETAIN_ON_RETURN
                                 : TypeAhead::DISMISS_ON_RETURN_RETAIN_ON_CMD_RETURN;

    typeAhead->setText(txt, juce::NotificationType::dontSendNotification);
    typeAhead->setEnabled(enable);

    if (enable)
    {
        Surge::GUI::grabKeyboardFocusIfAllowed(typeAhead.get());
        typeAhead->selectAll();
        typeAhead->searchAndShowListBox();
    }
    else
    {
        juce::Timer::callAfterDelay(250, [that = juce::Component::SafePointer(this)]() {
            if (that)
                that->enableTypeAheadIfReady();
        });
    }
}

bool PatchSelector::keyPressed(const juce::KeyPress &key)
{
    if (isTypeaheadSearchOn && storage->patchDB->numberOfJobsOutstanding() > 0)
    {
        // Any keypress while we are waiting is ignored other than perhaps escape
        if (key.getKeyCode() == juce::KeyPress::escapeKey)
        {
            toggleTypeAheadSearch(false);
            repaint();
        }
        return true;
    }

    auto [action, mod] = Surge::Widgets::accessibleEditAction(key, storage);

    if (action == OpenMenu)
    {
        showClassicMenu(false, key.getModifiers().isCommandDown());
        return true;
    }

    if (action == Return)
    {
        showClassicMenu(false, key.getModifiers().isCommandDown());
        return true;
    }

    return false;
}

class PatchSelectorAH : public juce::AccessibilityHandler
{
  public:
    explicit PatchSelectorAH(PatchSelector *sel)
        : selector(sel),
          juce::AccessibilityHandler(*sel, juce::AccessibilityRole::label,
                                     juce::AccessibilityActions()
                                         .addAction(juce::AccessibilityActionType::press,
                                                    [sel] { sel->showClassicMenu(); })
                                         .addAction(juce::AccessibilityActionType::showMenu,
                                                    [sel] { sel->showClassicMenu(); }),
                                     {std::make_unique<PatchSelectorValueInterface>(sel)})
    {
    }

  private:
    class PatchSelectorValueInterface : public juce::AccessibilityTextValueInterface
    {
      public:
        explicit PatchSelectorValueInterface(PatchSelector *sel) : selector(sel) {}

        bool isReadOnly() const override { return true; }
        juce::String getCurrentValueAsString() const override
        {
            return selector->getPatchNameAccessibleValue();
        }
        void setValueAsString(const juce::String &) override {}

      private:
        PatchSelector *selector;

        //==============================================================================
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PatchSelectorValueInterface)
    };

    PatchSelector *selector;

    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PatchSelectorAH)
};

std::unique_ptr<juce::AccessibilityHandler> PatchSelector::createAccessibilityHandler()
{
    return std::make_unique<PatchSelectorAH>(this);
}

void PatchSelector::searchUpdated()
{
    outstandingSearches++;
    auto cb = [ptr = juce::Component::SafePointer(this)]() {
        if (ptr)
        {
            ptr->outstandingSearches--;
            if (ptr->isTypeaheadSearchOn && ptr->outstandingSearches == 0)
            {
                auto sge = ptr->firstListenerOfType<SurgeGUIEditor>();
                if (sge)
                {
                    auto items = ptr->patchDbProvider->lastSearchResult.size();
                    auto ann =
                        fmt::format("Found {} patches; press down arrow to navigate!", items);
                    sge->enqueueAccessibleAnnouncement(ann);
                }
            }
        }
    };
    juce::Timer::callAfterDelay(1.0 * 1000, cb);
}

void PatchSelector::typeaheadButtonPressed()
{
    if (wasTypeaheadCanceledSinceLastIdle)
    {
        toggleTypeAheadSearch(false);
    }
    else
    {
        toggleTypeAheadSearch(!isTypeaheadSearchOn);
    }
}

void PatchSelector::setIsFavorite(bool b)
{
    isFavorite = b;
    favoriteButton->setTitle(b ? "Remove from Favorites" : "Add to Favorites");
    favoriteButton->setDescription(b ? "Remove from Favorites" : "Add to Favorites");
    if (favoriteButton->getAccessibilityHandler())
    {
        favoriteButton->getAccessibilityHandler()->notifyAccessibilityEvent(
            juce::AccessibilityEvent::titleChanged);
    }
    repaint();
}

void PatchSelector::showFavoritesMenu()
{
    juce::PopupMenu menu;

    Surge::Widgets::MenuCenteredBoldLabel::addToMenuAsSectionHeader(menu, "FAVORITES");

    auto haveFavs = optionallyAddFavorites(menu, false, false);

    if (haveFavs)
    {
        auto sge = firstListenerOfType<SurgeGUIEditor>();

        stuckHover = true;
        menu.showMenuAsync(sge->popupMenuOptions(favoritesRect.getBottomLeft()),
                           [that = juce::Component::SafePointer(this)](int) {
                               if (that)
                               {
                                   that->stuckHover = false;
                                   that->endHover();
                               }
                           });
    }
}

void PatchSelector::toggleFavoriteStatus()
{
    setIsFavorite(!isFavorite);
    auto sge = firstListenerOfType<SurgeGUIEditor>();

    if (sge)
    {
        sge->setPatchAsFavorite(pname, isFavorite);
        repaint();
    }
}
} // namespace Widgets
} // namespace Surge