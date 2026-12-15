#include "codecs/no_audio_codec.h"
#include "config.h"
#include "display/lcd_display.h"
#include "mcp_server.h"
#include "mindbuddy_display.h"
#include "mindbuddy_speaker_codec.h"
#ifdef CONFIG_USE_CUSTOM_WAKE_WORD
#include "mindbuddy_mic_codec.h"
#endif
#if MINDBUDDY_SPEAKER_TEST
#include "mindbuddy_speaker_test_codec.h"
#endif
#include "wifi_board.h"

#include <driver/spi_common.h>
#include <driver/spi_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>

#if defined(LCD_TYPE_ILI9341_SERIAL)
#include "esp_lcd_ili9341.h"
#endif

#define TAG "MindBuddyBoard"

class MindBuddyBoard : public WifiBoard {
private:
    LcdDisplay* display_ = nullptr;
    MindBuddyDisplay* mindy_display_ = nullptr;  // same object as display_

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};

        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;

        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);

        ESP_ERROR_CHECK(spi_bus_initialize(DISPLAY_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        ESP_LOGI(TAG, "Initializing MindBuddy display");

        esp_lcd_panel_io_spi_config_t io_config = {};

        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 10 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;

        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(DISPLAY_SPI_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};

        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;

#if defined(LCD_TYPE_ILI9341_SERIAL)
        ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(panel_io, &panel_config, &panel));
#else
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
#endif

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));

        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR));

        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY));

        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y));

        mindy_display_ = new MindBuddyDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                              DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                              DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        display_ = mindy_display_;

        ESP_LOGI(TAG, "MindBuddy display initialized");
    }

    // Device-side MCP tools so the AI conversation can drive Mindy's wellness
    // screens. The AI decides when to use them; the device only shows visuals.
    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        mcp_server.AddTool(
            "self.mindy.start_breathing_exercise",
            "Show Mindy's guided breathing circle on the screen. Use it when you guide the user "
            "through a calming breathing exercise. The circle grows for a 4 s gentle in-breath, "
            "rests 1.5 s and shrinks for a 5.5 s slow out-breath, for the given number of rounds "
            "(about 11 s each). After calling, briefly invite the user to follow the circle and "
            "breathe comfortably; they can stop at any time. Never ask them to hold their breath.",
            PropertyList(
                {Property("rounds", kPropertyTypeInteger, MindBuddyDisplay::kBreathDefaultRounds, 1,
                          MindBuddyDisplay::kBreathMaxRounds)}),
            [this](const PropertyList& properties) -> ToolResult {
                const int rounds = properties["rounds"].value<int>();
                mindy_display_->StartBreathing(rounds);
                return std::string("{\"success\": true, \"rounds\": ") + std::to_string(rounds) +
                       "}";
            });
        mcp_server.AddTool(
            "self.mindy.stop_breathing_exercise",
            "Stop and hide Mindy's breathing circle, e.g. when the user wants to stop the "
            "breathing exercise or talk about something else.",
            PropertyList(), [this](const PropertyList&) -> ToolResult {
                mindy_display_->StopBreathing();
                return true;
            });
        mcp_server.AddTool(
            "self.mindy.show_mood_check_in",
            "Show the mood check-in screen with six choices (Happy, Sad, Stressed, Calm, Tired, "
            "Anxious) while you ask the user how they are feeling today. The user answers by "
            "voice; respond to their answer normally.",
            PropertyList(), [this](const PropertyList&) -> ToolResult {
                mindy_display_->StartMoodCheckIn();
                return true;
            });
    }

public:
    MindBuddyBoard() {
        InitializeSpi();
        InitializeDisplay();
        InitializeTools();

        ESP_LOGI(TAG, "MindBuddy board initialized");
    }

    virtual AudioCodec* GetAudioCodec() override {
        // The custom MultiNet ("Hey Mindy") diagnostic build uses a codec that
        // reads and converts identically and also logs pre-conversion levels.
        // The speaker test image adds a one-shot tone and I2S write counters.
#if MINDBUDDY_SPEAKER_TEST
        static MindBuddySpeakerTestCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE, AUDIO_I2S_SPK_GPIO_BCLK,
            AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT, AUDIO_I2S_MIC_GPIO_SCK,
            AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
#elif defined(CONFIG_USE_CUSTOM_WAKE_WORD)
        static MindBuddyMicCodec audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                                             AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK,
                                             AUDIO_I2S_SPK_GPIO_DOUT, AUDIO_I2S_MIC_GPIO_SCK,
                                             AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
#else
        // Normal firmware: verified MAX98357A output (same sample in both slots).
        static MindBuddySpeakerCodec audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                                                 AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK,
                                                 AUDIO_I2S_SPK_GPIO_DOUT, AUDIO_I2S_MIC_GPIO_SCK,
                                                 AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
#endif

        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual Backlight* GetBacklight() override { return nullptr; }
};

DECLARE_BOARD(MindBuddyBoard);