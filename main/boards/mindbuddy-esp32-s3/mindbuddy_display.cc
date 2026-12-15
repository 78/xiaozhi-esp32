#include "mindbuddy_display.h"

#include "application.h"
#include "assets/lang_config.h"
#include "lvgl_theme.h"
#include "mindy_voice_commands.h"
#include "system_info.h"

#include <esp_log.h>
#include <cctype>
#include <cstring>
#include <initializer_list>

#define TAG "MindBuddyDisplay"

namespace {

constexpr uint32_t kTickPeriodMs = 100;  // low-rate timer drives face, text and state
constexpr uint32_t kBreathFrameMs = 33;  // breathing circle only, while it is running
constexpr int32_t kMargin = 4;
constexpr int32_t kPanelPad = 6;
constexpr int32_t kPanelBorder = 2;
constexpr int32_t kMinFaceHeight = 84;
constexpr size_t kMaxAssistantSentences = 12;
constexpr uint32_t kHappyTicks = 30;          // ~3 s reaction face after a reply
constexpr uint32_t kGreetingTicks = 25;       // ~2.5 s friendly greeting on first READY
constexpr uint32_t kStopCueBlockTicks = 300;  // ~30 s without spoken-cue restarts after a stop
constexpr uint32_t kWakeGreetingTicks = 12;   // ~1.2 s greeting when a visitor wakes Mindy
constexpr uint32_t kGoodbyeTicks = 25;        // ~2.5 s goodbye when a conversation ends
constexpr uint32_t kSleepyAfterTicks = 1200;  // ~2 min of quiet before sleepy looks
constexpr uint32_t kMoodTimeoutTicks = 450;   // mood grid gives up after ~45 s
constexpr uint32_t kMoodHighlightTicks = 15;  // recognised mood stays highlighted ~1.5 s
constexpr uint32_t kBreathDoneTicks = 40;     // "well done" hold after the last round

constexpr uint32_t kColorBg = 0x02070C;
constexpr uint32_t kColorFace = 0xB4F6FF;  // eyes / mouth fill
constexpr uint32_t kColorGlow = 0x00B4FF;  // cyan glow around them
constexpr uint32_t kColorPanelBg = 0x061019;
constexpr uint32_t kColorPanelBorder = 0x0090C8;
constexpr uint32_t kColorSelectedBg = 0x0B3346;
constexpr uint32_t kColorText = 0xFFFFFF;
constexpr uint32_t kColorTextDim = 0xB8C7CC;
constexpr uint32_t kColorHint = 0x8FB3BD;
constexpr uint32_t kColorUser = 0x64B5F6;
constexpr uint32_t kColorAssistant = 0x4DE1FF;

constexpr const char* kDefaultIdleHint = "Say the wake word to talk";
constexpr const char* kListeningHint = "I'm listening...";
constexpr const char* kTopBarTitle = "MINDY";
constexpr const char* kThinkingStatus = "Let me think...";
constexpr const char* kSpeakingStatus = "Mindy is speaking...";
constexpr const char* kMoodStatus = "Tell me how you feel.";
constexpr const char* kMoodNames[] = {"Happy", "Sad", "Stressed", "Calm", "Tired", "Anxious"};

// Sine wave sample in [-amplitude, amplitude] for the given tick and period (in ticks).
int32_t Wave(uint32_t tick, uint32_t period, int32_t amplitude) {
    int16_t angle = static_cast<int16_t>((tick % period) * 360 / period);
    return amplitude * lv_trigo_sin(angle) / LV_TRIGO_SIN_MAX;
}

// Smooth 0..1000 ease-in-out for progress 0..1000 (half a cosine wave).
int32_t EaseInOut(int32_t progress) {
    const int16_t angle = static_cast<int16_t>(LV_CLAMP(0, progress, 1000) * 180 / 1000);
    return (LV_TRIGO_SIN_MAX - lv_trigo_cos(angle)) * 1000 / (2 * LV_TRIGO_SIN_MAX);
}

// Breathing position within one cycle -> phase (0 in, 1 hold, 2 out), circle
// progress 0..1000 (eased) and the time left in the phase.
int32_t BreathAt(uint32_t pos, uint32_t inhale_ms, uint32_t hold_ms, uint32_t exhale_ms, int* phase,
                 uint32_t* remaining_ms) {
    if (pos < inhale_ms) {
        *phase = 0;
        *remaining_ms = inhale_ms - pos;
        return EaseInOut(pos * 1000 / inhale_ms);
    }
    if (pos < inhale_ms + hold_ms) {
        *phase = 1;
        *remaining_ms = inhale_ms + hold_ms - pos;
        return 1000;
    }
    const uint32_t out = LV_MIN(pos - inhale_ms - hold_ms, exhale_ms);
    *phase = 2;
    *remaining_ms = exhale_ms - out;
    return 1000 - EaseInOut(out * 1000 / exhale_ms);
}

bool EmotionIn(const char* emotion, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (strcmp(emotion, name) == 0) {
            return true;
        }
    }
    return false;
}

std::string Lower(const std::string& text) {
    std::string out = text;
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool ContainsAny(const std::string& text, std::initializer_list<const char*> needles) {
    for (const char* needle : needles) {
        if (text.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// Maps a recognised answer ("I'm feeling tired") to one of the six mood choices.
// Returns -1 when no mood, several moods or a negation is heard, so an unclear
// answer is never highlighted as something the visitor did not say.
int ClassifyMood(const std::string& utterance) {
    const std::string text = " " + Lower(utterance) + " ";
    if (ContainsAny(text, {" not ", "n't", " never ", " hindi "})) {
        return -1;
    }
    // nullptr-terminated keyword lists, one per mood (English and common Filipino).
    static const char* const kKeywords[][9] = {
        {"happy", "good", "great", "glad", "excited", "joy", "masaya", nullptr},
        {"sad", "down", "unhappy", "lonely", "upset", "malungkot", nullptr},
        {"stress", "overwhelm", "pressure", "frustrat", nullptr},
        {"calm", "relax", "peaceful", nullptr},
        {"tired", "sleepy", "exhausted", "drained", "pagod", nullptr},
        {"anxious", "anxiety", "nervous", "worried", "worry", "scared", "kabado", "kinakabahan",
         nullptr},
    };
    int found = -1;
    for (int i = 0; i < 6; ++i) {
        bool hit = false;
        for (int k = 0; kKeywords[i][k] != nullptr; ++k) {
            hit = hit || text.find(kKeywords[i][k]) != std::string::npos;
        }
        if (hit) {
            if (found >= 0) {
                return -1;  // ambiguous ("happy but tired")
            }
            found = i;
        }
    }
    return found;
}

lv_obj_t* CreateFacePart(lv_obj_t* parent, int32_t glow) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(kColorFace), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_color(obj, lv_color_hex(kColorGlow), 0);
    lv_obj_set_style_shadow_width(obj, glow, 0);
    lv_obj_set_style_shadow_spread(obj, 1, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_60, 0);
    return obj;
}

lv_obj_t* CreateFaceArc(lv_obj_t* parent, int32_t size, int32_t start, int32_t end, int32_t width) {
    lv_obj_t* arc = lv_arc_create(parent);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
    lv_obj_set_size(arc, size, size);
    lv_obj_set_style_pad_all(arc, 0, 0);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColorFace), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_arc_set_bg_angles(arc, start, end);
    lv_arc_set_angles(arc, start, end);
    lv_obj_add_flag(arc, LV_OBJ_FLAG_HIDDEN);
    return arc;
}

void SetArcAngles(lv_obj_t* arc, int32_t start, int32_t end) {
    lv_arc_set_bg_angles(arc, start, end);
    lv_arc_set_angles(arc, start, end);
}

// Small helpers for the mood-choice mini faces (centre coordinates).
void MiniDot(lv_obj_t* parent, int32_t cx, int32_t cy, int32_t w, int32_t h) {
    lv_obj_t* obj = CreateFacePart(parent, 4);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, LV_MIN(w, h) / 2, 0);
    lv_obj_set_pos(obj, cx - w / 2, cy - h / 2);
}

void MiniArc(lv_obj_t* parent, int32_t cx, int32_t cy, int32_t size, int32_t start, int32_t end) {
    lv_obj_t* arc = CreateFaceArc(parent, size, start, end, 2);
    lv_obj_set_pos(arc, cx - size / 2, cy - size / 2);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_HIDDEN);
}

void MiniFace(lv_obj_t* cell, int mood, int32_t cx, int32_t ey, int32_t my) {
    const int32_t dx = 9;
    switch (mood) {
        case 0:  // Happy: smiling "^ ^" eyes and a smile
            MiniArc(cell, cx - dx, ey + 3, 10, 200, 340);
            MiniArc(cell, cx + dx, ey + 3, 10, 200, 340);
            MiniArc(cell, cx, my - 3, 12, 30, 150);
            break;
        case 1:  // Sad: soft eyes and a slightly lowered mouth
            MiniDot(cell, cx - dx, ey, 6, 7);
            MiniDot(cell, cx + dx, ey, 6, 7);
            MiniArc(cell, cx, my + 5, 12, 220, 320);
            break;
        case 2: {  // Stressed: wide eyes and a wavy mouth
            MiniDot(cell, cx - dx, ey, 7, 8);
            MiniDot(cell, cx + dx, ey, 7, 8);
            lv_obj_t* wave = lv_label_create(cell);
            lv_obj_set_style_text_font(wave, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_color(wave, lv_color_hex(kColorFace), 0);
            lv_label_set_text(wave, "~");
            lv_obj_set_pos(wave, cx - 4, my - 9);
            break;
        }
        case 3:  // Calm: relaxed closed eyes and a smile
            MiniArc(cell, cx - dx, ey - 3, 10, 20, 160);
            MiniArc(cell, cx + dx, ey - 3, 10, 20, 160);
            MiniArc(cell, cx, my - 3, 12, 30, 150);
            break;
        case 4:  // Tired: half-closed eyes and a small flat mouth
            MiniDot(cell, cx - dx, ey + 1, 8, 3);
            MiniDot(cell, cx + dx, ey + 1, 8, 3);
            MiniDot(cell, cx, my, 6, 3);
            break;
        default:  // Anxious: worried eyes and a small round mouth
            MiniDot(cell, cx - dx, ey, 6, 8);
            MiniDot(cell, cx + dx, ey, 6, 8);
            MiniDot(cell, cx, my, 5, 5);
            break;
    }
}

}  // namespace

MindBuddyDisplay::MindBuddyDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                                   int width, int height, int offset_x, int offset_y, bool mirror_x,
                                   bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y,
                    swap_xy),
      idle_hint_(kDefaultIdleHint) {}

MindBuddyDisplay::~MindBuddyDisplay() {
    DisplayLockGuard lock(this);
    if (tick_timer_ != nullptr) {
        lv_timer_delete(tick_timer_);
        tick_timer_ = nullptr;
    }
    if (breath_frame_timer_ != nullptr) {
        lv_timer_delete(breath_frame_timer_);
        breath_frame_timer_ = nullptr;
    }
    // Children (eyes, mouth, labels, badge, cells, ring) are deleted with their parents.
    lv_obj_t** owned[] = {&panel_, &face_, &mood_panel_, &breath_panel_};
    for (auto obj : owned) {
        if (*obj != nullptr) {
            lv_obj_delete(*obj);
            *obj = nullptr;
        }
    }
}

void MindBuddyDisplay::SetupUI() {
    const bool first_call = !setup_ui_called_;
    SpiLcdDisplay::SetupUI();
    if (!first_call) {
        return;
    }

    DisplayLockGuard lock(this);
    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    // Used for layout metrics only. Never store this pointer in a style: it
    // belongs to the current theme font and is freed when the font is replaced.
    const lv_font_t* text_font = lvgl_theme->text_font()->font();
    // Static LVGL built-in font, valid for the whole program.
    const lv_font_t* small_font = &lv_font_montserrat_14;
    lv_obj_t* screen = lv_screen_active();

    // Dark companion look; re-applied after every theme change (see SetTheme).
    ApplyCompanionStyle();
    // The drawn face replaces the stock emoji character and subtitle bar.
    if (emoji_box_ != nullptr) {
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (bottom_bar_ != nullptr) {
        lv_obj_add_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_update_layout(screen);

    // ---- Layout (computed from real font metrics, landscape 320x240) ----
    const int32_t top_h = top_bar_ != nullptr ? lv_obj_get_height(top_bar_) : 0;
    const int32_t header_h = small_font->line_height + 6;
    const int32_t panel_w = width_ - kMargin * 2;
    body_width_ = panel_w - (kPanelPad + kPanelBorder) * 2;
    auto panel_height = [&](int lines) {
        return (kPanelPad + kPanelBorder) * 2 + header_h + 2 + text_font->line_height * lines;
    };
    int body_lines = 3;
    if (height_ - kMargin * 2 - panel_height(body_lines) - top_h < kMinFaceHeight) {
        body_lines = 2;  // keep the face readable on tighter layouts
    }
    body_max_height_ = text_font->line_height * body_lines;
    const int32_t panel_h = panel_height(body_lines);
    const int32_t panel_y = height_ - kMargin - panel_h;
    const int32_t face_y = top_h;
    const int32_t face_h = LV_MAX(panel_y - kMargin - face_y, 40);
    face_h_ = face_h;

    // Face proportions scale with the space left above the subtitle panel.
    eye_h_ = LV_CLAMP(28, face_h * 46 / 100, 56);
    eye_w_ = eye_h_ * 86 / 100;
    eye_gap_ = eye_w_ * 24 / 10;
    face_w_ = width_;
    eye_cy_ = face_h * 40 / 100;
    mouth_cy_ = LV_MIN(eye_cy_ + eye_h_ / 2 + 14, face_h - 8);

    // ---- Face container ----
    face_ = lv_obj_create(screen);
    lv_obj_remove_flag(face_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(face_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(face_, face_w_, face_h);
    lv_obj_set_pos(face_, 0, face_y);
    lv_obj_set_style_bg_opa(face_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(face_, 0, 0);
    lv_obj_set_style_pad_all(face_, 0, 0);
    lv_obj_set_style_radius(face_, 0, 0);

    eye_l_ = CreateFacePart(face_, 14);
    eye_r_ = CreateFacePart(face_, 14);

    const int32_t arc_w = LV_MAX(5, eye_w_ / 7);
    const int32_t half_gap = eye_gap_ / 2;
    const int32_t left_x = face_w_ / 2 - half_gap - eye_w_ / 2;
    const int32_t right_x = face_w_ / 2 + half_gap - eye_w_ / 2;
    happy_l_ = CreateFaceArc(face_, eye_w_, 200, 340, arc_w);
    happy_r_ = CreateFaceArc(face_, eye_w_, 200, 340, arc_w);
    lv_obj_set_pos(happy_l_, left_x, eye_cy_ - eye_w_ / 3);
    lv_obj_set_pos(happy_r_, right_x, eye_cy_ - eye_w_ / 3);
    closed_l_ = CreateFaceArc(face_, eye_w_, 20, 160, arc_w);
    closed_r_ = CreateFaceArc(face_, eye_w_, 20, 160, arc_w);
    lv_obj_set_pos(closed_l_, left_x, eye_cy_ - eye_w_ * 2 / 3);
    lv_obj_set_pos(closed_r_, right_x, eye_cy_ - eye_w_ * 2 / 3);

    mouth_bar_ = CreateFacePart(face_, 8);
    const int32_t smile_d = LV_MAX(18, eye_w_ * 55 / 100);
    mouth_smile_ = CreateFaceArc(face_, smile_d, 30, 150, 4);
    lv_obj_set_pos(mouth_smile_, face_w_ / 2 - smile_d / 2, mouth_cy_ - smile_d * 80 / 100);

    think_label_ = lv_label_create(face_);
    // No local font: the theme font is owned by a heap LvglFont that
    // Assets::Apply() frees when it swaps in the asset font. Inheriting from the
    // screen (rebound by SetTheme) keeps this label on a live font.
    lv_obj_set_style_text_color(think_label_, lv_color_hex(kColorFace), 0);
    lv_label_set_text(think_label_, "?");
    lv_obj_set_pos(think_label_, face_w_ / 2 + half_gap + eye_w_ / 2 + 8,
                   LV_MAX(0, eye_cy_ - eye_h_ / 2 - 4));
    lv_obj_add_flag(think_label_, LV_OBJ_FLAG_HIDDEN);

    // ---- Mood check-in and breathing overlays (same area as the face) ----
    BuildMoodPanel(face_y, face_h);
    BuildBreathPanel(face_y, face_h);

    // ---- Subtitle panel: header row (role + state badge) and a wrapped body ----
    panel_ = lv_obj_create(screen);
    lv_obj_remove_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(panel_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(panel_, panel_w, panel_h);
    lv_obj_set_style_radius(panel_, 10, 0);
    lv_obj_set_style_bg_color(panel_, lv_color_hex(kColorPanelBg), 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel_, lv_color_hex(kColorPanelBorder), 0);
    lv_obj_set_style_border_width(panel_, kPanelBorder, 0);
    lv_obj_set_style_pad_all(panel_, kPanelPad, 0);
    lv_obj_set_style_pad_row(panel_, 2, 0);
    lv_obj_set_flex_flow(panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollbar_mode(panel_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_pos(panel_, kMargin, panel_y);

    header_ = lv_obj_create(panel_);
    lv_obj_remove_flag(header_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(header_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(header_, lv_pct(100), header_h);
    lv_obj_set_style_bg_opa(header_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(header_, 0, 0);
    lv_obj_set_style_pad_all(header_, 0, 0);
    lv_obj_set_flex_flow(header_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    role_label_ = lv_label_create(header_);
    lv_obj_set_style_text_font(role_label_, small_font, 0);
    lv_label_set_text(role_label_, "");

    badge_ = lv_obj_create(header_);
    lv_obj_remove_flag(badge_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(badge_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(badge_, LV_SIZE_CONTENT, header_h);
    lv_obj_set_style_radius(badge_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(badge_, 0, 0);
    lv_obj_set_style_pad_hor(badge_, 8, 0);
    lv_obj_set_style_pad_ver(badge_, 0, 0);
    lv_obj_set_style_bg_opa(badge_, LV_OPA_COVER, 0);
    badge_label_ = lv_label_create(badge_);
    lv_obj_set_style_text_font(badge_label_, small_font, 0);
    lv_obj_set_style_text_color(badge_label_, lv_color_hex(kColorText), 0);
    lv_label_set_text(badge_label_, "");
    lv_obj_center(badge_label_);
    lv_obj_add_flag(badge_, LV_OBJ_FLAG_HIDDEN);

    body_box_ = lv_obj_create(panel_);
    lv_obj_remove_flag(body_box_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(body_box_, lv_pct(100), body_max_height_);
    lv_obj_set_style_bg_opa(body_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body_box_, 0, 0);
    lv_obj_set_style_pad_all(body_box_, 0, 0);
    lv_obj_set_style_radius(body_box_, 0, 0);
    lv_obj_set_scrollbar_mode(body_box_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(body_box_, LV_DIR_VER);

    body_label_ = lv_label_create(body_box_);
    lv_obj_set_width(body_label_, lv_pct(100));
    lv_label_set_long_mode(body_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(body_label_, LV_TEXT_ALIGN_CENTER, 0);
    // Inherit the screen text font so SetTextFont()/theme changes still apply.
    lv_obj_set_style_text_line_space(body_label_, 0, 0);
    lv_obj_set_style_text_letter_space(body_label_, 0, 0);
    lv_label_set_text(body_label_, "");

    if (hide_subtitle_) {
        lv_obj_add_flag(panel_, LV_OBJ_FLAG_HIDDEN);
    }

    ShowIdleHint();
    ApplyFace(Face::kReady);
    SetEyeShape(eye_w_, eye_h_, false);
    SetMouthBar(eye_w_ / 2, 5);
    tick_timer_ = lv_timer_create(TickCallback, kTickPeriodMs, this);
    breath_frame_timer_ = lv_timer_create(BreathFrameCallback, kBreathFrameMs, this);
    lv_timer_pause(breath_frame_timer_);
    ESP_LOGI(TAG, "Companion UI ready (face=%ldx%ld eye=%ldx%ld, panel=%ldx%ld, lines=%d)",
             static_cast<long>(face_w_), static_cast<long>(face_h), static_cast<long>(eye_w_),
             static_cast<long>(eye_h_), static_cast<long>(panel_w), static_cast<long>(panel_h),
             body_lines);
}

void MindBuddyDisplay::BuildMoodPanel(int32_t y, int32_t height) {
    lv_obj_t* screen = lv_screen_active();
    mood_panel_ = lv_obj_create(screen);
    lv_obj_remove_flag(mood_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(mood_panel_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(mood_panel_, width_, height);
    lv_obj_set_pos(mood_panel_, 0, y);
    lv_obj_set_style_bg_opa(mood_panel_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(mood_panel_, 0, 0);
    lv_obj_set_style_pad_all(mood_panel_, 0, 0);
    lv_obj_set_style_radius(mood_panel_, 0, 0);

    // 3 x 2 grid of mood choices: a tiny face above a readable label.
    const int32_t side = 8;
    const int32_t gap = 6;
    const int32_t cell_w = (width_ - side * 2 - gap * 2) / 3;
    const int32_t cell_h = (height - 4 - gap) / 2;
    const int32_t label_h = lv_font_montserrat_14.line_height;
    const int32_t face_area = LV_MAX(14, cell_h - label_h - 2);
    const int32_t ey = LV_MAX(5, face_area * 40 / 100);
    const int32_t my = LV_MIN(face_area - 3, ey + 10);
    for (int i = 0; i < kMoodCount; ++i) {
        lv_obj_t* cell = lv_obj_create(mood_panel_);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(cell, cell_w, cell_h);
        lv_obj_set_pos(cell, side + (i % 3) * (cell_w + gap), 2 + (i / 3) * (cell_h + gap));
        lv_obj_set_style_radius(cell, 8, 0);
        lv_obj_set_style_bg_color(cell, lv_color_hex(kColorPanelBg), 0);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(cell, lv_color_hex(kColorPanelBorder), 0);
        lv_obj_set_style_border_width(cell, 1, 0);
        lv_obj_set_style_pad_all(cell, 0, 0);
        MiniFace(cell, i, cell_w / 2, ey, my);
        lv_obj_t* label = lv_label_create(cell);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(kColorText), 0);
        lv_label_set_text(label, kMoodNames[i]);
        lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -1);
        mood_cells_[i] = cell;
    }
    lv_obj_add_flag(mood_panel_, LV_OBJ_FLAG_HIDDEN);
}

void MindBuddyDisplay::BuildBreathPanel(int32_t y, int32_t height) {
    lv_obj_t* screen = lv_screen_active();
    breath_panel_ = lv_obj_create(screen);
    lv_obj_remove_flag(breath_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(breath_panel_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(breath_panel_, width_, height);
    lv_obj_set_pos(breath_panel_, 0, y);
    lv_obj_set_style_bg_opa(breath_panel_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(breath_panel_, 0, 0);
    lv_obj_set_style_pad_all(breath_panel_, 0, 0);
    lv_obj_set_style_radius(breath_panel_, 0, 0);

    ring_max_d_ = LV_MAX(40, height - 8);
    ring_min_d_ = ring_max_d_ / 2;
    const int32_t cx = width_ / 2;
    const int32_t cy = height / 2;

    // Glowing cyan circle that grows on the in-breath and shrinks on the out-breath.
    breath_ring_ = lv_obj_create(breath_panel_);
    lv_obj_remove_flag(breath_ring_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(breath_ring_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(breath_ring_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(breath_ring_, lv_color_hex(kColorPanelBg), 0);
    lv_obj_set_style_bg_opa(breath_ring_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(breath_ring_, lv_color_hex(kColorFace), 0);
    lv_obj_set_style_border_width(breath_ring_, 3, 0);
    lv_obj_set_style_shadow_color(breath_ring_, lv_color_hex(kColorGlow), 0);
    lv_obj_set_style_shadow_width(breath_ring_, 14, 0);
    lv_obj_set_style_shadow_opa(breath_ring_, LV_OPA_50, 0);
    lv_obj_set_style_pad_all(breath_ring_, 0, 0);

    // Calm closed eyes inside the circle (they become "^ ^" when the exercise ends).
    breath_eye_l_ = CreateFaceArc(breath_panel_, 14, 20, 160, 3);
    breath_eye_r_ = CreateFaceArc(breath_panel_, 14, 20, 160, 3);
    lv_obj_set_pos(breath_eye_l_, cx - 9 - 7, cy - 9);
    lv_obj_set_pos(breath_eye_r_, cx + 9 - 7, cy - 9);
    lv_obj_remove_flag(breath_eye_l_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(breath_eye_r_, LV_OBJ_FLAG_HIDDEN);

    const int32_t column_w = LV_MAX(60, cx - ring_max_d_ / 2 - 12);
    breath_phase_label_ = lv_label_create(breath_panel_);
    lv_obj_set_style_text_font(breath_phase_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(breath_phase_label_, lv_color_hex(kColorAssistant), 0);
    lv_obj_set_style_text_align(breath_phase_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(breath_phase_label_, column_w);
    lv_label_set_long_mode(breath_phase_label_, LV_LABEL_LONG_MODE_DOTS);  // one line only
    lv_obj_set_pos(breath_phase_label_, 6, cy - 20);
    lv_label_set_text(breath_phase_label_, "");

    // Countdown inherits the screen font (rebound by SetTheme), never a cached pointer.
    breath_count_label_ = lv_label_create(breath_panel_);
    lv_obj_set_style_text_color(breath_count_label_, lv_color_hex(kColorText), 0);
    lv_obj_set_style_text_align(breath_count_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(breath_count_label_, column_w);
    lv_obj_set_pos(breath_count_label_, 6, cy - 2);
    lv_label_set_text(breath_count_label_, "");

    breath_round_label_ = lv_label_create(breath_panel_);
    lv_obj_set_style_text_font(breath_round_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(breath_round_label_, lv_color_hex(kColorTextDim), 0);
    lv_obj_set_style_text_align(breath_round_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(breath_round_label_, column_w);
    lv_obj_set_pos(breath_round_label_, width_ - 6 - column_w, cy - 8);
    lv_label_set_text(breath_round_label_, "");

    lv_obj_add_flag(breath_panel_, LV_OBJ_FLAG_HIDDEN);
}

// Top-bar text for the conversation phases owned by the face; other statuses
// (connecting, errors, activation, ...) pass through unchanged.
void MindBuddyDisplay::SetStatus(const char* status) {
    if (status != nullptr && (strcmp(status, Lang::Strings::STANDBY) == 0 ||
                              strcmp(status, Lang::Strings::LISTENING) == 0 ||
                              strcmp(status, Lang::Strings::SPEAKING) == 0)) {
        SpiLcdDisplay::SetStatus(kTopBarTitle);
        DisplayLockGuard lock(this);
        UpdateStatusText();
        return;
    }
    SpiLcdDisplay::SetStatus(status);
}

void MindBuddyDisplay::UpdateStatusText() {
    if (status_label_ == nullptr) {
        return;
    }
    const char* text = nullptr;
    switch (visual_) {
        case Visual::kReady:
            text = kTopBarTitle;
            break;
        case Visual::kListening:
            text = kListeningHint;
            break;
        case Visual::kThinking:
            text = kThinkingStatus;
            break;
        case Visual::kResponding:
            text = kSpeakingStatus;
            break;
        case Visual::kMood:
            text = kMoodStatus;
            break;
        case Visual::kBreathing:
            text = breath_status_ != nullptr ? breath_status_ : kTopBarTitle;
            break;
        default:
            return;  // keep the application's own status (connecting, setup, ...)
    }
    if (strcmp(lv_label_get_text(status_label_), text) != 0) {
        lv_label_set_text(status_label_, text);
    }
}

uint32_t MindBuddyDisplay::Random(uint32_t range) {
    // xorshift32: cheap, deterministic-enough variation for idle timing.
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return range == 0 ? 0 : rng_ % range;
}

// LcdDisplay::SetTheme() repaints the screen, container_ and top bar with the
// theme colours (white for the default "light" theme). It runs after SetupUI()
// via Assets::Apply() and SetTextFont(), so the dark look must be restored here.
void MindBuddyDisplay::SetTheme(Theme* theme) {
    SpiLcdDisplay::SetTheme(theme);
    DisplayLockGuard lock(this);
    ApplyCompanionStyle();
}

void MindBuddyDisplay::ApplyCompanionStyle() {
    lv_obj_t* screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(screen, lv_color_hex(kColorText), 0);
    if (container_ != nullptr) {
        lv_obj_set_style_bg_image_src(container_, nullptr, 0);
        lv_obj_set_style_bg_color(container_, lv_color_hex(kColorBg), 0);
        lv_obj_set_style_bg_opa(container_, LV_OPA_COVER, 0);
    }
    if (top_bar_ != nullptr) {
        lv_obj_set_style_bg_color(top_bar_, lv_color_hex(kColorBg), 0);
    }
    for (lv_obj_t* label :
         {network_label_, status_label_, notification_label_, mute_label_, battery_label_}) {
        if (label != nullptr) {
            lv_obj_set_style_text_color(label, lv_color_hex(kColorText), 0);
        }
    }
}

bool MindBuddyDisplay::SetEmotion(const char* emotion) {
    // Keep the base behaviour (and its return value, used for fallbacks); the
    // stock emoji box stays hidden, the emotion only shapes the drawn face.
    // Only the server's own emotion label is used; nothing is inferred locally.
    const bool shown = SpiLcdDisplay::SetEmotion(emotion);
    DisplayLockGuard lock(this);
    Tone tone = Tone::kNeutral;
    if (emotion != nullptr) {
        if (EmotionIn(emotion, {"laughing", "funny", "silly"})) {
            tone = Tone::kCelebrating;
        } else if (EmotionIn(emotion, {"happy", "loving", "kissy", "winking", "delicious"})) {
            tone = Tone::kEncouraging;
        } else if (EmotionIn(emotion, {"confident", "cool"})) {
            tone = Tone::kProud;
        } else if (EmotionIn(emotion, {"relaxed"})) {
            tone = Tone::kRelaxed;
        } else if (EmotionIn(emotion, {"sad", "crying", "embarrassed"})) {
            tone = Tone::kEmpathetic;
        } else if (EmotionIn(emotion, {"sleepy"})) {
            tone = Tone::kSleepy;
        } else if (EmotionIn(emotion, {"surprised", "shocked", "thinking"})) {
            tone = Tone::kCurious;
        } else if (EmotionIn(emotion, {"confused"})) {
            tone = Tone::kConfused;
        }
    }
    tone_ = tone;
    return shown;
}

void MindBuddyDisplay::StartBreathing(int rounds) {
    DisplayLockGuard lock(this);
    StartBreathingLocked(rounds);
}

void MindBuddyDisplay::StartBreathingLocked(int rounds) {
    breath_rounds_ = LV_CLAMP(1, rounds, kBreathMaxRounds);
    breath_start_ms_ = lv_tick_get();
    breathing_active_ = true;
    breath_done_until_tick_ = 0;
    mood_active_ = false;
    mood_highlight_until_tick_ = 0;
    cur_ring_d_ = -1;
    cur_breath_eye_opa_ = -1;
    last_breath_phase_ = last_breath_count_ = last_breath_round_ = -1;
    if (breath_frame_timer_ != nullptr) {
        lv_timer_resume(breath_frame_timer_);
    }
    ESP_LOGI(TAG, "Breathing exercise started (%d rounds)", breath_rounds_);
}

void MindBuddyDisplay::StopBreathing() {
    DisplayLockGuard lock(this);
    if (breathing_active_ || breath_done_until_tick_ > tick_) {
        ESP_LOGI(TAG, "Breathing exercise stopped");
    }
    breathing_active_ = false;
    breath_done_until_tick_ = 0;
}

bool MindBuddyDisplay::IsBreathing() {
    DisplayLockGuard lock(this);
    return breathing_active_;
}

void MindBuddyDisplay::StartMoodCheckIn() {
    DisplayLockGuard lock(this);
    StartMoodCheckInLocked();
}

void MindBuddyDisplay::StartMoodCheckInLocked() {
    if (breathing_active_ || mood_panel_ == nullptr) {
        return;  // the breathing exercise has priority
    }
    mood_active_ = true;
    mood_until_tick_ = tick_ + kMoodTimeoutTicks;
    mood_selected_ = -1;
    mood_highlight_until_tick_ = 0;
    HighlightMood(-1);
}

void MindBuddyDisplay::HighlightMood(int index) {
    for (int i = 0; i < kMoodCount; ++i) {
        lv_obj_t* cell = mood_cells_[i];
        if (cell == nullptr) {
            continue;
        }
        const bool selected = i == index;
        lv_obj_set_style_opa(cell, index < 0 || selected ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_style_border_width(cell, selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(cell, lv_color_hex(selected ? kColorFace : kColorPanelBorder),
                                      0);
        lv_obj_set_style_bg_color(cell, lv_color_hex(selected ? kColorSelectedBg : kColorPanelBg),
                                  0);
    }
}

void MindBuddyDisplay::SetChatMessage(const char* role, const char* content) {
    DisplayLockGuard lock(this);
    if (panel_ == nullptr || role == nullptr) {
        return;
    }
    const std::string text = content != nullptr ? content : "";
    const DeviceState state = Application::GetInstance().GetDeviceState();

    if (strcmp(role, "user") == 0) {
        // A new user utterance starts a new turn: drop the previous reply.
        assistant_sentences_.clear();
        assistant_turn_open_ = false;
        if (text.empty()) {
            if (subtitle_kind_ == SubtitleKind::kUser) {
                ShowIdleHint();
            }
            return;
        }
        awaiting_reply_ = true;
        tone_ = Tone::kNeutral;
        // Local voice stop: handled here on the device, so the exercise ends even
        // if the AI never answers or calls the stop tool. Only while breathing is
        // running, so "stop" in a normal conversation is left alone. The words are
        // still sent to the server as usual; the audio pipeline is not touched.
        if (breathing_active_ && mindy::IsBreathingStopCommand(text)) {
            breathing_active_ = false;
            breath_done_until_tick_ = 0;
            breath_cue_block_until_tick_ = tick_ + kStopCueBlockTicks;
            post_face_ = Face::kEmpathetic;
            post_until_tick_ = tick_ + kHappyTicks;
            ShowSubtitle(SubtitleKind::kNone, "Exercise stopped. That's okay.");
            ESP_LOGI(TAG, "Breathing exercise stopped by voice command");
            return;
        }
        ShowSubtitle(SubtitleKind::kUser, text);
        // Answer to the mood check-in: highlight the choice only when it is clear.
        // The reply itself still comes from the normal AI conversation.
        if (mood_active_) {
            mood_active_ = false;
            const int mood = ClassifyMood(text);
            if (mood >= 0) {
                mood_selected_ = mood;
                mood_highlight_until_tick_ = tick_ + kMoodHighlightTicks;
                HighlightMood(mood);
                ESP_LOGI(TAG, "Mood check-in answer: %s", kMoodNames[mood]);
            }
        }
    } else if (strcmp(role, "assistant") == 0) {
        if (text.empty()) {
            if (subtitle_kind_ == SubtitleKind::kAssistant) {
                assistant_sentences_.clear();
                assistant_turn_open_ = false;
                ShowIdleHint();
            }
            return;
        }
        if (state == kDeviceStateSpeaking) {
            // tts sentence_start chunks of one reply: accumulate them.
            if (!assistant_turn_open_) {
                assistant_sentences_.clear();
                assistant_turn_open_ = true;
            }
            awaiting_reply_ = false;
            assistant_sentences_.push_back(text);
            RefreshAssistantText();
            // Cues taken from the sentence Mindy is actually speaking.
            const std::string lower = Lower(text);
            const size_t end = lower.find_last_not_of(" \t\r\n\"')");
            asked_question_ = end != std::string::npos &&
                              (lower[end] == '?' ||
                               lower.compare(end >= 2 ? end - 2 : 0, 3, "\xEF\xBC\x9F") == 0);
            if (ContainsAny(lower, {"how are you feeling", "how do you feel", "how you're feeling",
                                    "how have you been feeling"})) {
                StartMoodCheckInLocked();
            }
            if (!breathing_active_ && tick_ >= breath_cue_block_until_tick_ &&
                ContainsAny(lower, {"let's do a breathing", "let's try a breathing",
                                    "let us do a breathing", "follow the circle",
                                    "breathing exercise together"})) {
                StartBreathingLocked(kBreathDefaultRounds);
            }
        } else if (state == kDeviceStateIdle) {
            // Startup wake-word hint from the application, not a reply. Rephrase
            // it with the wake words the loaded model really reports, so the
            // screen can never advertise a phrase the model does not detect.
            std::string words;
            for (const auto& word : Application::GetInstance().GetAudioService().GetWakeWords()) {
                if (!word.empty() && words.empty()) {
                    words = word;
                }
            }
            idle_hint_ = words.empty() ? text : "Say '" + words + "' to wake me.";
            ShowIdleHint();
        } else {
            // e.g. notification subtitles: one line replaces the previous one.
            assistant_sentences_.clear();
            assistant_turn_open_ = false;
            assistant_sentences_.push_back(text);
            RefreshAssistantText();
        }
    } else {
        // "system" (activation code, Wi-Fi setup, errors, version info).
        if (text == SystemInfo::GetUserAgent()) {
            // Boot banner "<board>/<version>": keep it in the serial log only so
            // it does not cover the companion screen.
            ESP_LOGI(TAG, "Firmware: %s", text.c_str());
            return;
        }
        if (text.empty()) {
            assistant_sentences_.clear();
            assistant_turn_open_ = false;
            ShowIdleHint();
            return;
        }
        ShowSubtitle(SubtitleKind::kSystem, text);
    }
}

void MindBuddyDisplay::RemoveChatMessage(const char* role, const char* content) {
    DisplayLockGuard lock(this);
    if (body_label_ == nullptr || content == nullptr) {
        return;
    }
    // The startup wake-word hint stays as the persistent idle hint.
    if (idle_hint_ == content) {
        return;
    }
    if (subtitle_kind_ != SubtitleKind::kNone &&
        strcmp(lv_label_get_text(body_label_), content) == 0) {
        assistant_sentences_.clear();
        assistant_turn_open_ = false;
        ShowIdleHint();
    }
}

void MindBuddyDisplay::ClearChatMessages() {
    DisplayLockGuard lock(this);
    assistant_sentences_.clear();
    assistant_turn_open_ = false;
    awaiting_reply_ = false;
    if (panel_ != nullptr) {
        ShowIdleHint();
    }
}

void MindBuddyDisplay::SetHideSubtitle(bool hide) {
    SpiLcdDisplay::SetHideSubtitle(hide);
    DisplayLockGuard lock(this);
    if (panel_ == nullptr) {
        return;
    }
    if (hide) {
        lv_obj_add_flag(panel_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(panel_, LV_OBJ_FLAG_HIDDEN);
    }
}

void MindBuddyDisplay::ShowSubtitle(SubtitleKind kind, const std::string& text) {
    subtitle_kind_ = kind;
    switch (kind) {
        case SubtitleKind::kUser:
            lv_label_set_text(role_label_, "YOU");
            lv_obj_set_style_text_color(role_label_, lv_color_hex(kColorUser), 0);
            break;
        case SubtitleKind::kAssistant:
            lv_label_set_text(role_label_, "MINDY");
            lv_obj_set_style_text_color(role_label_, lv_color_hex(kColorAssistant), 0);
            break;
        default:
            lv_label_set_text(role_label_, "");
            break;
    }

    uint32_t color = kColorText;
    if (kind == SubtitleKind::kNone) {
        color = kColorHint;
    } else if (kind == SubtitleKind::kAssistant && visual_ != Visual::kResponding) {
        color = kColorTextDim;  // previous reply, kept for reading
    }
    lv_obj_set_style_text_color(body_label_, lv_color_hex(color), 0);
    // Only touch the label when the text really changes (no flicker on repeats).
    if (strcmp(lv_label_get_text(body_label_), text.c_str()) != 0) {
        lv_label_set_text(body_label_, text.c_str());
        // Start at the first line; Tick() steps through longer text line by line.
        scroll_y_ = 0;
        scroll_wait_ = 0;
        lv_obj_scroll_to_y(body_box_, 0, LV_ANIM_OFF);
    }
}

void MindBuddyDisplay::ShowIdleHint() { ShowSubtitle(SubtitleKind::kNone, idle_hint_); }

void MindBuddyDisplay::RefreshAssistantText() {
    while (assistant_sentences_.size() > kMaxAssistantSentences) {
        assistant_sentences_.pop_front();
    }
    const lv_font_t* font = lv_obj_get_style_text_font(body_label_, LV_PART_MAIN);
    std::string joined;
    while (true) {
        joined.clear();
        for (const auto& sentence : assistant_sentences_) {
            if (!joined.empty()) {
                joined += ' ';
            }
            joined += sentence;
        }
        if (assistant_sentences_.size() <= 1) {
            break;
        }
        // Drop whole sentences from the front until the reply fits (UTF-8 safe).
        lv_point_t size;
        lv_text_get_size(&size, joined.c_str(), font, 0, 0, body_width_, LV_TEXT_FLAG_NONE);
        if (size.y <= body_max_height_) {
            break;
        }
        assistant_sentences_.pop_front();
    }
    ShowSubtitle(SubtitleKind::kAssistant, joined);
}

void MindBuddyDisplay::TickCallback(lv_timer_t* timer) {
    // Runs inside lv_timer_handler, which already holds the LVGL port lock.
    auto self = static_cast<MindBuddyDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->Tick();
    }
}

void MindBuddyDisplay::ApplyVisual(Visual visual) {
    visual_ = visual;
    const char* text = nullptr;
    uint32_t color = 0;
    switch (visual) {
        case Visual::kStarting:
            text = "STARTING";
            color = 0x16404D;
            break;
        case Visual::kSetup:
            text = "SETUP";
            color = 0x6B5A10;
            break;
        case Visual::kReady:
            text = "READY";
            color = 0x16404D;
            break;
        case Visual::kConnecting:
            text = "CONNECTING";
            color = 0x6B5A10;
            break;
        case Visual::kListening:
            text = "LISTENING";
            color = 0x006E8A;
            break;
        case Visual::kThinking:
            text = "THINKING";
            color = 0x4A3480;
            break;
        case Visual::kResponding:
            text = "RESPONDING";
            color = 0x00796B;
            break;
        case Visual::kMood:
            text = "MOOD CHECK-IN";
            color = 0x2E4A7A;
            break;
        case Visual::kBreathing:
            text = "BREATHING";
            color = 0x00695C;
            break;
        default:
            break;
    }
    if (text != nullptr) {
        lv_label_set_text(badge_label_, text);
        lv_obj_set_style_bg_color(badge_, lv_color_hex(color), 0);
        lv_obj_remove_flag(badge_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(badge_, LV_OBJ_FLAG_HIDDEN);
    }

    // Re-tint the body: a kept reply is dimmed once the device stops responding.
    if (subtitle_kind_ == SubtitleKind::kAssistant) {
        uint32_t body = visual == Visual::kResponding ? kColorText : kColorTextDim;
        lv_obj_set_style_text_color(body_label_, lv_color_hex(body), 0);
    }
    UpdateStatusText();
}

// Which eye / mouth parts an expression uses. Sizes and motion are applied every
// tick in Tick(); this only decides what is visible.
void MindBuddyDisplay::ApplyFace(Face face) {
    EyeStyle eyes = EyeStyle::kRound;
    bool smile = false;
    bool question = false;
    switch (face) {
        case Face::kReady:
        case Face::kEmpathetic:
            smile = true;
            break;
        case Face::kHappy:
        case Face::kCelebrating:
        case Face::kGreeting:
        case Face::kGoodbye:
            eyes = EyeStyle::kHappyArc;
            smile = true;
            break;
        case Face::kRelaxed:
            eyes = EyeStyle::kClosedArc;
            smile = true;
            break;
        case Face::kThinking:
        case Face::kConfused:
            question = true;
            break;
        case Face::kSpeaking:
            // The mouth bar animates with playback; the eyes follow the reply emotion.
            if (tone_ == Tone::kCelebrating || tone_ == Tone::kEncouraging ||
                tone_ == Tone::kProud) {
                eyes = EyeStyle::kHappyArc;
            } else if (tone_ == Tone::kRelaxed || tone_ == Tone::kSleepy) {
                eyes = EyeStyle::kClosedArc;
            }
            question = tone_ == Tone::kConfused;
            break;
        default:
            break;
    }
    auto show = [](lv_obj_t* obj, bool visible) {
        if (visible) {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    };
    show(eye_l_, eyes == EyeStyle::kRound);
    show(eye_r_, eyes == EyeStyle::kRound);
    show(happy_l_, eyes == EyeStyle::kHappyArc);
    show(happy_r_, eyes == EyeStyle::kHappyArc);
    show(closed_l_, eyes == EyeStyle::kClosedArc);
    show(closed_r_, eyes == EyeStyle::kClosedArc);
    show(mouth_smile_, smile);
    show(mouth_bar_, !smile);
    show(think_label_, question);
    face_state_ = face;
    cur_eye_style_ = eyes;
    cur_smile_ = smile;
    cur_question_ = question;
    cur_eye_w_ = cur_eye_h_ = -1;  // force a fresh size/position on the next tick
    cur_mouth_w_ = cur_mouth_h_ = -1;
}

void MindBuddyDisplay::SetEyeShape(int32_t width, int32_t height, bool anchor_bottom) {
    if (width == cur_eye_w_ && height == cur_eye_h_ && anchor_bottom == cur_eye_bottom_) {
        return;
    }
    cur_eye_w_ = width;
    cur_eye_h_ = height;
    cur_eye_bottom_ = anchor_bottom;
    // A lowered lid keeps the bottom edge (half-closed); blinking closes to the centre.
    const int32_t y = anchor_bottom ? eye_cy_ + eye_h_ / 2 - height : eye_cy_ - height / 2;
    const int32_t radius = LV_MAX(2, LV_MIN(width, height) / 3);
    const int32_t half_gap = eye_gap_ / 2;
    lv_obj_t* eyes[] = {eye_l_, eye_r_};
    const int32_t centers[] = {face_w_ / 2 - half_gap, face_w_ / 2 + half_gap};
    for (int i = 0; i < 2; ++i) {
        lv_obj_set_size(eyes[i], width, height);
        lv_obj_set_style_radius(eyes[i], radius, 0);
        lv_obj_set_pos(eyes[i], centers[i] - width / 2, y);
    }
}

void MindBuddyDisplay::SetMouthBar(int32_t width, int32_t height) {
    if (width == cur_mouth_w_ && height == cur_mouth_h_) {
        return;
    }
    cur_mouth_w_ = width;
    cur_mouth_h_ = height;
    lv_obj_set_size(mouth_bar_, width, height);
    lv_obj_set_style_radius(mouth_bar_, height / 2, 0);
    lv_obj_set_pos(mouth_bar_, face_w_ / 2 - width / 2, mouth_cy_ - height / 2);
}

void MindBuddyDisplay::SetFaceOpa(lv_opa_t opa) {
    if (opa == face_opa_) {
        return;
    }
    face_opa_ = opa;
    for (lv_obj_t* part : {eye_l_, eye_r_, mouth_bar_}) {
        lv_obj_set_style_bg_opa(part, opa, 0);
    }
    for (lv_obj_t* arc : {happy_l_, happy_r_, closed_l_, closed_r_, mouth_smile_}) {
        lv_obj_set_style_arc_opa(arc, opa, LV_PART_INDICATOR);
    }
}

// Guided breathing, paced only by elapsed time (lv_tick), never by audio.
// Returns true while the breathing view owns the face area.
bool MindBuddyDisplay::UpdateBreathing(DeviceState state) {
    if (state == kDeviceStateFatalError || state == kDeviceStateUpgrading ||
        state == kDeviceStateActivating || state == kDeviceStateWifiConfiguring) {
        breathing_active_ = false;  // device problems always end the exercise
        breath_done_until_tick_ = 0;
    }
    if (!breathing_active_ && breath_frame_timer_ != nullptr) {
        lv_timer_pause(breath_frame_timer_);
    }
    if (!breathing_active_ && tick_ >= breath_done_until_tick_) {
        return false;
    }

    const uint32_t cycle = kBreathInhaleMs + kBreathPauseMs + kBreathExhaleMs;
    int phase = 3;  // 0 inhale, 1 pause, 2 exhale, 3 done
    int32_t progress = 0;
    uint32_t remaining_ms = 0;
    int round = breath_rounds_;
    if (breathing_active_) {
        const uint32_t elapsed = lv_tick_elaps(breath_start_ms_);
        round = static_cast<int>(elapsed / cycle);
        if (round >= breath_rounds_) {
            // Last round finished: hold a gentle "well done", then a happy face.
            breathing_active_ = false;
            breath_done_until_tick_ = tick_ + kBreathDoneTicks;
            post_face_ = Face::kHappy;
            post_until_tick_ = breath_done_until_tick_ + kHappyTicks;
            ESP_LOGI(TAG, "Breathing exercise completed");
        } else {
            progress = BreathAt(elapsed % cycle, kBreathInhaleMs, kBreathPauseMs, kBreathExhaleMs,
                                &phase, &remaining_ms);
        }
    }
    SetBreathRing(progress, phase == 3);

    if (phase != last_breath_phase_) {
        last_breath_phase_ = phase;
        static const char* const kPhase[] = {"Breathe In", "Hold", "Breathe Out", "Well Done"};
        static const char* const kGuide[] = {"Breathe in gently...", "Hold softly...",
                                             "Breathe out slowly...", "Well done. Take your time."};
        lv_label_set_text(breath_phase_label_, kPhase[phase]);
        breath_status_ = kGuide[phase];
        // Calm closed eyes while breathing, "^ ^" when the exercise is complete.
        const bool done = phase == 3;
        const int32_t cx = width_ / 2;
        const int32_t cy = face_h_ / 2;
        for (int i = 0; i < 2; ++i) {
            lv_obj_t* eye = i == 0 ? breath_eye_l_ : breath_eye_r_;
            SetArcAngles(eye, done ? 200 : 20, done ? 340 : 160);
            lv_obj_set_pos(eye, cx + (i == 0 ? -9 : 9) - 7, done ? cy - 4 : cy - 9);
        }
    }
    const int count = phase == 3 ? 0 : static_cast<int>((remaining_ms + 999) / 1000);
    if (count != last_breath_count_) {
        last_breath_count_ = count;
        if (count > 0) {
            lv_label_set_text_fmt(breath_count_label_, "%d", count);
        } else {
            lv_label_set_text(breath_count_label_, "");
        }
    }
    const int shown_round = phase == 3 ? 0 : round + 1;
    if (shown_round != last_breath_round_) {
        last_breath_round_ = shown_round;
        if (shown_round > 0) {
            lv_label_set_text_fmt(breath_round_label_, "Round %d of %d", shown_round,
                                  breath_rounds_);
        } else {
            lv_label_set_text(breath_round_label_, "Completed");
        }
    }
    return true;
}

// Circle size and the calm eyes inside it. Progress 0..1000 maps the circle
// from its smallest to its largest size; the eyes brighten a little on the
// in-breath and soften on the out-breath. Only changed values are redrawn.
void MindBuddyDisplay::SetBreathRing(int32_t progress, bool done) {
    const int32_t diameter = done ? (ring_min_d_ + ring_max_d_) / 2
                                  : ring_min_d_ + (ring_max_d_ - ring_min_d_) * progress / 1000;
    if (diameter != cur_ring_d_) {
        cur_ring_d_ = diameter;
        lv_obj_set_size(breath_ring_, diameter, diameter);
        lv_obj_set_pos(breath_ring_, width_ / 2 - diameter / 2, face_h_ / 2 - diameter / 2);
    }
    const int32_t opa =
        done ? static_cast<int32_t>(LV_OPA_COVER) : (170 + 85 * progress / 1000) / 8 * 8;
    if (opa != cur_breath_eye_opa_) {
        cur_breath_eye_opa_ = opa;
        for (lv_obj_t* eye : {breath_eye_l_, breath_eye_r_}) {
            lv_obj_set_style_arc_opa(eye, static_cast<lv_opa_t>(LV_MIN(255, opa)),
                                     LV_PART_INDICATOR);
        }
    }
}

void MindBuddyDisplay::BreathFrameCallback(lv_timer_t* timer) {
    // Runs inside lv_timer_handler, which already holds the LVGL port lock.
    auto self = static_cast<MindBuddyDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->UpdateBreathFrame();
    }
}

// Circle only; phase text, rounds and completion stay in the 100 ms Tick().
void MindBuddyDisplay::UpdateBreathFrame() {
    if (!breathing_active_ || breath_ring_ == nullptr) {
        if (breath_frame_timer_ != nullptr) {
            lv_timer_pause(breath_frame_timer_);
        }
        return;
    }
    const uint32_t cycle = kBreathInhaleMs + kBreathPauseMs + kBreathExhaleMs;
    const uint32_t elapsed = lv_tick_elaps(breath_start_ms_);
    if (elapsed / cycle >= static_cast<uint32_t>(breath_rounds_)) {
        return;  // Tick() shows the completed state
    }
    int phase = 0;
    uint32_t remaining_ms = 0;
    SetBreathRing(BreathAt(elapsed % cycle, kBreathInhaleMs, kBreathPauseMs, kBreathExhaleMs,
                           &phase, &remaining_ms),
                  false);
}

// Mood check-in grid: shown while Mindy waits for the visitor's answer, plus a
// short highlight of a clearly recognised answer. Returns true while it owns the
// face area.
bool MindBuddyDisplay::UpdateMood(DeviceState state) {
    if (tick_ < mood_highlight_until_tick_) {
        return true;
    }
    if (!mood_active_) {
        return false;
    }
    if (tick_ >= mood_until_tick_) {
        mood_active_ = false;
        return false;
    }
    return state == kDeviceStateListening && !awaiting_reply_;
}

void MindBuddyDisplay::Tick() {
    if (face_ == nullptr || panel_ == nullptr) {
        return;
    }
    tick_++;
    auto& app = Application::GetInstance();
    const DeviceState state = app.GetDeviceState();

    if (static_cast<int>(state) != last_state_) {
        const int prev = last_state_;
        last_activity_tick_ = tick_;
        // Conversations always take over from idle life immediately.
        idle_expr_until_tick_ = 0;
        glance_until_tick_ = 0;
        // A finished reply leaves a short reaction that matches its emotion.
        if (prev == kDeviceStateSpeaking) {
            Face reaction = Face::kNone;
            switch (tone_) {
                case Tone::kCelebrating:
                    reaction = Face::kCelebrating;
                    break;
                case Tone::kEncouraging:
                case Tone::kProud:
                    reaction = Face::kHappy;
                    break;
                case Tone::kEmpathetic:
                    reaction = Face::kEmpathetic;
                    break;
                case Tone::kRelaxed:
                    reaction = Face::kRelaxed;
                    break;
                default:
                    break;
            }
            if (reaction != Face::kNone) {
                post_face_ = reaction;
                post_until_tick_ = tick_ + kHappyTicks;
            }
            asked_question_ = false;
        }
        // Entering Listening from outside a conversation starts a new one:
        // clear the previous conversation's text and greet the visitor.
        if (state == kDeviceStateListening && prev != kDeviceStateSpeaking &&
            prev != kDeviceStateListening) {
            assistant_sentences_.clear();
            post_until_tick_ = 0;
            tone_ = Tone::kNeutral;
            mood_active_ = false;
            mood_highlight_until_tick_ = 0;
            greeting_until_tick_ = tick_ + kWakeGreetingTicks;
            ShowSubtitle(SubtitleKind::kNone, kListeningHint);
        }
        if (state == kDeviceStateIdle) {
            if (!greeted_) {
                // First READY after boot: a short friendly greeting.
                greeted_ = true;
                greeting_until_tick_ = tick_ + kGreetingTicks;
            } else if (prev == kDeviceStateListening || prev == kDeviceStateSpeaking) {
                goodbye_until_tick_ = tick_ + kGoodbyeTicks;  // conversation finished
            }
            mood_active_ = false;  // an unanswered check-in ends with the conversation
            // Idle life starts calmly, not right on the state change.
            next_glance_tick_ = tick_ + 40 + Random(40);
            next_idle_expr_tick_ = tick_ + 200 + Random(200);
        }
        // Any state change ends the "waiting for a reply" phase; a fresh
        // listening turn (e.g. after a reply finished) starts as LISTENING.
        awaiting_reply_ = false;
        if (state != kDeviceStateSpeaking) {
            assistant_turn_open_ = false;
        }
        last_state_ = static_cast<int>(state);
    }

    // The base class may re-show the stock emoji (e.g. after a preview image).
    if (emoji_box_ != nullptr && !lv_obj_has_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }

    // ---- Priority 1: breathing exercise; then the mood check-in grid ----
    const bool breathing_view = UpdateBreathing(state);
    const bool mood_view = !breathing_view && UpdateMood(state);
    auto show = [](lv_obj_t* obj, bool visible) {
        if (visible == lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
            if (visible) {
                lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
            }
        }
    };
    show(breath_panel_, breathing_view);
    show(mood_panel_, mood_view);
    show(face_, !breathing_view && !mood_view);

    // ---- Face selection: speaking > thinking > listening > idle life ----
    Visual visual = Visual::kNone;
    Face face = Face::kReady;
    bool idle = false;
    const bool post_window = tick_ < post_until_tick_;
    switch (state) {
        // Before READY the face stays dimmed and pulsing, so the companion
        // never looks ready while the device is still starting or set up.
        case kDeviceStateUnknown:
        case kDeviceStateStarting:
            visual = Visual::kStarting;
            face = Face::kConnecting;
            break;
        case kDeviceStateWifiConfiguring:
        case kDeviceStateActivating:
        case kDeviceStateUpgrading:
            visual = Visual::kSetup;
            face = Face::kConnecting;
            break;
        case kDeviceStateIdle:
            visual = Visual::kReady;
            idle = true;
            if (tick_ < greeting_until_tick_) {
                face = Face::kGreeting;
            } else if (tick_ < goodbye_until_tick_) {
                face = Face::kGoodbye;
            } else if (post_window) {
                face = post_face_;
            } else if (tick_ < idle_expr_until_tick_) {
                face = idle_expr_;
            } else {
                face = Face::kReady;
            }
            break;
        case kDeviceStateConnecting:
            visual = Visual::kConnecting;
            face = Face::kConnecting;
            break;
        case kDeviceStateListening:
            visual = awaiting_reply_ ? Visual::kThinking : Visual::kListening;
            if (awaiting_reply_) {
                face = Face::kThinking;
            } else if (tick_ < greeting_until_tick_) {
                face = Face::kGreeting;
            } else if (post_window &&
                       (post_face_ == Face::kHappy || post_face_ == Face::kCelebrating)) {
                face = post_face_;
            } else {
                face = Face::kListening;
            }
            break;
        case kDeviceStateSpeaking:
        case kDeviceStateNotifying:
            visual = Visual::kResponding;
            face = Face::kSpeaking;
            break;
        default:
            break;
    }
    if (breathing_view) {
        visual = Visual::kBreathing;
    } else if (mood_view) {
        visual = Visual::kMood;
    }
    if (visual != visual_) {
        ApplyVisual(visual);
    } else if (breathing_view) {
        UpdateStatusText();  // guidance text follows the breathing phase
    }

    if (!breathing_view && !mood_view) {
        // Speaking eyes follow the reply emotion, which may arrive mid-reply.
        EyeStyle speaking_eyes = EyeStyle::kRound;
        if (tone_ == Tone::kCelebrating || tone_ == Tone::kEncouraging || tone_ == Tone::kProud) {
            speaking_eyes = EyeStyle::kHappyArc;
        } else if (tone_ == Tone::kRelaxed || tone_ == Tone::kSleepy) {
            speaking_eyes = EyeStyle::kClosedArc;
        }
        const bool speaking_look_changed =
            face == Face::kSpeaking &&
            (cur_eye_style_ != speaking_eyes || cur_question_ != (tone_ == Tone::kConfused));
        if (face != face_state_ || speaking_look_changed) {
            ApplyFace(face);
        }

        // ---- Idle life scheduler (Idle state only) ----
        if (idle && face == Face::kReady) {
            // Occasional small expression: a smile, a curious look, or after a
            // long quiet period a sleepy one.
            if (tick_ >= next_idle_expr_tick_) {
                const bool long_idle = tick_ - last_activity_tick_ > kSleepyAfterTicks;
                const uint32_t pick = Random(long_idle ? 3 : 2);
                idle_expr_ =
                    pick == 0 ? Face::kHappy : (pick == 1 ? Face::kCurious : Face::kSleepy);
                idle_expr_until_tick_ =
                    tick_ + (idle_expr_ == Face::kSleepy ? 40 : 20) + Random(15);
                next_idle_expr_tick_ = tick_ + 250 + Random(250);
            }
            // Occasional glance to one side, then back to the centre.
            if (tick_ >= next_glance_tick_) {
                glance_target_ = Random(2) == 0 ? -6 : 6;
                glance_until_tick_ = tick_ + 12 + Random(12);
                next_glance_tick_ = tick_ + 50 + Random(70);
            }
        }

        // ---- Per-tick motion ----
        // Natural blink every ~3-7 s (randomised), sometimes twice in a row.
        bool blink = false;
        if (face == Face::kReady || face == Face::kListening || face == Face::kCurious) {
            if (tick_ >= next_blink_tick_) {
                blink = true;
                if (tick_ > next_blink_tick_) {  // eyes were closed for one tick
                    blink = false;
                    if (double_blink_) {
                        double_blink_ = false;
                        next_blink_tick_ = tick_ + 2;
                    } else {
                        double_blink_ = Random(5) == 0;
                        next_blink_tick_ = tick_ + 30 + Random(40);
                    }
                }
            }
        }

        int32_t float_y = 0;
        int32_t glance_goal = 0;  // horizontal target, eased below
        bool eased_glance = true;
        int32_t glance_x = 0;
        lv_opa_t opa = LV_OPA_COVER;
        switch (face) {
            case Face::kReady: {
                // Calm float, slow "breathing" glow and occasional glances.
                float_y = Wave(tick_, 40, 2);
                const int32_t breath = 224 + Wave(tick_, 60, 31);
                opa = static_cast<lv_opa_t>(LV_MIN(255, breath / 8 * 8 + 7));
                glance_goal = tick_ < glance_until_tick_ ? glance_target_ : 0;
                SetEyeShape(eye_w_, blink ? 4 : eye_h_, false);
                break;
            }
            case Face::kHappy:
                float_y = Wave(tick_, 40, 2);  // warm, smiling float
                break;
            case Face::kCelebrating:
                float_y = -LV_ABS(Wave(tick_, 8, 3));  // small joyful hops
                break;
            case Face::kGreeting:
                float_y = Wave(tick_, 10, 2);  // bright, friendly bob
                break;
            case Face::kGoodbye:
                // Gentle side-to-side sway, like a small wave goodbye.
                eased_glance = false;
                glance_x = Wave(tick_, 16, 4);
                float_y = Wave(tick_, 40, 1);
                break;
            case Face::kRelaxed:
                float_y = Wave(tick_, 60, 1);
                opa = 230;
                break;
            case Face::kCurious:
                // Slightly raised, wider-open eyes and a small round mouth.
                float_y = Wave(tick_, 40, 2) - 2;
                glance_goal = glance_target_ != 0 ? glance_target_ / 2 : 3;
                SetEyeShape(eye_w_ + 4, blink ? 4 : eye_h_ + 8, false);
                SetMouthBar(10, 10);
                break;
            case Face::kEmpathetic:
                // Soft, lowered lids with a gentle smile.
                float_y = Wave(tick_, 50, 1);
                opa = 225;
                SetEyeShape(eye_w_, eye_h_ * 70 / 100, true);
                break;
            case Face::kSleepy:
                // Half-closed eyes during a long quiet period.
                float_y = Wave(tick_, 80, 1);
                opa = 190;
                SetEyeShape(eye_w_, LV_MAX(6, eye_h_ * 30 / 100), true);
                SetMouthBar(eye_w_ / 4, 4);
                break;
            case Face::kConfused:
                eased_glance = false;
                glance_x = Wave(tick_, 30, 3);
                SetEyeShape(eye_w_ - 2, eye_h_ * 85 / 100, false);
                SetMouthBar(eye_w_ / 3, 4);
                break;
            case Face::kConnecting:
                opa = static_cast<lv_opa_t>(170 + Wave(tick_, 20, 70));
                SetEyeShape(eye_w_, eye_h_, false);
                SetMouthBar(eye_w_ / 3, 5);
                break;
            case Face::kListening:
                // Attentive: slightly larger eyes, closed mouth.
                float_y = Wave(tick_, 24, 1);
                SetEyeShape(eye_w_ + 4, blink ? 4 : eye_h_ + 4, false);
                SetMouthBar(eye_w_ / 2, 5);
                break;
            case Face::kThinking:
                // Half-lidded eyes glancing slowly side to side, short flat mouth.
                eased_glance = false;
                glance_x = Wave(tick_, 50, 4);
                SetEyeShape(eye_w_, eye_h_ * 55 / 100, true);
                SetMouthBar(eye_w_ / 3, 4);
                break;
            case Face::kSpeaking: {
                // Eyes and movement follow the server's emotion for this reply.
                switch (tone_) {
                    case Tone::kCelebrating:
                        float_y = -LV_ABS(Wave(tick_, 8, 2));
                        break;
                    case Tone::kEncouraging:
                        float_y = Wave(tick_, 30, 2);
                        break;
                    case Tone::kProud:
                        float_y = -2;
                        break;
                    case Tone::kEmpathetic:
                        opa = 225;  // supportive: soft and steady
                        SetEyeShape(eye_w_, eye_h_ * 70 / 100, true);
                        break;
                    case Tone::kCurious:
                        SetEyeShape(eye_w_ + 4, eye_h_ + 6, false);
                        break;
                    case Tone::kConfused:
                        SetEyeShape(eye_w_ - 2, eye_h_ * 85 / 100, false);
                        break;
                    case Tone::kRelaxed:
                    case Tone::kSleepy:
                        float_y = Wave(tick_, 60, 1);
                        break;
                    default:
                        float_y = Wave(tick_, 12, 1);
                        // A spoken question gets slightly raised, curious eyes.
                        SetEyeShape(eye_w_ + (asked_question_ ? 4 : 0),
                                    eye_h_ + (asked_question_ ? 6 : 0), false);
                        break;
                }
                // Move the mouth only while decoded speech is really being played.
                const bool playing = !app.GetAudioService().IsPlaybackIdle();
                if (playing) {
                    static const int8_t kOpenPattern[] = {12, 6, 10, 4, 12, 8};
                    const int32_t h = kOpenPattern[tick_ % 6] * eye_h_ / 50;
                    const int32_t w =
                        tone_ == Tone::kCelebrating ? eye_w_ * 70 / 100 : eye_w_ * 55 / 100;
                    SetMouthBar(w, LV_MAX(4, h));
                } else {
                    SetMouthBar(eye_w_ / 2, 5);
                }
                break;
            }
            default:
                break;
        }
        SetFaceOpa(opa);

        if (eased_glance) {
            // Ease 2 px per tick towards the goal so glances start and return smoothly.
            glance_x = face_offset_x_;
            if (glance_x < glance_goal) {
                glance_x = LV_MIN(glance_goal, glance_x + 2);
            } else if (glance_x > glance_goal) {
                glance_x = LV_MAX(glance_goal, glance_x - 2);
            }
        }
        if (float_y != face_offset_y_) {
            face_offset_y_ = float_y;
            lv_obj_set_style_translate_y(face_, float_y, 0);
        }
        if (glance_x != face_offset_x_) {
            face_offset_x_ = glance_x;
            lv_obj_set_style_translate_x(face_, glance_x, 0);
        }
    }

    // Text taller than the body: step down one line every ~1.8 s,
    // hold the end for ~3 s, then return to the top so nothing stays hidden.
    if (body_box_ != nullptr && body_label_ != nullptr) {
        const int32_t max_scroll =
            lv_obj_get_height(body_label_) - lv_obj_get_content_height(body_box_);
        if (max_scroll > 0) {
            const bool at_end = scroll_y_ >= max_scroll;
            if (++scroll_wait_ >= (at_end ? 30u : 18u)) {
                scroll_wait_ = 0;
                const int32_t line_h =
                    lv_font_get_line_height(lv_obj_get_style_text_font(body_label_, LV_PART_MAIN));
                scroll_y_ = at_end ? 0 : LV_MIN(max_scroll, scroll_y_ + line_h);
                lv_obj_scroll_to_y(body_box_, scroll_y_, LV_ANIM_OFF);
            }
        }
    }
}
