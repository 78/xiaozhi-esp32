#include "board_mcp_tool.h"

#include <esp_log.h>
#include <esp_lcd_panel_ops.h>

#include <string>

#include "backlight.h"
#include "settings.h"

static const char* TAG = "BoardMcpTool";

esp_err_t BoardMcpTool::ApplyScreenState(bool on)
{
    esp_err_t ret = ESP_OK;
    if (panel_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    if (on) {
        // 开屏：先退出睡眠（SLPOUT），再开显示（DISPON）
        backlight_->RestoreBrightness();
        ret = esp_lcd_panel_disp_sleep(panel_, false);
        if (ret == ESP_OK) {
            ret = esp_lcd_panel_disp_on_off(panel_, true);
        }
    } else {
        // 关屏：先关显示（DISPOFF），再进睡眠（SLPIN）
        backlight_->SetBrightness(0);
        ret = esp_lcd_panel_disp_on_off(panel_, false);
        if (ret == ESP_OK) {
            ret = esp_lcd_panel_disp_sleep(panel_, true);
        }
    }
    return ret;
}

// ---- self.screen.control ----

ToolResult BoardMcpTool::HandleScreenControl(const PropertyList& properties)
{
    auto cmd = properties["control"].value<bool>();

    esp_err_t ret = ApplyScreenState(cmd);
    if (cmd) {

    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Screen control failed: %s", esp_err_to_name(ret));
        return std::unexpected("Screen control failed: " + std::string(esp_err_to_name(ret)));
    }

    // 屏状态持久化到 NVS，供开机恢复使用
    Settings settings("display", true);
    settings.SetBool(kScreenStateKey, cmd);

    CJsonUniquePtr result(cJSON_CreateObject());
    if (result == nullptr) {
        return std::unexpected("Out of memory");
    }
    cJSON_AddStringToObject(result.get(), "cmd", "success");
    cJSON_AddStringToObject(result.get(), "status", cmd ? "on" : "off");
    return result.release();
}
