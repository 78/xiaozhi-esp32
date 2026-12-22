#include "mini_kame.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <driver/ledc.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>

namespace {
constexpr char TAG[] = "MiniKame";
constexpr float PI_VALUE = 3.14159265358979323846F;
constexpr int SERVO_MIN_US = 544;
constexpr int SERVO_MAX_US = 2400;
constexpr int PWM_FREQUENCY_HZ = 50;
constexpr uint32_t PWM_MAX_DUTY = (1U << 14) - 1U;
constexpr int POSTURE_TRANSITION_MS = 800;
constexpr float STANDING_POSITION[SERVO_COUNT] = {110, 70, 90, 90, 70, 110, 90, 90};
constexpr char NVS_NAMESPACE[] = "quadruped";

uint64_t NowMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }

void DelayMs(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(std::max<uint32_t>(ms, 1))); }
}  // namespace

Oscillator::Oscillator() : reference_ms_(NowMs()) {}

float Oscillator::Refresh() const {
    if (stopped_ || period_ms_ <= 0) {
        return static_cast<float>(offset_);
    }
    const uint64_t delta_ms = (NowMs() - reference_ms_) % static_cast<uint64_t>(period_ms_);
    const float radians = static_cast<float>(delta_ms) * 2.0F * PI_VALUE / period_ms_ +
                          static_cast<float>(phase_degrees_) * 2.0F * PI_VALUE / 360.0F;
    return static_cast<float>(amplitude_) * std::sin(radians) + offset_;
}

void Oscillator::Start() {
    reference_ms_ = NowMs();
    stopped_ = false;
}

void Oscillator::SetPeriod(int period_ms) { period_ms_ = period_ms; }

void Oscillator::SetAmplitude(int amplitude) { amplitude_ = amplitude; }

void Oscillator::SetPhase(int phase_degrees) { phase_degrees_ = phase_degrees; }

void Oscillator::SetOffset(int offset) { offset_ = offset; }

void Oscillator::SetTime(uint64_t reference_ms) {
    reference_ms_ = reference_ms;
    stopped_ = false;
}

MiniKame::MiniKame() : trim_{}, servo_position_{} {}

bool MiniKame::Init(const int pins[SERVO_COUNT]) {
    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_14_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = PWM_FREQUENCY_HZ;
    timer.clk_cfg = LEDC_AUTO_CLK;
    if (ledc_timer_config(&timer) != ESP_OK) {
        return false;
    }

    for (int i = 0; i < SERVO_COUNT; ++i) {
        ledc_channel_config_t channel = {};
        channel.gpio_num = pins[i];
        channel.speed_mode = LEDC_LOW_SPEED_MODE;
        channel.channel = static_cast<ledc_channel_t>(i);
        channel.timer_sel = LEDC_TIMER_0;
        if (ledc_channel_config(&channel) != ESP_OK) {
            ESP_LOGE(TAG, "Servo[%d] GPIO%d initialization failed", i, pins[i]);
            return false;
        }
        oscillators_[i].Start();
        servo_position_[i] = 90.0F;
    }

    LoadTrim();
    Home();
    return true;
}

void MiniKame::SetAbortCallback(AbortCallback callback, void* context) {
    abort_callback_ = callback;
    abort_context_ = context;
}

bool MiniKame::ShouldAbort() const { return abort_callback_ && abort_callback_(abort_context_); }

void MiniKame::SetServo(int id, float target) {
    if (id < 0 || id >= SERVO_COUNT) {
        return;
    }
    const float angle = std::clamp(target + trim_[id], 0.0F, 180.0F);
    const float pulse_us = SERVO_MIN_US + angle / 180.0F * (SERVO_MAX_US - SERVO_MIN_US);
    const uint32_t duty =
        static_cast<uint32_t>(pulse_us * PWM_FREQUENCY_HZ * PWM_MAX_DUTY / 1000000.0F);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, static_cast<ledc_channel_t>(id), duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, static_cast<ledc_channel_t>(id));
    servo_position_[id] = target;
}

void MiniKame::Execute(float steps, const float period[SERVO_COUNT],
                       const int amplitude[SERVO_COUNT], const int offset[SERVO_COUNT],
                       const int phase[SERVO_COUNT]) {
    const uint64_t start = NowMs();
    for (int i = 0; i < SERVO_COUNT; ++i) {
        oscillators_[i].SetPeriod(static_cast<int>(period[i]));
        oscillators_[i].SetAmplitude(amplitude[i]);
        oscillators_[i].SetPhase(phase[i]);
        oscillators_[i].SetOffset(offset[i]);
        oscillators_[i].SetTime(start);
    }
    const uint64_t end = start + static_cast<uint64_t>(period[0] * steps);
    while (NowMs() < end && !ShouldAbort()) {
        for (int i = 0; i < SERVO_COUNT; ++i) {
            SetServo(i, oscillators_[i].Refresh());
        }
        DelayMs(10);
    }
}

void MiniKame::Run(int direction, float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {15, 15, 15, 15, 15, 15, 15, 15};
    int offset[8] = {105, 75, 90, 90, 75, 105, 90, 90};
    int phase[8] = {0, 0, 90, 90, 180, 180, 90, 90};
    if (direction == 1) {
        phase[0] = phase[1] = 180;
        phase[4] = phase[5] = 0;
    }
    Execute(steps, period, amplitude, offset, phase);
}

/**
 * @brief 使用与 IDF 工程一致的前进、后退步态。
 * @param direction 1 前进，0 后退。
 * @param steps 步态周期数。
 * @param period_ms 单个周期的时长，单位毫秒。
 */
void MiniKame::Walk(int direction, float steps, float period_ms) {
    if (period_ms < 2.0F || steps <= 0.0F) {
        return;
    }

    constexpr float HIP_DEG = 20.0F;
    constexpr float LIFT_DEG = 25.0F;
    constexpr float STANCE_DEG = 6.0F;

    const uint64_t start = NowMs();
    const uint64_t cycle_ms = static_cast<uint64_t>(period_ms);
    const uint64_t duration_ms = static_cast<uint64_t>(period_ms * steps);

    while (!ShouldAbort()) {
        const uint64_t elapsed = NowMs() - start;
        if (elapsed >= duration_ms) {
            break;
        }

        const float phase =
            static_cast<float>(elapsed % cycle_ms) / cycle_ms;
        const float hip_delta =
            (direction == 0 ? -HIP_DEG : HIP_DEG) *
            std::cos(2.0F * PI_VALUE * phase);

        const bool first_half = phase < 0.5F;
        const float half_progress =
            first_half ? phase * 2.0F : (phase - 0.5F) * 2.0F;
        const float envelope = std::sin(PI_VALUE * half_progress);

        for (int i = 0; i < SERVO_COUNT; ++i) {
            float target = STANDING_POSITION[i];

            if (i == FRONT_RIGHT_HIP || i == FRONT_LEFT_HIP) {
                target -= hip_delta;
            } else if (i == BACK_RIGHT_HIP || i == BACK_LEFT_HIP) {
                target += hip_delta;
            } else {
                // 两组对角腿交替摆动。
                const bool is_swing =
                    first_half
                        ? (i == FRONT_LEFT_LEG || i == BACK_RIGHT_LEG)
                        : (i == FRONT_RIGHT_LEG || i == BACK_LEFT_LEG);

                const int lift_sign =
                    (i == FRONT_RIGHT_LEG || i == BACK_LEFT_LEG) ? -1 : 1;

                target += lift_sign *
                          (is_swing ? LIFT_DEG : -STANCE_DEG) * envelope;
            }

            SetServo(i, std::round(target));
        }

        DelayMs(10);
    }

    // 被新命令打断时，直接交给新动作；正常结束才恢复站姿。
    // if (!ShouldAbort()) {
    //     StandUp();
    // }
}

void MiniKame::TurnRight(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {15, 15, 15, 15, 15, 15, 15, 15};
    int offset[8] = {105, 75, 90, 90, 75, 105, 90, 90};
    int phase[8] = {0, 180, 90, 90, 180, 0, 90, 90};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::TurnLeft(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {15, 15, 15, 15, 15, 15, 15, 15};
    int offset[8] = {105, 75, 90, 90, 75, 105, 90, 90};
    int phase[8] = {180, 0, 90, 90, 0, 180, 90, 90};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::Dance(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {0, 0, 40, 40, 0, 0, 40, 40};
    int offset[8] = {120, 60, 90, 90, 60, 120, 90, 90};
    int phase[8] = {0, 0, 0, 270, 0, 0, 90, 180};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::FrontBack(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {30, 30, 25, 25, 30, 30, 25, 25};
    int offset[8] = {110, 70, 90, 90, 70, 110, 90, 90};
    int phase[8] = {0, 180, 270, 90, 0, 180, 90, 270};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::MoonwalkLeft(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {0, 0, 45, 45, 0, 0, 45, 45};
    int offset[8] = {90, 90, 90, 90, 90, 90, 90, 90};
    int phase[8] = {0, 0, 0, 120, 0, 0, 180, 290};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::UpDown(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {0, 0, 35, 35, 0, 0, 35, 35};
    int offset[8] = {110, 70, 90, 90, 70, 110, 90, 90};
    int phase[8] = {0, 0, 90, 270, 180, 180, 270, 90};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::PushUp(float steps, float period_ms) {
    float period[8] = {period_ms, period_ms, period_ms, period_ms,
                       period_ms, period_ms, period_ms, period_ms};
    int amplitude[8] = {0, 0, 40, 40, 0, 0, 0, 0};
    int offset[8] = {90, 90, 90, 90, 25, 155, 90, 90};
    int phase[8] = {0, 0, 0, 180, 0, 0, 0, 180};
    Execute(steps, period, amplitude, offset, phase);
}

void MiniKame::MoveServos(int time_ms, const float target[SERVO_COUNT]) {
    float initial[SERVO_COUNT];
    std::memcpy(initial, servo_position_, sizeof(initial));
    const uint64_t start = NowMs();
    while (!ShouldAbort()) {
        const uint64_t elapsed = NowMs() - start;
        const float progress =
            time_ms <= 0 ? 1.0F : std::min(1.0F, static_cast<float>(elapsed) / time_ms);
        for (int i = 0; i < SERVO_COUNT; ++i) {
            SetServo(i, initial[i] + (target[i] - initial[i]) * progress);
        }
        if (progress >= 1.0F) {
            break;
        }
        DelayMs(10);
    }
}

void MiniKame::Sway() {
    constexpr int SWAY_ANGLE = 30;
    constexpr int SWAY_PERIOD_MS = 600;
    constexpr int SWAY_CYCLES = 3;
    const float period[8] = {SWAY_PERIOD_MS, SWAY_PERIOD_MS, SWAY_PERIOD_MS, SWAY_PERIOD_MS,
                             SWAY_PERIOD_MS, SWAY_PERIOD_MS, SWAY_PERIOD_MS, SWAY_PERIOD_MS};
    const int amplitude[8] = {0, 0, SWAY_ANGLE, SWAY_ANGLE, 0, 0, SWAY_ANGLE, SWAY_ANGLE};
    const int phase[8] = {0, 0, 0, 0, 0, 0, 180, 180};
    int offset[8];
    for (int i = 0; i < SERVO_COUNT; ++i) {
        offset[i] = static_cast<int>(STANDING_POSITION[i]);
    }
    MoveServos(POSTURE_TRANSITION_MS, STANDING_POSITION);
    if (!ShouldAbort()) {
        Execute(SWAY_CYCLES, period, amplitude, offset, phase);
    }
    if (!ShouldAbort()) {
        MoveServos(300, STANDING_POSITION);
    }
}

void MiniKame::Hello() {
    const float sitting[8] = {105, 75, 25, 155, 110, 70, 100, 80};
    MoveServos(150, sitting);
    if (ShouldAbort()) {
        return;
    }
    float period[8] = {350, 350, 350, 350, 350, 350, 350, 350};
    int amplitude[8] = {0, 50, 0, 50, 0, 0, 0, 0};
    int offset[8] = {105, 40, 80, 100, 110, 70, 155, 90};
    int phase[8] = {0, 0, 0, 90, 0, 0, 0, 0};
    Execute(4, period, amplitude, offset, phase);
}

void MiniKame::Jump() {
    const float sitting[8] = {105, 75, 80, 100, 100, 80, 155, 25};
    MoveServos(150, sitting);
    if (!ShouldAbort()) {
        Home();
    }
}

void MiniKame::JumpForward() {
    constexpr float HIP_SWING_ANGLE = 10.0F;
    constexpr float CROUCH_ANGLE = 15.0F;
    constexpr float EXTEND_ANGLE = 10.0F;
    constexpr float LAND_BEND_ANGLE = 8.0F;
    constexpr int HIP_FORWARD_SIGN[8] = {-1, 1, 0, 0, -1, 1, 0, 0};
    constexpr int LEG_BEND_SIGN[8] = {0, 0, 1, -1, 0, 0, -1, 1};
    float crouch[8];
    float push[8];
    float landing[8];
    for (int i = 0; i < SERVO_COUNT; ++i) {
        crouch[i] = STANDING_POSITION[i] + HIP_FORWARD_SIGN[i] * HIP_SWING_ANGLE +
                    LEG_BEND_SIGN[i] * CROUCH_ANGLE;
        push[i] = STANDING_POSITION[i] - HIP_FORWARD_SIGN[i] * HIP_SWING_ANGLE -
                  LEG_BEND_SIGN[i] * EXTEND_ANGLE;
        landing[i] = STANDING_POSITION[i] + LEG_BEND_SIGN[i] * LAND_BEND_ANGLE;
    }
    MoveServos(400, STANDING_POSITION);
    if (ShouldAbort())
        return;
    MoveServos(500, crouch);
    if (ShouldAbort())
        return;
    MoveServos(160, push);
    if (ShouldAbort())
        return;
    MoveServos(250, landing);
    if (ShouldAbort())
        return;
    MoveServos(500, STANDING_POSITION);
}

void MiniKame::Sit() {
    const float position[8] = {110, 70, 90, 90, 70, 110, 135, 45};
    MoveServos(POSTURE_TRANSITION_MS, position);
}

void MiniKame::LieDown() {
    const float position[8] = {110, 70, 45, 135, 70, 110, 135, 45};
    MoveServos(POSTURE_TRANSITION_MS, position);
}

void MiniKame::StandUp() { MoveServos(POSTURE_TRANSITION_MS, STANDING_POSITION); }

void MiniKame::Home() {
    for (int i = 0; i < SERVO_COUNT; ++i) {
        SetServo(i, STANDING_POSITION[i]);
    }
}

void MiniKame::MoveToAngles(int duration_ms, const uint8_t angles[SERVO_COUNT]) {
    float target[SERVO_COUNT];
    for (int index = 0; index < SERVO_COUNT; ++index) {
        target[index] = static_cast<float>(angles[index]);
    }
    MoveServos(duration_ms, target);
}

void MiniKame::SetTrim(int index, int value) {
    if (index >= 0 && index < SERVO_COUNT && value >= -90 && value <= 90) {
        trim_[index] = value;
    }
}

int MiniKame::GetTrim(int index) const {
    return index >= 0 && index < SERVO_COUNT ? trim_[index] : 0;
}

bool MiniKame::StoreTrim() {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t result = nvs_set_blob(handle, "trim", trim_, sizeof(trim_));
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    return result == ESP_OK;
}

bool MiniKame::LoadTrim() {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t size = sizeof(trim_);
    const esp_err_t result = nvs_get_blob(handle, "trim", trim_, &size);
    nvs_close(handle);
    if (result != ESP_OK || size != sizeof(trim_)) {
        std::memset(trim_, 0, sizeof(trim_));
        return false;
    }
    for (int& value : trim_) {
        if (value < -90 || value > 90) {
            value = 0;
        }
    }
    ESP_LOGI(TAG, "Servo trim loaded from NVS");
    return true;
}
