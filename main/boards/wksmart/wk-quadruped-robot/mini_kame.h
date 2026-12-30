#pragma once

#include <cstdint>

enum ServoIndex : int {
    FRONT_RIGHT_HIP = 0,
    FRONT_LEFT_HIP,
    FRONT_RIGHT_LEG,
    FRONT_LEFT_LEG,
    BACK_RIGHT_HIP,
    BACK_LEFT_HIP,
    BACK_RIGHT_LEG,
    BACK_LEFT_LEG,
    SERVO_COUNT,
};

class Oscillator {
public:
    Oscillator();
    float Refresh() const;
    void Start();
    void SetPeriod(int period_ms);
    void SetAmplitude(int amplitude);
    void SetPhase(int phase_degrees);
    void SetOffset(int offset);
    void SetTime(uint64_t reference_ms);

private:
    int period_ms_ = 2000;
    int amplitude_ = 50;
    int phase_degrees_ = 0;
    int offset_ = 0;
    bool stopped_ = true;
    uint64_t reference_ms_ = 0;
};

class MiniKame {
public:
    using AbortCallback = bool (*)(void* context);

    MiniKame();
    bool Init(const int pins[SERVO_COUNT]);
    void SetAbortCallback(AbortCallback callback, void* context);

    void Run(int direction = 1, float steps = 1, float period_ms = 550);
    void Walk(int direction = 1, float steps = 3, float period_ms = 700);
    void TurnLeft(float steps, float period_ms);
    void TurnRight(float steps, float period_ms);
    void MoonwalkLeft(float steps, float period_ms);
    void Dance(float steps, float period_ms);
    void UpDown(float steps, float period_ms);
    void PushUp(float steps, float period_ms);
    void FrontBack(float steps, float period_ms);
    void Sway();
    void Hello();
    void Jump();
    void JumpForward();
    void Sit();
    void LieDown();
    void StandUp();
    void Home();
    void MoveToAngles(int duration_ms, const uint8_t angles[SERVO_COUNT]);

    void SetTrim(int index, int value);
    int GetTrim(int index) const;
    bool StoreTrim();
    bool LoadTrim();

private:
    bool ShouldAbort() const;
    void SetServo(int id, float target);
    void MoveServos(int time_ms, const float target[SERVO_COUNT]);
    void Execute(float steps, const float period[SERVO_COUNT], const int amplitude[SERVO_COUNT],
                 const int offset[SERVO_COUNT], const int phase[SERVO_COUNT]);

    Oscillator oscillators_[SERVO_COUNT];
    int trim_[SERVO_COUNT];
    float servo_position_[SERVO_COUNT];
    AbortCallback abort_callback_ = nullptr;
    void* abort_context_ = nullptr;
};
