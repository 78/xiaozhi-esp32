#pragma once

#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>
#include <string>
#include <vector>

#include "ssid_manager.h"

/**
 * 轻量 WiFi 漫游模块（连接保持期间基于信号的 AP 间切换）。
 *
 * 背景：station 是"粘滞客户端"，只在建立连接那一刻按信号选择 AP，连上之后
 * 即使信号变弱也不会主动切换到更强的同名/已保存 AP。本模块补上这一能力。
 *
 * 工作方式：
 * - 当前信号低于阈值时由 WIFI_EVENT_STA_BSS_RSSI_LOW 事件触发一次评估。
 * - 全信道扫描后，仅在"已保存"的网络中寻找信号比当前强 kRoamMargin(dB) 的 AP，
 *   带迟滞，避免在两个 AP 之间来回横跳。
 * - 漫游时先把目标 BSSID 写入 station 配置，再 esp_wifi_disconnect()，由 station
 *   自身的断线重连逻辑使用新配置连接，不替换或绕过现有联网组件。
 * - kCooldownMs 冷却时间限制切换频率。
 *
 * 注意：本模块只在 WiFi 射频内部做 AP 到 AP 的漫游，与 4G/WiFi 之间的网络
 * 类型切换完全无关，不会触发蜂窝网络或影响流量。
 */
class WifiRoaming {
public:
    static constexpr int8_t kRssiThreshold = -75;     // dBm，低于此值才考虑漫游
    static constexpr int8_t kRoamMargin = 9;          // 候选 AP 必须比当前强 9dB
    static constexpr uint32_t kCooldownMs = 30000;    // 两次漫游最小间隔
    static constexpr uint32_t kTaskStackBytes = 6144;
    static constexpr const char* kLogTag = "WifiRoaming";

    static WifiRoaming& Instance() {
        static WifiRoaming instance;
        return instance;
    }

    // 需在默认事件循环已创建、且 WiFi 驱动初始化之后调用。
    void Start() {
        if (started_) {
            return;
        }
        esp_err_t err = esp_event_handler_instance_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiRoaming::EventHandler, this, &event_instance_);
        if (err != ESP_OK) {
            ESP_LOGE(kLogTag, "Failed to register roaming event handler: %s", esp_err_to_name(err));
            return;
        }
        started_ = true;
        // 驱动可能尚未启动，这里失败也无妨；连接成功后会重新设置。
        esp_wifi_set_rssi_threshold(kRssiThreshold);
        ESP_LOGI(kLogTag, "WiFi roaming enabled (threshold=%d margin=%d cooldown=%ums)",
                 kRssiThreshold, kRoamMargin, kCooldownMs);
    }

private:
    esp_event_handler_instance_t event_instance_ = nullptr;
    bool started_ = false;
    int64_t last_roam_time_us_ = 0;
    bool evaluating_ = false;

    static void EventHandler(void* arg, esp_event_base_t base, int32_t id, void* data) {
        auto* self = static_cast<WifiRoaming*>(arg);
        if (id == WIFI_EVENT_STA_CONNECTED) {
            esp_wifi_set_rssi_threshold(kRssiThreshold);
        } else if (id == WIFI_EVENT_STA_BSS_RSSI_LOW) {
            self->RequestEvaluate();
        }
    }

    void RequestEvaluate() {
        if (evaluating_) {
            return;
        }
        int64_t now = esp_timer_get_time();
        if (now - last_roam_time_us_ < static_cast<int64_t>(kCooldownMs) * 1000) {
            return;
        }
        evaluating_ = true;
        BaseType_t ok = xTaskCreate(&WifiRoaming::EvaluateTask, "wifi_roam",
                                    kTaskStackBytes, this, 5, nullptr);
        if (ok != pdPASS) {
            evaluating_ = false;
            ESP_LOGE(kLogTag, "Failed to create roaming task");
        }
    }

    static void EvaluateTask(void* arg) {
        auto* self = static_cast<WifiRoaming*>(arg);
        self->Evaluate();
        self->evaluating_ = false;
        vTaskDelete(nullptr);
    }

    void Evaluate() {
        // 当前连接信息
        wifi_ap_record_t current;
        if (esp_wifi_sta_get_ap_info(&current) != ESP_OK) {
            return;
        }
        ESP_LOGI(kLogTag, "Roam check: current %s rssi=%d ch=%d",
                 current.ssid, current.rssi, current.primary);

        // 阻塞式全信道扫描（连接保持期间会短暂占用信道，属正常）
        esp_err_t err = esp_wifi_scan_start(nullptr, true);
        if (err != ESP_OK) {
            ESP_LOGW(kLogTag, "Roam scan failed: %s", esp_err_to_name(err));
            return;
        }

        uint16_t ap_num = 0;
        esp_wifi_scan_get_ap_num(&ap_num);
        if (ap_num == 0) {
            return;
        }
        std::vector<wifi_ap_record_t> aps(ap_num);
        esp_wifi_scan_get_ap_records(&ap_num, aps.data());

        auto saved = SsidManager::GetInstance().GetSsidList();

        const wifi_ap_record_t* best = nullptr;
        bool best_same_ssid = false;

        for (const auto& ap : aps) {
            // 必须是已保存的网络
            bool known = false;
            for (const auto& s : saved) {
                if (strcmp(reinterpret_cast<const char*>(ap.ssid), s.ssid.c_str()) == 0) {
                    known = true;
                    break;
                }
            }
            if (!known) {
                continue;
            }
            // 信号必须显著优于当前
            if (ap.rssi < current.rssi + kRoamMargin) {
                continue;
            }
            bool same_ssid = strcmp(reinterpret_cast<const char*>(ap.ssid),
                                    reinterpret_cast<const char*>(current.ssid)) == 0;
            // 同 SSID 优先；其次按信号强度
            if (best == nullptr ||
                (same_ssid && !best_same_ssid) ||
                (same_ssid == best_same_ssid && ap.rssi > best->rssi)) {
                best = &ap;
                best_same_ssid = same_ssid;
            }
        }

        if (best == nullptr) {
            ESP_LOGI(kLogTag, "No better saved AP found, stay on current BSSID");
            return;
        }

        // 找到目标网络的密码
        std::string password;
        for (const auto& s : saved) {
            if (strcmp(reinterpret_cast<const char*>(best->ssid), s.ssid.c_str()) == 0) {
                password = s.password;
                break;
            }
        }

        wifi_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        size_t ssid_len = strlen(reinterpret_cast<const char*>(best->ssid));
        memcpy(cfg.sta.ssid, best->ssid, ssid_len < sizeof(cfg.sta.ssid) ? ssid_len : sizeof(cfg.sta.ssid));
        size_t pass_len = password.size();
        memcpy(cfg.sta.password, password.data(),
               pass_len < sizeof(cfg.sta.password) ? pass_len : sizeof(cfg.sta.password));
        cfg.sta.channel = best->primary;
        memcpy(cfg.sta.bssid, best->bssid, 6);
        cfg.sta.bssid_set = true;

        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(kLogTag, "Failed to set roaming config: %s", esp_err_to_name(err));
            return;
        }

        last_roam_time_us_ = esp_timer_get_time();
        ESP_LOGI(kLogTag, "Roaming to %s rssi=%d ch=%d", best->ssid, best->rssi, best->primary);
        // 断开后 station 会用新配置自动重连到目标 BSSID
        esp_wifi_disconnect();
    }
};
