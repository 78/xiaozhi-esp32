#ifndef MINDBUDDY_DISPLAY_H
#define MINDBUDDY_DISPLAY_H

#include "device_state.h"
#include "display/lcd_display.h"

#include <deque>
#include <string>

// MindBuddy companion screen for the 320x240 SPI TFT.
//
// Keeps the stock LcdDisplay top status bar and replaces the emoji character with:
//  - a drawn face for the companion "Mindy": two glowing rounded eyes and a small
//    mouth (LVGL primitives only) whose expression follows the device state
//    (READY / LISTENING / THINKING / SPEAKING ...) and the server emotion,
//    with calm idle life (breathing glow, blinking, glances, small expressions)
//  - a mood check-in grid (six spoken mood choices) and a guided breathing
//    circle, shown in the face area while those interactions are active
//  - a bounded subtitle panel (YOU / MINDY) below the face, with the state
//    badge in its header row
//
// Panel, pins and LVGL setup are untouched; only the UI built on top changes.
class MindBuddyDisplay : public SpiLcdDisplay {
public:
    MindBuddyDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                     int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y,
                     bool swap_xy);
    ~MindBuddyDisplay();

    void SetupUI() override;
    void SetStatus(const char* status) override;
    bool SetEmotion(const char* emotion) override;
    void SetTheme(Theme* theme) override;
    void SetChatMessage(const char* role, const char* content) override;
    void RemoveChatMessage(const char* role, const char* content) override;
    void ClearChatMessages() override;
    void SetHideSubtitle(bool hide) override;

    // Wellness interactions (thread-safe; called from MCP tools or text cues).
    void StartBreathing(int rounds);
    void StopBreathing();
    void StartMoodCheckIn();
    bool IsBreathing();

    // Breathing pace. Gentle defaults: no breath holding, longer exhale.
    static constexpr uint32_t kBreathInhaleMs = 4000;
    static constexpr uint32_t kBreathPauseMs = 1500;
    static constexpr uint32_t kBreathExhaleMs = 5500;
    static constexpr int kBreathDefaultRounds = 3;
    static constexpr int kBreathMaxRounds = 5;

private:
    enum class Visual {
        kNone,
        kStarting,
        kSetup,
        kReady,
        kConnecting,
        kListening,
        kThinking,
        kResponding,
        kMood,
        kBreathing
    };
    enum class Face {
        kNone,
        kReady,
        kConnecting,
        kListening,
        kThinking,
        kSpeaking,
        kHappy,
        kCelebrating,
        kCurious,
        kEmpathetic,
        kGreeting,
        kGoodbye,
        kRelaxed,
        kSleepy,
        kConfused
    };
    // Tone of the last server "llm" emotion, used to shape the face.
    enum class Tone {
        kNeutral,
        kCelebrating,
        kEncouraging,
        kProud,
        kRelaxed,
        kEmpathetic,
        kCurious,
        kConfused,
        kSleepy
    };
    enum class EyeStyle { kRound, kHappyArc, kClosedArc };
    enum class SubtitleKind { kNone, kUser, kAssistant, kSystem };
    static constexpr int kMoodCount = 6;

    static void TickCallback(lv_timer_t* timer);
    // ~30 fps timer that only runs during the breathing exercise, so the
    // circle grows and shrinks smoothly instead of in 100 ms steps.
    static void BreathFrameCallback(lv_timer_t* timer);
    void UpdateBreathFrame();
    void SetBreathRing(int32_t progress, bool done);
    void ApplyCompanionStyle();
    void BuildMoodPanel(int32_t y, int32_t height);
    void BuildBreathPanel(int32_t y, int32_t height);
    void Tick();
    bool UpdateBreathing(DeviceState state);
    bool UpdateMood(DeviceState state);
    void ApplyVisual(Visual visual);
    void ApplyFace(Face face);
    void SetEyeShape(int32_t width, int32_t height, bool anchor_bottom);
    void SetMouthBar(int32_t width, int32_t height);
    void SetFaceOpa(lv_opa_t opa);
    void ShowSubtitle(SubtitleKind kind, const std::string& text);
    void ShowIdleHint();
    void RefreshAssistantText();
    void UpdateStatusText();
    void HighlightMood(int index);
    void StartMoodCheckInLocked();
    void StartBreathingLocked(int rounds);
    uint32_t Random(uint32_t range);

    // Owned LVGL objects (children of the screen, never of base-owned objects).
    lv_obj_t* face_ = nullptr;   // transparent container for the whole face
    lv_obj_t* eye_l_ = nullptr;  // rounded LED-style eyes
    lv_obj_t* eye_r_ = nullptr;
    lv_obj_t* happy_l_ = nullptr;  // curved "^" eyes (happy, celebrating, greeting)
    lv_obj_t* happy_r_ = nullptr;
    lv_obj_t* closed_l_ = nullptr;  // closed "u" eyes (relaxed)
    lv_obj_t* closed_r_ = nullptr;
    lv_obj_t* mouth_bar_ = nullptr;    // closed / open mouth
    lv_obj_t* mouth_smile_ = nullptr;  // small smile arc
    lv_obj_t* think_label_ = nullptr;  // small "?" while thinking / confused
    lv_obj_t* mood_panel_ = nullptr;   // mood check-in grid (same area as the face)
    lv_obj_t* mood_cells_[kMoodCount] = {};
    lv_obj_t* breath_panel_ = nullptr;  // guided breathing (same area as the face)
    lv_obj_t* breath_ring_ = nullptr;
    lv_obj_t* breath_eye_l_ = nullptr;
    lv_obj_t* breath_eye_r_ = nullptr;
    lv_obj_t* breath_phase_label_ = nullptr;
    lv_obj_t* breath_count_label_ = nullptr;
    lv_obj_t* breath_round_label_ = nullptr;
    lv_obj_t* panel_ = nullptr;
    lv_obj_t* header_ = nullptr;
    lv_obj_t* badge_ = nullptr;
    lv_obj_t* badge_label_ = nullptr;
    lv_obj_t* role_label_ = nullptr;
    lv_obj_t* body_box_ = nullptr;
    lv_obj_t* body_label_ = nullptr;
    lv_timer_t* tick_timer_ = nullptr;
    lv_timer_t* breath_frame_timer_ = nullptr;  // paused unless breathing

    // All fields below are only touched while holding the LVGL lock
    // (DisplayLockGuard on the main task, or inside the lv_timer callback).
    Visual visual_ = Visual::kNone;
    Face face_state_ = Face::kNone;
    EyeStyle cur_eye_style_ = EyeStyle::kRound;
    bool cur_smile_ = false;
    bool cur_question_ = false;
    SubtitleKind subtitle_kind_ = SubtitleKind::kNone;
    int last_state_ = -1;
    bool awaiting_reply_ = false;       // user STT received, waiting for assistant reply
    bool assistant_turn_open_ = false;  // appending sentence chunks of one reply
    bool asked_question_ = false;       // last spoken sentence ended with '?'
    Tone tone_ = Tone::kNeutral;        // tone of the last server emotion
    Face post_face_ = Face::kNone;      // short reaction after a reply ends
    uint32_t post_until_tick_ = 0;
    std::deque<std::string> assistant_sentences_;
    std::string idle_hint_;
    uint32_t tick_ = 0;
    uint32_t next_blink_tick_ = 40;
    bool double_blink_ = false;  // occasionally blink twice
    // Idle life scheduler (ticks of kTickPeriodMs).
    uint32_t rng_ = 0x6D696E64;  // xorshift state
    uint32_t next_glance_tick_ = 80;
    uint32_t glance_until_tick_ = 0;
    int32_t glance_target_ = 0;
    uint32_t next_idle_expr_tick_ = 300;
    uint32_t idle_expr_until_tick_ = 0;
    Face idle_expr_ = Face::kReady;
    uint32_t greeting_until_tick_ = 0;
    uint32_t goodbye_until_tick_ = 0;
    uint32_t last_activity_tick_ = 0;
    bool greeted_ = false;  // greeting shown on the first READY
    // Mood check-in.
    bool mood_active_ = false;
    uint32_t mood_until_tick_ = 0;
    int mood_selected_ = -1;
    uint32_t mood_highlight_until_tick_ = 0;
    // Guided breathing (paced by elapsed LVGL time, not by audio).
    bool breathing_active_ = false;
    int breath_rounds_ = kBreathDefaultRounds;
    uint32_t breath_start_ms_ = 0;
    uint32_t breath_done_until_tick_ = 0;       // "well done" hold after the last round
    uint32_t breath_cue_block_until_tick_ = 0;  // no spoken-cue restart right after a stop
    const char* breath_status_ = nullptr;       // top-bar guidance for the current phase
    int32_t cur_ring_d_ = -1;
    int32_t cur_breath_eye_opa_ = -1;
    int last_breath_phase_ = -1;
    int last_breath_count_ = -1;
    int last_breath_round_ = -1;
    // Layout.
    int32_t eye_w_ = 0;  // base eye size from the layout
    int32_t eye_h_ = 0;
    int32_t face_w_ = 0;      // face container width
    int32_t face_h_ = 0;      // face container height
    int32_t eye_cy_ = 0;      // eye centre line inside the face container
    int32_t mouth_cy_ = 0;    // mouth centre line inside the face container
    int32_t cur_eye_w_ = -1;  // last applied size (avoid redundant redraws)
    int32_t cur_eye_h_ = -1;
    bool cur_eye_bottom_ = false;
    int32_t cur_mouth_w_ = -1;
    int32_t cur_mouth_h_ = -1;
    int32_t eye_gap_ = 0;
    int32_t face_offset_y_ = 0;
    int32_t face_offset_x_ = 0;
    lv_opa_t face_opa_ = LV_OPA_COVER;
    int32_t ring_min_d_ = 0;
    int32_t ring_max_d_ = 0;
    int32_t body_max_height_ = 0;
    int32_t body_width_ = 0;
    int32_t scroll_y_ = 0;
    uint32_t scroll_wait_ = 0;
};

#endif  // MINDBUDDY_DISPLAY_H
