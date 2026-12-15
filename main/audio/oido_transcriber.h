#ifndef OIDO_TRANSCRIBER_H
#define OIDO_TRANSCRIBER_H

/*
 * Optional offline English transcript of the user's speech (CONFIG_USE_OIDO_LOCAL_TRANSCRIPT).
 *
 * While voice processing is on, AudioService passes the same 16 kHz mono PCM it encodes for the
 * server to this class. A low-priority task runs the Oído recognizer on it and reports the text of
 * each utterance. The audio sent to the server is not changed.
 *
 * Oído (https://github.com/lokutor-ai/oido) is pulled in as the managed component lokutor/oido. Its
 * code is GPL-3.0-or-later and its model files are CC BY-NC-SA 4.0 (non-commercial); see the help
 * of USE_OIDO_LOCAL_TRANSCRIPT in main/Kconfig.projbuild.
 */

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>

struct oido;

class OidoTranscriber {
public:
    OidoTranscriber() = default;
    ~OidoTranscriber() = default;
    OidoTranscriber(const OidoTranscriber&) = delete;
    OidoTranscriber& operator=(const OidoTranscriber&) = delete;

    // Maps the model partitions and creates the recognizer and its task. Returns false (and the
    // feature stays off) if the partitions are missing or memory is short.
    bool Initialize();
    // Voice processing started / stopped. Stop() lets the current utterance finish.
    void Start();
    void Stop();
    // Called from the audio input path; copies the samples into a ring buffer and never blocks.
    void Feed(const std::vector<int16_t>& pcm);
    // Called from the transcriber task with the text of each utterance.
    void OnTranscript(std::function<void(const std::string& text)> callback);

private:
    void Task();
    void Drain();

    struct oido* recognizer_ = nullptr;
    StreamBufferHandle_t ring_ = nullptr;
    TaskHandle_t task_ = nullptr;
    StackType_t* task_stack_ = nullptr;
    StaticTask_t* task_buffer_ = nullptr;
    std::atomic<bool> active_{false};
    std::function<void(const std::string&)> on_transcript_;
};

#endif  // OIDO_TRANSCRIBER_H
