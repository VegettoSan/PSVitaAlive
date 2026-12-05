#include "ui/controller_input.hpp"
#include "ui/search_keyboard.hpp"
#include "ui/community_comment_layout.hpp"
#include "ui/skin_hints.hpp"
#include "localization/localization.hpp"

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/threadmgr.h>
#include <vita2d.h>

#include <algorithm>
#include <psp2/kernel/clib.h>
#include <cmath>
#include <cstdlib>

namespace psvitaalive::ui {
namespace {
constexpr int kScreenW = 960;
constexpr int kScreenH = 544;
constexpr int kPanelX = 46;
constexpr int kPanelY = 14;
constexpr int kPanelW = 868;
constexpr int kPanelH = 516;
constexpr int kKeyGap = 7;
constexpr int kActionW = 91;
constexpr int kInnerMargin = 22;
// Symmetric inner margins: 22 px on the left of QWERTY, 22 px on
// the right of the action rail. Exactly 7 px between both sections.
constexpr int kRowX = kPanelX + kInnerMargin;
constexpr int kActionX = kPanelX + kPanelW - kInnerMargin - kActionW;
constexpr int kRowW = kActionX - kKeyGap - kRowX;
static_assert(kRowX + kRowW + kKeyGap == kActionX,
              "QWERTY must not overlap the action rail");
static_assert(kRowX - kPanelX == kPanelX + kPanelW - kActionX - kActionW,
              "Keep balanced margins inside the keyboard modal");
constexpr int kRowTop = 202;
constexpr int kInputY = kPanelY+48, kInputH = 100, kPreviewRows = 3, kPitch = 30;
constexpr int kRowHeight = 57;
constexpr int kRowGap = 9;
constexpr uint64_t kAnimationUs = 230000ULL;
size_t utf8Chars(const std::string& s) {
    size_t n=0;
    for(unsigned char c:s) if((c&0xC0)!=0x80) ++n;
    return n;
}
std::string limitUtf8(const std::string& s,size_t limit) {
    if(utf8Chars(s)<=limit) return s;
    size_t i=0,chars=0;
    while(i<s.size() && chars<limit) {
        ++i;
        while(i<s.size() && ((unsigned char)s[i]&0xC0)==0x80) ++i;
        ++chars;
    }
    return s.substr(0,i);
}

uint64_t timeUs() { return sceKernelGetSystemTimeWide(); }
float smooth(float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    return t * t * (3.f - 2.f*t);
}
} // namespace

bool SearchKeyboard::open(const std::string& initial, const std::string& title,
                          size_t maxCharacters, bool confidential, bool multiline) {
    if (active_) return false;
    maxCharacters_ = std::max<size_t>(1,std::min<size_t>(700,maxCharacters));
    confidential_=confidential;multiline_=multiline&&!confidential;
    previewFocused_=touchPreview_=false;
    previewOffset_=previewLimit_=0;previewDirty_=true;previewLines_.clear();
    input_ = confidential_?std::string{}:limitUtf8(initial,maxCharacters_);
    if(!multiline_)std::replace(input_.begin(),input_.end(),'\n',' ');
    title_ = title.empty() ? ::psvitaalive::L("KEYBOARD_SEARCH_TITLE") : title;
    numbers_ = more_ = shift_ = false;
    closing_ = accepted_ = ready_ = eraseHeld_ = false;
    focused_ = 0;
    lastInputSource_ = InputSource::None;
    touchBackspace_ = -1;
    openedAtUs_ = timeUs();
    closeAtUs_ = nextNavUs_ = nextEraseUs_ = 0;
    lastNav_ = 0;
    ::psvitaalive::ui::discardClientControllerActions();
    SceTouchData touch{};
    touchWasDown_ = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) > 0 &&
                    touch.reportNum > 0;
    active_ = true;
    rebuild();
    return true;
}

void SearchKeyboard::addRow(std::initializer_list<Definition> defs, int row) {
    int weights = 0;
    for (const Definition& d : defs) weights += d.weight;
    const int total = kRowW - kKeyGap * ((int)defs.size() - 1);
    int x = kRowX, i = 0;
    for (const Definition& d : defs) {
        const int w = (++i == (int)defs.size()) ? kRowX + kRowW - x :
                      total * d.weight / weights;
        keys_.push_back({d.label, d.character, d.action,
                         x, kRowTop + row * (kRowHeight + kRowGap),
                         w, kRowHeight, row});
        x += w + kKeyGap;
    }
}

void SearchKeyboard::rebuild() {
    keys_.clear();
    using A = Action;
    if (!numbers_) {
        addRow({{"Q",'q',A::Character,1},{"W",'w',A::Character,1},
                {"E",'e',A::Character,1},{"R",'r',A::Character,1},
                {"T",'t',A::Character,1},{"Y",'y',A::Character,1},
                {"U",'u',A::Character,1},{"I",'i',A::Character,1},
                {"O",'o',A::Character,1},{"P",'p',A::Character,1}},0);
        addRow({{"A",'a',A::Character,1},{"S",'s',A::Character,1},
                {"D",'d',A::Character,1},{"F",'f',A::Character,1},
                {"G",'g',A::Character,1},{"H",'h',A::Character,1},
                {"J",'j',A::Character,1},{"K",'k',A::Character,1},
                {"L",'l',A::Character,1}},1);
        addRow({{"Z",'z',A::Character,1},{"X",'x',A::Character,1},
                {"C",'c',A::Character,1},{"V",'v',A::Character,1},
                {"B",'b',A::Character,1},{"N",'n',A::Character,1},
                {"M",'m',A::Character,1},{"?",'?',A::Character,1},
                {"!",'!',A::Character,1}},2);
        if(multiline_)addRow({{"123",0,A::Numbers,3},{"SPACE",0,A::Space,6},
                {".",'.',A::Character,2},{"↵",0,A::Newline,2}},3);
        else addRow({{"123",0,A::Numbers,3},{"SPACE",0,A::Space,8},
                {".",'.',A::Character,2}},3);
    } else {
        addRow({{"1",'1',A::Character,1},{"2",'2',A::Character,1},
                {"3",'3',A::Character,1},{"4",'4',A::Character,1},
                {"5",'5',A::Character,1},{"6",'6',A::Character,1},
                {"7",'7',A::Character,1},{"8",'8',A::Character,1},
                {"9",'9',A::Character,1},{"0",'0',A::Character,1}},0);
        if (!more_) {
            addRow({{"!",'!',A::Character,1},{"@",'@',A::Character,1},
                    {"#",'#',A::Character,1},{"$",'$',A::Character,1},
                    {"%",'%',A::Character,1},{"&",'&',A::Character,1},
                    {"*",'*',A::Character,1},{"(",'(',A::Character,1},
                    {")",')',A::Character,1}},1);
            addRow({{":",':',A::Character,1},{"/",'/',A::Character,1},
                    {"\\",'\\',A::Character,1},{"_",'_',A::Character,1},
                    {"-",'-',A::Character,1},{"+",'+',A::Character,1},
                    {"=",'=',A::Character,1},{"?",'?',A::Character,1},
                    {".",'.',A::Character,1}},2);
        } else {
            addRow({{"[",'[',A::Character,1},{"]",']',A::Character,1},
                    {"{",'{',A::Character,1},{"}",'}',A::Character,1},
                    {"<",'<',A::Character,1},{">",'>',A::Character,1},
                    {"~",'~',A::Character,1},{"^",'^',A::Character,1},
                    {"|",'|',A::Character,1}},1);
            addRow({{";",';',A::Character,1},{"'",'\'',A::Character,1},
                    {"\\\"",'"',A::Character,1},{"`",'`',A::Character,1},
                    {",",',',A::Character,1},{"?",'?',A::Character,1},
                    {"/",'/',A::Character,1},{"@",'@',A::Character,1},
                    {"_", '_',A::Character,1}},2);
        }
        if(multiline_)addRow({{"ABC",0,A::Letters,3},{"MORE",0,A::More,3},
                {"SPACE",0,A::Space,6},{".",'.',A::Character,2},{"↵",0,A::Newline,2}},3);
        else addRow({{"ABC",0,A::Letters,3},{"MORE",0,A::More,3},
                {"SPACE",0,A::Space,8},{".",'.',A::Character,2}},3);
    }
    // Dedicated right-hand action column, on both QWERTY and 123 pages.
    keys_.push_back({"SHIFT", 0, A::Shift, kActionX, kRowTop, kActionW, kRowHeight, 0});
    keys_.push_back({"DEL", 0, A::Backspace, kActionX, kRowTop + (kRowHeight+kRowGap),
                     kActionW, kRowHeight, 1});
    keys_.push_back({"CANCEL", 0, A::Cancel, kActionX, kRowTop + 2*(kRowHeight+kRowGap),
                     kActionW, kRowHeight, 2});
    keys_.push_back({"OK", 0, A::Confirm, kActionX, kRowTop + 3*(kRowHeight+kRowGap),
                     kActionW, kRowHeight, 3});
    if (focused_ >= (int)keys_.size()) focused_ = 0;
}

void SearchKeyboard::navigate(int direction) {
    if (keys_.empty()) return;
    const Key& selected = keys_[focused_];
    if(previewFocused_){
        if(direction==-2)previewOffset_=std::min(previewLimit_,previewOffset_+1);
        else if(direction==2){
            if(previewOffset_>0)--previewOffset_;
            else previewFocused_=false;
        }
        return;
    }
    if(direction==-2&&selected.row==0){previewFocused_=true;return;}
    int best = focused_;
    int closest = 10000000;
    const int cx = selected.x + selected.width / 2;
    for (int i = 0; i < (int)keys_.size(); ++i) {
        const Key& candidate = keys_[i];
        if (direction == -1 || direction == 1) {
            if (candidate.row != selected.row) continue;
            if (direction == -1 && candidate.x >= selected.x) continue;
            if (direction == 1 && candidate.x <= selected.x) continue;
            const int delta = std::abs(candidate.x - selected.x);
            if (delta < closest) { closest = delta; best = i; }
        } else {
            if (candidate.row != selected.row + (direction == -2 ? -1 : 1)) continue;
            const int delta = std::abs(candidate.x + candidate.width/2 - cx);
            if (delta < closest) { closest = delta; best = i; }
        }
    }
    focused_ = best;
}

void SearchKeyboard::eraseOne() {
    if (input_.empty()) return;
    previewDirty_=true;previewOffset_=0;
    if(confidential_){
        // The one-use code is ASCII. Erase its last byte before shrinking.
        volatile char* byte=input_.data()+input_.size()-1;
        *byte=0;input_.pop_back();return;
    }
    // Preserve an existing multi-byte UTF-8 query when deleting from the end.
    size_t at=input_.size()-1;
    while(at&&(static_cast<unsigned char>(input_[at])&0xC0)==0x80)--at;
    input_.resize(at);
}

void SearchKeyboard::finish(bool accepted, uint64_t now) {
    if (closing_) return;
    accepted_ = accepted;
    closing_ = true;
    closeAtUs_ = now;
    eraseHeld_ = false;
    touchBackspace_ = -1;
}

void SearchKeyboard::activate(int index, uint64_t now) {
    if (closing_ || index < 0 || index >= (int)keys_.size()) return;
    focused_ = index;previewFocused_=false;
    const Key k = keys_[index];
    switch (k.action) {
    case Action::Character:
        if (utf8Chars(input_) < maxCharacters_) {
            char ch = k.character;
            if (shift_ && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
            input_.push_back(ch);previewDirty_=true;previewOffset_=0;
        }
        // SHIFT is a persistent toggle: the user decides when to disable it.
        break;
    case Action::Shift: shift_ = !shift_; break;
    case Action::Numbers: numbers_ = true; more_ = false; rebuild(); break;
    case Action::Letters: numbers_ = false; more_ = false; rebuild(); break;
    case Action::More: more_ = !more_; rebuild(); break;
    case Action::Space:
    case Action::Newline:
        if ((k.action!=Action::Newline||multiline_)&&utf8Chars(input_)<maxCharacters_){
            input_.push_back(k.action==Action::Newline?'\n':' ');previewDirty_=true;previewOffset_=0;
        }
        break;
    case Action::Backspace: eraseOne(); nextEraseUs_ = now + 420000ULL; break;
    case Action::Confirm: finish(true, now); break;
    case Action::Cancel: finish(false, now); break;
    }
}

int SearchKeyboard::hitTest(int x, int y) const {
    for (int i = 0; i < (int)keys_.size(); ++i) {
        const Key& k = keys_[i];
        if (x >= k.x && x < k.x + k.width &&
            y >= k.y && y < k.y + k.height) return i;
    }
    return -1;
}

void SearchKeyboard::update() {
    if (!active_) return;
    const uint64_t now = timeUs();
    if (closing_) {
        ::psvitaalive::ui::discardClientControllerActions();
        if (now - closeAtUs_ >= kAnimationUs) {
            active_ = false;
            ready_ = true;
        }
        return;
    }

    SceCtrlData pad{};
    uint32_t pressed = 0;
    const int ctrl = ::psvitaalive::ui::readClientControllerActions(pad, pressed);
    const unsigned buttons = ctrl > 0 ? pad.buttons : 0;

    SceTouchData touch{};
    const bool down = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) > 0 &&
                      touch.reportNum > 0;
    int touchKey = -1, touchY = 0;
    bool overPreview=false;
    if (down) {
        // Keys are stored at their final positions. Account for panel animation.
        float vis = smooth((float)(now - openedAtUs_) / kAnimationUs);
        const int offset = (int)((1.f - vis) * 510.f);
        const int touchX=touch.report[0].x*kScreenW/1920;
        touchY=touch.report[0].y*kScreenH/1088-offset;
        touchKey=hitTest(touchX,touchY);
        overPreview=touchX>=kRowX&&touchX<kPanelX+kPanelW-kInnerMargin&&touchY>=kInputY&&touchY<kInputY+kInputH;
    }
    if (now - openedAtUs_ < 160000ULL) {
        touchWasDown_ = down;
        return;
    }

    if (down && !touchWasDown_ && touchKey >= 0) {
        lastInputSource_ = InputSource::Touch;
        touchBackspace_ = (keys_[touchKey].action == Action::Backspace) ? touchKey : -1;
        activate(touchKey, now);
    }
    if(down&&!touchWasDown_&&overPreview){
        lastInputSource_=InputSource::Touch;
        touchPreview_=previewFocused_=true;touchPreviewY_=touchY;
    }else if(down&&touchPreview_){
        const int delta=(touchY-touchPreviewY_)/20;
        if(delta){previewOffset_=std::clamp(previewOffset_+delta,0,previewLimit_);touchPreviewY_+=delta*20;}
    }
    if (!down) {touchBackspace_ = -1;touchPreview_=false;}
    touchWasDown_ = down;
    if (closing_) return;

    // Treat the left analog stick as an alternative to the D-pad. Matching
    // thresholds with the catalog avoids accidental drift, while sharing
    // the same navigation repeat/cooldown prevents double movement.
    unsigned analogNav = 0;
    if (ctrl > 0) {
        constexpr unsigned char low = 64, high = 192;
        if (pad.lx <= low) analogNav |= SCE_CTRL_LEFT;
        else if (pad.lx >= high) analogNav |= SCE_CTRL_RIGHT;
        if (pad.ly <= low) analogNav |= SCE_CTRL_UP;
        else if (pad.ly >= high) analogNav |= SCE_CTRL_DOWN;
    }
    const unsigned nav = (buttons & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT |
                                     SCE_CTRL_UP | SCE_CTRL_DOWN)) | analogNav;
    if (nav != lastNav_) {
        nextNavUs_ = now + 290000ULL;
    }
    if (pressed || nav) lastInputSource_ = InputSource::Controller;
    if (nav && (nav != lastNav_ || now >= nextNavUs_)) {
        if (nav & SCE_CTRL_LEFT) navigate(-1);
        else if (nav & SCE_CTRL_RIGHT) navigate(1);
        else if (nav & SCE_CTRL_UP) navigate(-2);
        else navigate(2);
        if (nav == lastNav_) nextNavUs_ = now + 115000ULL;
    }
    lastNav_ = nav;
    if (pressed & SCE_CTRL_TRIANGLE) {
        numbers_ = !numbers_;
        more_ = false;
        rebuild();
    }
    if (pressed & SCE_CTRL_LTRIGGER) { shift_ = !shift_; }
    if (pressed & SCE_CTRL_CIRCLE) { finish(false, now); return; }
    if (pressed & SCE_CTRL_START) { finish(true, now); return; }
    if (pressed & SCE_CTRL_CROSS) {
        if(previewFocused_){previewFocused_=false;previewOffset_=0;}
        else activate(focused_, now);
    }
    if (closing_) return;
    if (pressed & SCE_CTRL_SQUARE) {
        eraseOne();
        nextEraseUs_ = now + 420000ULL;
    }
    // Touch backspace retains its existing gesture behavior; physical
    // buttons only erase on a new press.
    const bool holding = down && touchBackspace_ >= 0 && touchKey == touchBackspace_;
    if (holding && !eraseHeld_) {
        eraseHeld_ = true;
        if (nextEraseUs_ == 0 || nextEraseUs_ < now) nextEraseUs_ = now + 420000ULL;
    }
    if (holding && eraseHeld_ && now >= nextEraseUs_) {
        eraseOne();
        nextEraseUs_ = now + 105000ULL;
    }
    if (!holding) { eraseHeld_ = false; nextEraseUs_ = 0; }
}

bool SearchKeyboard::takeResult(std::string& text, bool& accepted) {
    if (!ready_) return false;
    ready_ = false;
    accepted = accepted_;
    if(confidential_){
        if(accepted)text=input_;else text.clear();
        volatile char* memory=input_.data();
        for(size_t i=0;i<input_.size();++i)memory[i]=0;
        input_.clear();
        confidential_=false;
    }else text = input_;
    return true;
}

void SearchKeyboard::drawOverlay(const UiFont* font, const KeyboardPalette& colors) const {
    if (!active_) return;
    const uint64_t now = timeUs();
    const uint64_t elapsed = closing_ ? now - closeAtUs_ : now - openedAtUs_;
    float visibility = smooth((float)elapsed / kAnimationUs);
    if (closing_) visibility = 1.f - visibility;
    const int offset = (int)((1.f - visibility) * 510.f);
    const int panelY = kPanelY + offset;

    // Same catalog frame, no black clear or second swap. Gentle modal dim.
    vita2d_draw_rectangle(0, 0, kScreenW, kScreenH,
                          RGBA8(0,0,0,(unsigned)(190.f * visibility)));
    if (skin::ready()) {
        skin::surface(skin::ui_atlas::ui_dialog,kPanelX,panelY,kPanelW,kPanelH,colors.bg);
        skin::focus(kPanelX,panelY,kPanelW,kPanelH,colors.accent);
    } else {
        vita2d_draw_rectangle(kPanelX,panelY,kPanelW,kPanelH,colors.border);
        vita2d_draw_rectangle(kPanelX+2,panelY+2,kPanelW-4,kPanelH-4,colors.surface);
        vita2d_draw_rectangle(kPanelX+2,panelY+2,kPanelW-4,5,colors.accent);
    }

    skin::hint(font,kPanelX+24,panelY+34,kPanelW-48,colors.accent,1.20f,title_.c_str());

    const int inputX = kPanelX + 22;
    const int inputW = kPanelW - 44;
    const int inputY=kInputY+offset;
    if(skin::ready()){
        skin::surface(skin::ui_atlas::ui_input,inputX,inputY,inputW,kInputH,colors.surface2);
        skin::focus(inputX,inputY,inputW,kInputH,previewFocused_?colors.accent:colors.border);
    }else{
        vita2d_draw_rectangle(inputX,inputY,inputW,kInputH,previewFocused_?colors.accent:colors.border);
        vita2d_draw_rectangle(inputX+2,inputY+2,inputW-4,kInputH-4,colors.surface2);
    }
    // Measure only on edits (or font scale changes); confidential fields cache
    // only asterisks and never make an extra copy of the user-entered secret.
    constexpr float inputScale=.92f;
    const int fontScale=getUiFontScalePercent();
    if(previewDirty_||previewScale_!=fontScale){
        auto measure=[&](const std::string& line){return uiTextWidth(font,inputScale,line.c_str());};
        if(confidential_)previewLines_=community_cards::wrap(std::string(utf8Chars(input_),'*'),inputW-45,measure);
        else previewLines_=community_cards::wrap(input_,inputW-45,measure);
        previewLimit_=std::max(0,static_cast<int>(previewLines_.size())-kPreviewRows);
        previewOffset_=std::clamp(previewOffset_,0,previewLimit_);
        previewScale_=fontScale;previewDirty_=false;
    }
    const int first=previewLimit_-previewOffset_;
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(inputX+10,inputY+2,inputX+inputW-14,inputY+kInputH-4);
    for(int i=0;i<kPreviewRows&&first+i<static_cast<int>(previewLines_.size());++i){
        const bool placeholder=input_.empty()&&i==0;
        const auto& line=previewLines_[first+i];
        const int baseline=inputY+27+kPitch*i;
        uiDrawText(font,inputX+15,baseline,placeholder?colors.dim:colors.text,inputScale,
            placeholder?::psvitaalive::L("KEYBOARD_PLACEHOLDER"):line.c_str());
        if(!closing_&&!previewFocused_&&first+i+1==static_cast<int>(previewLines_.size())&&((now/500000ULL)&1)==0){
            const int x=inputX+15+(placeholder?0:uiTextWidth(font,inputScale,line.c_str()));
            vita2d_draw_rectangle(x,baseline-19,2,22,colors.accent);
        }
    }
    vita2d_disable_clipping();
    if(previewLimit_>0){
        constexpr int track=kInputH-14;
        const int thumb=std::max(12,track*kPreviewRows/static_cast<int>(previewLines_.size()));
        const int x=inputX+inputW-9;
        vita2d_draw_rectangle(x,inputY+7,3,track,colors.border);
        vita2d_draw_rectangle(x,inputY+7+(track-thumb)*first/previewLimit_,3,thumb,colors.accent);
    }
    const int progressY=kInputY+kInputH+24+offset;
    char counter[36];
    sceClibSnprintf(counter,sizeof(counter),"%u/%u",(unsigned)utf8Chars(input_),(unsigned)maxCharacters_);
    const int countW=uiTextWidth(font,.85f,counter);
    skin::hint(font,inputX,progressY,inputW-countW-24,colors.text,.82f,::psvitaalive::L("KEYBOARD_NAV_HINT"),false,23);
    uiDrawText(font,inputX+inputW-countW,progressY,utf8Chars(input_)>=maxCharacters_?colors.accent:colors.text,.85f,counter);

    for (int i = 0; i < (int)keys_.size(); ++i) {
        const Key& k = keys_[i];
        const int y = k.y + offset;
        const bool focused = !previewFocused_&&focused_ == i;
        const bool special = k.action != Action::Character;
        const bool affirmative = k.action == Action::Confirm;
        const bool toggled=(k.action==Action::Shift&&shift_)||(k.action==Action::More&&more_);
        const unsigned border=(focused||affirmative||toggled)?colors.accent:colors.border;
        const unsigned fill=focused?colors.surface2:(special?colors.surface2:colors.surface);
        // Use the same rounded card/focus skin as the catalog, with a
        // separate dark interior so the selected glyph is never white-on-white.
        if(skin::ready()){
            skin::surface(skin::ui_atlas::ui_card,k.x,y,k.width,k.height,fill);
            if(focused||special)skin::focus(k.x,y,k.width,k.height,border);
            else vita2d_draw_rectangle(k.x+8,y+k.height-4,k.width-16,2,colors.border);
        }else{
            vita2d_draw_rectangle(k.x,y,k.width,k.height,border);
            vita2d_draw_rectangle(k.x+2,y+2,k.width-4,k.height-4,fill);
        }
        if(focused)vita2d_draw_rectangle(k.x+8,y+3,k.width-16,3,colors.accent);
        const unsigned color=(focused||affirmative||toggled)?colors.accent:colors.text;
        // Draw the case that will actually be inserted by the next keystroke.
        std::string caption = k.label;
        if(k.action == Action::Character && k.character >= 'a' && k.character <= 'z')
            caption.assign(1, shift_ ? (char)(k.character - ('a'-'A')) : k.character);
        else if(k.action == Action::Shift) caption = ::psvitaalive::L("KEYBOARD_SHIFT");
        else if(k.action == Action::Backspace) caption = ::psvitaalive::L("KEYBOARD_DELETE");
        else if(k.action == Action::Cancel) caption = ::psvitaalive::L("KEYBOARD_CANCEL");
        else if(k.action == Action::Confirm) caption = ::psvitaalive::L("KEYBOARD_CONFIRM");
        else if(k.action == Action::Space) caption = ::psvitaalive::L("KEYBOARD_SPACE");
        else if(k.action == Action::More) caption = ::psvitaalive::L("KEYBOARD_MORE");
        float scale = special ? .90f : 1.12f;
        while(scale > .40f && uiTextWidth(font,scale,caption.c_str()) > k.width-8)
            scale -= .04f;
        // Use the action glyphs only; character and ABC/123 labels remain live text.
        const skin::Sprite* glyph = nullptr;
        auto atlas=skin::Atlas::Ui;
        switch (k.action) {
            case Action::Shift: glyph=&skin::ui_atlas::icon_key_shift; break;
            case Action::Backspace: glyph=&skin::ui_atlas::icon_key_backspace; break;
            case Action::Confirm: glyph=&skin::ui_atlas::icon_key_enter; break;
            case Action::Space: glyph=&skin::ui_atlas::icon_key_space; break;
            case Action::More: glyph=&skin::ui_atlas::icon_key_more; break;
            case Action::Cancel: glyph=&skin::icons_atlas::icon_close; atlas=skin::Atlas::Icons; break;
            default: break;
        }
        // Keep glyphs for the existing action rail; captions beneath them
        // make their purpose clear without changing the keyboard mapping.
        if(glyph&&k.action!=Action::Space&&k.action!=Action::More&&
           skin::icon(*glyph,k.x+(k.width-25)/2,y+5,25,color,atlas)){
            float captionScale=.65f;
            while(captionScale>.40f&&uiTextWidth(font,captionScale,caption.c_str())>k.width-8)captionScale-=.04f;
            const int width=uiTextWidth(font,captionScale,caption.c_str());
            uiDrawText(font,k.x+(k.width-width)/2,y+k.height-9,color,captionScale,caption.c_str());
        }else{
            const int width=uiTextWidth(font,scale,caption.c_str());
            uiDrawText(font,k.x+(k.width-width)/2,y+39,color,scale,caption.c_str());
        }
        if (k.action == Action::Shift && shift_)
            vita2d_draw_rectangle(k.x + 9, y + k.height - 7, k.width - 18, 3,
                                  colors.accent);
    }
    skin::hint(font,kPanelX+16,panelY+495,kPanelW-32,colors.text,.85f,::psvitaalive::L("KEYBOARD_PREVIEW_HINT"),true,23);
}

} // namespace psvitaalive::ui
