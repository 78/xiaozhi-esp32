#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>

#include <driver/uart.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "config.h"
#include "custom_action_store.h"
#include "mcp_server.h"
#include "mini_kame.h"

namespace {
constexpr char TAG[] = "QuadrupedController";
constexpr int SERVO_PINS[SERVO_COUNT] = {
    SERVO_FRONT_RIGHT_HIP_GPIO, SERVO_FRONT_LEFT_HIP_GPIO, SERVO_FRONT_RIGHT_LEG_GPIO,
    SERVO_FRONT_LEFT_LEG_GPIO,  SERVO_BACK_RIGHT_HIP_GPIO, SERVO_BACK_LEFT_HIP_GPIO,
    SERVO_BACK_RIGHT_LEG_GPIO,  SERVO_BACK_LEFT_LEG_GPIO,
};

enum class Action : uint8_t {
    WALK_FORWARD,
    WALK_BACKWARD,
    RUN_FORWARD,
    RUN_BACKWARD,
    TURN_LEFT,
    TURN_RIGHT,
    SIT,
    STAND,
    LIE_DOWN,
    SWAY,
    HELLO,
    DANCE,
    PUSH_UP,
    MOONWALK,
    UP_DOWN,
    FRONT_BACK,
    JUMP,
    JUMP_FORWARD,
    HOME,
    CUSTOM,
    SET_TRIM,
};

struct ActionMessage {
    Action action;
    int steps;
    int period_ms;
    int servo;
    int trim;
    uint32_t sequence;
    char custom_action_id[CUSTOM_ACTION_ID_SIZE];
    int repeat;
};

class QuadrupedController {
public:
    QuadrupedController() {
        queue_ = xQueueCreate(1, sizeof(ActionMessage));
        if (queue_ == nullptr || !robot_.Init(SERVO_PINS)) {
            ESP_LOGE(TAG, "Quadruped initialization failed");
            return;
        }

        if (!custom_actions_.Init()) {
            ESP_LOGW(TAG, "Custom action storage is unavailable");
        }
        robot_.SetAbortCallback(AbortRequested, this);
        if (xTaskCreate(MotionTask, "quadruped_motion", 6144, this, 5, nullptr) != pdPASS) {
            ESP_LOGE(TAG, "Motion task creation failed");
            return;
        }

        // 控制台可以输出日志，但 UART 收发接口仍需要安装驱动。
        esp_err_t uart_err = ESP_OK;
        if (!uart_is_driver_installed(UART_NUM_0)) {
            uart_err = uart_driver_install(
                UART_NUM_0, 2048, 0, 0, nullptr, 0);
        }

        // 驱动安装成功后，才启动自定义动作接收任务。
        if (uart_err != ESP_OK) {
            ESP_LOGE(TAG, "UART0 initialization failed: %s",
                     esp_err_to_name(uart_err));
        } else if (xTaskCreate(SerialTask, "quadruped_qact", 4096,
                               this, 3, nullptr) != pdPASS) {
            ESP_LOGE(TAG, "Custom action serial task creation failed");
        } else {
            ESP_LOGI(TAG, "Custom action UART0 ready");
        }

        RegisterMcpTools();
        ESP_LOGI(TAG, "Quadruped controller ready");
    }

private:
    static bool AbortRequested(void* context) {
        auto* controller = static_cast<QuadrupedController*>(context);
        return controller->latest_sequence_.load(std::memory_order_relaxed) !=
               controller->active_sequence_;
    }

    static void MotionTask(void* context) {
        auto* controller = static_cast<QuadrupedController*>(context);
        ActionMessage message;
        while (true) {
            if (xQueueReceive(controller->queue_, &message, portMAX_DELAY) != pdTRUE) {
                continue;
            }
            controller->active_sequence_ = message.sequence;
            controller->moving_.store(true, std::memory_order_relaxed);
            controller->Execute(message);
            controller->moving_.store(false, std::memory_order_relaxed);
        }
    }

    void Submit(Action action, int steps = 1, int period_ms = 550, int servo = 0, int trim = 0) {
        const uint32_t sequence = latest_sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
        const ActionMessage message{action, steps, period_ms, servo, trim, sequence};
        xQueueOverwrite(queue_, &message);
    }

    bool SubmitCustom(const std::string& action_id, int repeat) {
        if (repeat < 1 || repeat > 10 || custom_actions_.IsUploadActive() ||
            !custom_actions_.HasAction(action_id)) {
            return false;
        }
        const uint32_t sequence = latest_sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
        ActionMessage message{};
        message.action = Action::CUSTOM;
        message.sequence = sequence;
        message.repeat = repeat;
        std::strncpy(message.custom_action_id, action_id.c_str(),
                     sizeof(message.custom_action_id) - 1);
        xQueueOverwrite(queue_, &message);
        return true;
    }

    static void SerialTask(void* context) {
        auto* controller = static_cast<QuadrupedController*>(context);
        char line[1024]{};
        std::size_t length = 0;
        uint8_t buffer[256]{};
        while (true) {
            // 空闲时等待首字节，之后立即读取已到达的数据，避免延迟逐行应答。
            const int first = uart_read_bytes(UART_NUM_0, buffer, 1, pdMS_TO_TICKS(100));
            if (first < 0) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            if (first == 0) {
                // 空闲超时后丢弃断传留下的半行。
                length = 0;
                continue;
            }

            const int remaining = uart_read_bytes(UART_NUM_0, buffer + 1, sizeof(buffer) - 1, 0);
            const int received = 1 + std::max(remaining, 0);
            for (int index = 0; index < received; ++index) {
                const char value = static_cast<char>(buffer[index]);
                if (value == '\n') {
                    line[length] = '\0';
                    if (std::strncmp(line, "@QACT ", 6) == 0) {
                        std::string reply;
                        if (std::strncmp(line, "@QACT BEGIN ", 12) == 0 &&
                            controller->moving_.load(std::memory_order_relaxed)) {
                            reply = "ERR BUSY\n";
                        } else {
                            reply = controller->custom_actions_.HandleLine(line);
                        }
                        if (!reply.empty()) {
                            uart_write_bytes(UART_NUM_0, reply.data(), reply.size());
                        }
                    }
                    length = 0;
                    continue;
                }
                if (length + 1 < sizeof(line)) {
                    line[length++] = value;
                } else {
                    length = 0;
                }
            }
        }
    }

    bool SubmitNamedAction(const std::string& action, int steps, int period_ms) {
        if (action == "forward")
            Submit(Action::WALK_FORWARD, steps, period_ms);
        else if (action == "backward")
            Submit(Action::WALK_BACKWARD, steps, period_ms);
        else if (action == "run_forward")
            Submit(Action::RUN_FORWARD, steps, period_ms);
        else if (action == "run_backward")
            Submit(Action::RUN_BACKWARD, steps, period_ms);
        else if (action == "turn_left")
            Submit(Action::TURN_LEFT, steps, period_ms);
        else if (action == "turn_right")
            Submit(Action::TURN_RIGHT, steps, period_ms);
        else if (action == "sit")
            Submit(Action::SIT);
        else if (action == "stand")
            Submit(Action::STAND);
        else if (action == "lie_down")
            Submit(Action::LIE_DOWN);
        else if (action == "sway")
            Submit(Action::SWAY);
        else if (action == "hello")
            Submit(Action::HELLO);
        else if (action == "dance")
            Submit(Action::DANCE, steps, period_ms);
        else if (action == "push_up")
            Submit(Action::PUSH_UP, steps, period_ms);
        else if (action == "moonwalk")
            Submit(Action::MOONWALK, steps, period_ms);
        else if (action == "up_down")
            Submit(Action::UP_DOWN, steps, period_ms);
        else if (action == "front_back")
            Submit(Action::FRONT_BACK, steps, period_ms);
        else if (action == "jump")
            Submit(Action::JUMP);
        else if (action == "jump_forward")
            Submit(Action::JUMP_FORWARD);
        else if (action == "home" || action == "stop")
            Submit(Action::HOME);
        else
            return false;
        return true;
    }

    void Execute(const ActionMessage& message) {
        const float steps = static_cast<float>(message.steps);
        const float period = static_cast<float>(message.period_ms);
        switch (message.action) {
            case Action::WALK_FORWARD:
                robot_.Walk(0, steps, period);
                break;
            case Action::WALK_BACKWARD:
                robot_.Walk(1, steps, period);
                break;
            case Action::RUN_FORWARD:
                robot_.Run(1, steps, period);
                break;
            case Action::RUN_BACKWARD:
                robot_.Run(0, steps, period);
                break;
            case Action::TURN_LEFT:
                robot_.TurnLeft(steps, period);
                break;
            case Action::TURN_RIGHT:
                robot_.TurnRight(steps, period);
                break;
            case Action::SIT:
                robot_.Sit();
                break;
            case Action::STAND:
                robot_.StandUp();
                break;
            case Action::LIE_DOWN:
                robot_.LieDown();
                break;
            case Action::SWAY:
                robot_.Sway();
                break;
            case Action::HELLO:
                robot_.Hello();
                break;
            case Action::DANCE:
                robot_.Dance(steps, period);
                break;
            case Action::PUSH_UP:
                robot_.PushUp(steps, period);
                break;
            case Action::MOONWALK:
                robot_.MoonwalkLeft(steps, period);
                break;
            case Action::UP_DOWN:
                robot_.UpDown(steps, period);
                break;
            case Action::FRONT_BACK:
                robot_.FrontBack(steps, period);
                break;
            case Action::JUMP:
                robot_.Jump();
                break;
            case Action::JUMP_FORWARD:
                robot_.JumpForward();
                break;
            case Action::HOME:
                robot_.Home();
                break;
            case Action::CUSTOM: {
                const std::size_t frame_count =
                    custom_actions_.GetFrameCount(message.custom_action_id);
                for (int repeat = 0;
                     repeat < message.repeat && frame_count > 0 && !AbortRequested(this);
                     ++repeat) {
                    for (std::size_t frame_index = 0;
                         frame_index < frame_count && !AbortRequested(this); ++frame_index) {
                        CustomActionFrame frame{};
                        if (!custom_actions_.GetFrame(message.custom_action_id, frame_index,
                                                      frame)) {
                            return;
                        }
                        robot_.MoveToAngles(frame.DurationMs, frame.Angles);
                    }
                }
                break;
            }
            case Action::SET_TRIM:
                robot_.SetTrim(message.servo, message.trim);
                robot_.StoreTrim();
                robot_.Home();
                break;
        }
    }

    void RegisterMcpTools() {
        auto& mcp_server = McpServer::GetInstance();
        mcp_server.AddTool(
            "self.spider.list_custom_actions",
            "列出已经下载到四足机器人的自定义动作，返回动作编号、名称和描述。", PropertyList(),
            [this](const PropertyList&) -> ReturnValue { return custom_actions_.ListJson(); });

        mcp_server.AddTool("self.spider.play_custom_action",
                           "播放已经下载的自定义动作。action_id 必须来自动作列表，repeat "
                           "是播放次数，范围 1 到 10。",
                           PropertyList({
                               Property("action_id", kPropertyTypeString, ""),
                               Property("repeat", kPropertyTypeInteger, 1, 1, 10),
                           }),
                           [this](const PropertyList& properties) -> ReturnValue {
                               const auto action_id = properties["action_id"].value<std::string>();
                               const int repeat = properties["repeat"].value<int>();
                               if (!SubmitCustom(action_id, repeat)) {
                                   return "找不到自定义动作、动作正在下载或播放参数无效";
                               }
                               return true;
                           });

        mcp_server.AddTool(
            "self.spider.action",
            "控制四足机器人动作。action 可选 forward、backward、run_forward、"
            "run_backward、turn_left、turn_right、sit、stand、lie_down、sway、hello、"
            "dance、push_up、moonwalk、up_down、front_back、jump、jump_forward、home、"
            "stop。steps 是动作次数；period_ms 是单次周期，数值越小动作越快。",
            PropertyList({
                Property("action", kPropertyTypeString, "stand"),
                Property("steps", kPropertyTypeInteger, 3, 1, 20),
                Property("period_ms", kPropertyTypeInteger, 700, 300, 3000),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                const auto action = properties["action"].value<std::string>();
                const int steps = properties["steps"].value<int>();
                const int period_ms = properties["period_ms"].value<int>();
                if (!SubmitNamedAction(action, steps, period_ms)) {
                    return "不支持的四足动作: " + action;
                }
                return true;
            });

        mcp_server.AddTool("self.spider.stop", "立即停止当前动作并恢复站姿", PropertyList(),
                           [this](const PropertyList&) -> ReturnValue {
                               Submit(Action::HOME);
                               return true;
                           });

        mcp_server.AddTool("self.spider.get_status", "获取四足机器人状态", PropertyList(),
                           [this](const PropertyList&) -> ReturnValue {
                               return moving_.load(std::memory_order_relaxed) ? "moving" : "idle";
                           });

        mcp_server.AddUserOnlyTool(
            "self.spider.set_trim", "校准舵机并保存到 NVS。servo 为 0 到 7，trim 为 -45 到 45 度。",
            PropertyList({
                Property("servo", kPropertyTypeInteger, 0, 0, SERVO_COUNT - 1),
                Property("trim", kPropertyTypeInteger, 0, -45, 45),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                Submit(Action::SET_TRIM, 1, 550, properties["servo"].value<int>(),
                       properties["trim"].value<int>());
                return true;
            });
    }

    MiniKame robot_;
    CustomActionStore custom_actions_;
    QueueHandle_t queue_ = nullptr;
    std::atomic<uint32_t> latest_sequence_{0};
    std::atomic<bool> moving_{false};
    uint32_t active_sequence_ = 0;
};
}  // namespace

void InitializeQuadrupedController() { static QuadrupedController controller; }
