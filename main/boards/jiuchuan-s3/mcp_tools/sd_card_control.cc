#include "board_mcp_tool.h"

#include <string>

#include "sd_audio_player.h"
#include "sd_card.h"

// ---- self.sdcard.player_ctl ----

ToolResult BoardMcpTool::HandleSdCardControl(const PropertyList& properties)
{
    if (!sd_card_.IsMounted()) {
        return std::unexpected("TF card is not mounted");
    }
    const std::string action = properties["action"].value<std::string>();

    if (action == "pause") {
        sd_audio_.Pause();
    } else if (action == "resume") {
        sd_audio_.Resume();
    } else if (action == "stop") {
        sd_audio_.Stop();
    } else if (action == "volume") {
        const int volume = properties["volume"].value<int>();
        sd_audio_.SetVolume(static_cast<uint8_t>(volume < 0 ? 0 : volume));
    } else {
        return std::unexpected("Unknown action: " + action +
                               " (expected pause/resume/stop/volume)");
    }

    CJsonUniquePtr result(cJSON_CreateObject());
    if (result == nullptr) {
        return std::unexpected("Out of memory");
    }
    cJSON_AddStringToObject(result.get(), "action", action.c_str());
    cJSON_AddBoolToObject(result.get(), "playing", sd_audio_.IsPlaying());
    cJSON_AddBoolToObject(result.get(), "paused", sd_audio_.IsPaused());
    cJSON_AddNumberToObject(result.get(), "volume", sd_audio_.Volume());
    return result.release();
}
