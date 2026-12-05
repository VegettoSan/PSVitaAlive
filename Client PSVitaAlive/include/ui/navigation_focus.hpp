#pragma once

#include <cstdint>

namespace psvitaalive::ui {

enum class FocusZone { Catalog, Header, Tabs, Footer };
enum class FocusDirection { Left, Right, Up, Down };

// Catalog selection is owned by the existing grid/detail navigation. Chrome
// focus never replaces it, so a round-trip preserves the selected application.
class NavigationFocus {
public:
    FocusZone zone = FocusZone::Catalog;
    int index = 0;
    bool visible = true;

    void touch() { visible = false; catalog(); }
    void controller() { visible = true; }
    // Touch returns to the content zone but hides controller chrome. Keep
    // the logical app index separate from whether its card is highlighted.
    bool catalogCardFocused(bool catalogPanelActive) const {
        return zone == FocusZone::Catalog && catalogPanelActive;
    }
    void catalog() { zone = FocusZone::Catalog; index = 0; }

    // Stable header slots: search, clear, filters, account (last three conditional).
    static constexpr bool headerAvailable(int i, bool clear, bool filters, bool account=false) {
        return i == 0 || (i == 1 && clear) || (i == 2 && filters) || (i == 3 && account);
    }
    void normalize(bool clear, bool filters, int tabs, bool updates=false, bool account=false) {
        if (zone == FocusZone::Header && !headerAvailable(index, clear, filters, account))
            index = 0;
        if (zone == FocusZone::Tabs && (index < 0 || index >= tabs))
            index = 0;
        if (zone == FocusZone::Footer && (index < 0 || index > 4 || (index == 4 && !updates)))
            index = index == 4 ? 2 : 0;
    }
    void header() { zone = FocusZone::Header; index = 0; }
    void tab(int active) { zone = FocusZone::Tabs; index = active; }
    void footer(int selected = 0) { zone = FocusZone::Footer; index = selected; }

    void cycle() {
        // START always advances from the actual focus zone. Tabs belong to
        // the upper/header section for this three-section cycle.
        if (zone == FocusZone::Catalog) footer();
        else if (zone == FocusZone::Footer) header();
        else catalog();
    }

    // Only called for chrome; the catalog's existing movement stays intact.
    void move(FocusDirection d, bool clear, bool filters, int activeTab, int tabs, bool updates=false, bool account=false) {
        normalize(clear, filters, tabs, updates, account);
        switch (zone) {
        case FocusZone::Header:
            if (d == FocusDirection::Down) tab(activeTab);
            else if (d == FocusDirection::Left || d == FocusDirection::Right) {
                const int step = d == FocusDirection::Left ? -1 : 1;
                for (int next = index + step; next >= 0 && next <= 3; next += step)
                    if (headerAvailable(next, clear, filters, account)) { index = next; break; }
            }
            break;
        case FocusZone::Tabs:
            if (d == FocusDirection::Up) header();
            else if (d == FocusDirection::Down) catalog();
            else if (d == FocusDirection::Left && index > 0) --index;
            else if (d == FocusDirection::Right && index + 1 < tabs) ++index;
            break;
        case FocusZone::Footer:
            if (d == FocusDirection::Up) catalog();
            else if (d == FocusDirection::Left && index > 0) index=index==4?1:index==2&&updates?4:index-1;
            else if (d == FocusDirection::Right && index!=3) index=index==4?2:index==1&&updates?4:index+1;
            break;
        case FocusZone::Catalog: break;
        }
    }
};

// Shared update-manager button geometry. Empty gaps and disabled actions
// are deliberately non-interactive; never fall through to Update All.
enum class UpdateFooterAction { None, Back, Select, OpenApp, Selection, All };
struct UpdateFooterSlot { int x,w; };
inline constexpr UpdateFooterSlot kUpdateFooter[]={{20,156},{188,170},{370,170},{552,188},{752,188}};
inline constexpr int kUpdateFooterY=478,kUpdateFooterH=44;
constexpr UpdateFooterAction updateFooterActionAt(int x,int y,bool canOpen,bool canSelection,bool canAll) {
    if(y<kUpdateFooterY || y>=kUpdateFooterY+kUpdateFooterH)return UpdateFooterAction::None;
    for(int i=0;i<5;++i) {
        const auto& b=kUpdateFooter[i];
        if(x<b.x || x>=b.x+b.w)continue;
        switch(i) {
        case 0:return UpdateFooterAction::Back;
        case 1:return UpdateFooterAction::Select;
        case 2:return canOpen?UpdateFooterAction::OpenApp:UpdateFooterAction::None;
        case 3:return canSelection?UpdateFooterAction::Selection:UpdateFooterAction::None;
        case 4:return canAll?UpdateFooterAction::All:UpdateFooterAction::None;
        }
    }
    return UpdateFooterAction::None;
}

// Shared vertical navigation for the download manager (D-pad and left
// stick are merged before sampling). Opposite inputs are neutral. A held
// direction repeats at a bounded rate; never replay missed repeats.
class QueueVerticalNavigation {
public:
    int sample(bool up, bool down, uint64_t now, bool blocked=false) {
        const int direction = up == down ? 0 : (up ? -1 : 1);
        if (blocked) {
            previous_ = direction;
            repeatAt_ = 0;
            return 0;
        }
        if (!direction) {
            previous_ = 0;
            repeatAt_ = 0;
            return 0;
        }
        if (direction != previous_) {
            previous_ = direction;
            repeatAt_ = now + 330000ULL;
            return direction;
        }
        if (repeatAt_ && now >= repeatAt_) {
            repeatAt_ = now + 130000ULL;
            return direction;
        }
        return 0;
    }
    void reset() { previous_ = 0; repeatAt_ = 0; }
private:
    int previous_ = 0;
    uint64_t repeatAt_ = 0;
};

} // namespace psvitaalive::ui
