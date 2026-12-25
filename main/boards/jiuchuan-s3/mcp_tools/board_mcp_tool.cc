#include "board_mcp_tool.h"

#include <esp_log.h>

#include <memory>
#include <string>

#include "backlight.h"
#include "settings.h"

static const char* TAG = "BoardMcpTool";

BoardMcpTool::BoardMcpTool(SdCard& sd_card, SdAudioPlayer& sd_audio, esp_lcd_panel_handle_t& panel,
                           Backlight* backlight)
    : sd_card_(sd_card)
    , sd_audio_(sd_audio)
    , panel_(panel)
    , backlight_(backlight)
{
}

BoardMcpTool::~BoardMcpTool() = default;

/// @brief 初始化，注册 MCP 工具
void BoardMcpTool::Initialize()
{
    RegisterSdCardListTool();
    RegisterSdCardPlayTool();
    RegisterSdCardControlTool();
    RegisterScreenControlTool();
    RegisterPoemRandomTool();
    RegisterPoemSearchTool();

    ESP_LOGI(TAG, "Board MCP tools registered");

    // 回读 Settings 中上次的屏状态并恢复一次（Initialize 在 panel 创建后调用，可直接使用）
    Settings settings("display", false);
    const bool screen_on = settings.GetBool(kScreenStateKey, true);
    esp_err_t ret = ApplyScreenState(screen_on);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Restore screen state failed: %s", esp_err_to_name(ret));
    }
    if (screen_on) {
        backlight_->RestoreBrightness();
    } else {
        backlight_->SetBrightness(0);
    }
}

void BoardMcpTool::RegisterSdCardListTool()
{
    auto& mcp_server = McpServer::GetInstance();

    // 1. 路径参数，限制路径深度，避免内存黑洞
    Property path_prop("path", kPropertyTypeString, std::string("/"));
    path_prop.SetMaxLength(2048);
    // 2. 索引参数
    Property index_prop("index", kPropertyTypeInteger, 0, 0, 65535);

    PropertyList props;
    props.AddProperty(path_prop);
    props.AddProperty(index_prop);

    mcp_server.AddTool(
        "self.sdcard.list",
        R"(Look inside the device's TF card.
                Reply JSON fields / status:
                - `status`: "成功" (success), or one of "未挂载" (TF card is not mounted),
                  "路径不存在" (path does not exist on the card), "内存不足" (out of memory).
                  All other fields below are present only when `status` is "成功".
                - `path`: the requested directory, echoed as given ("/" is the root).
                - `entries`: array of full paths relative to /sdcard (folders end with '/',
                  ready to pass to self.sdcard.play); firmware index files are hidden.
                - `count`: number of entries kept in `entries`.
                - `more`: true if the listing hit the 4KB limit and was truncated; when true,
                  call again with `index` = the returned `next`.
                - `next`: present only when `more` is true, the `index` for the next page.
                - `categories` and `say`: present only for the root directory (path="/").
                  `categories` is a list of {name, path, songs}; `say` is a ready-to-read
                  Chinese line ("卡里还没有音乐文件。" if no music, otherwise
                  "卡里有<category list>，你想听哪一类？").
                ANSWER "有哪些音乐" WITH path="/": read `say` out, stop, and let the user
                choose; when they name one of these categories, call self.sdcard.play with
                category=<name>.
                End the turn after answering: never say goodbye, never say you are leaving or
                resting, never ask whether the user needs anything else.)",
        props,
        [this](const PropertyList& properties) -> ToolResult {
            return HandleSdCardList(properties);
        }
    );
}

void BoardMcpTool::RegisterSdCardPlayTool()
{
    auto& mcp_server = McpServer::GetInstance();

    Property play_path_prop("path", kPropertyTypeString, std::string(""));
    play_path_prop.SetMaxLength(160);
    Property play_category_prop("category", kPropertyTypeString, std::string(""));
    play_category_prop.SetMaxLength(64);
    Property play_count_prop("count", kPropertyTypeInteger, 0, 0, 200);
    Property play_shuffle_prop("shuffle", kPropertyTypeBoolean, true);
    Property play_loop_prop("loop", kPropertyTypeBoolean, false);
    Property play_append_prop("append", kPropertyTypeBoolean, false);
    // 保留但已不再使用：老会话里模型可能仍带 source，收下忽略即可
    Property play_source_prop("source", kPropertyTypeString, std::string("local"));
    play_source_prop.SetMaxLength(8);
    PropertyList play_props;
    play_props.AddProperty(play_path_prop);
    play_props.AddProperty(play_category_prop);
    play_props.AddProperty(play_count_prop);
    play_props.AddProperty(play_shuffle_prop);
    play_props.AddProperty(play_loop_prop);
    play_props.AddProperty(play_append_prop);
    play_props.AddProperty(play_source_prop);
    mcp_server.AddTool(
        "self.sdcard.play",
        R"(Play audio stored on the device's TF card (mp3/wav/flac/aac/m4a/ogg).
                This is the ONLY music player — there is no server-side music service, so
                never fall back to one. Playback runs in the background and pauses
                automatically while you speak.
                CHOOSE `path` OR `category` — NEVER GUESS A CATEGORY FROM A SONG NAME:
                - `path`: use when the user names a specific song or songs ("放一首安眠曲",
                "播放小星星", "来首晴天", "放晴天和稻香"). Put the song name directly in `path`
                and set `count=1` for a single song. A bare name is matched against file names
                across the WHOLE card, so you do NOT need the exact path or spelling. Several
                items can be separated by commas.
                - `category`: use ONLY when the user explicitly says a category name (e.g.
                "放儿歌", "放纯音乐", "放点儿歌"), or picks one from the `categories` returned
                by self.sdcard.list. The whole category is shuffled and played through to the
                end. NEVER turn a song title into a category — "放一首安眠曲" is a song request
                (path="安眠曲", count=1), NOT category="纯音乐".
                - `count`: 1 = play only one song; 0 (default) = play the whole category or
                folder. `shuffle` (default true), `loop` (default false), `append` (default
                false = replace the current queue).
                NO ARGUMENTS AT ALL: the user only said something vague ("放点音乐",
                "随便放首歌", "来点好听的"). The firmware then picks a random category and
                plays it through — call it like this instead of asking which category they
                want.
                Asking what exists? Call self.sdcard.list with path="/" and read its `say`.
                AFTER CALLING: answer with the `say` value (one short sentence), then end the
                turn. Never say goodbye, never say you are leaving or resting, never ask
                whether the user needs anything else.
                If the reply has "need_choice": true, several files matched the name: read
                the `candidates` to the user, ask which one, then call this again with that
                path.)",
        play_props, [this](const PropertyList& properties) -> ToolResult {
            return HandleSdCardPlay(properties);
        }
    );
}

void BoardMcpTool::RegisterSdCardControlTool()
{
    auto& mcp_server = McpServer::GetInstance();

    Property action_prop("action", kPropertyTypeString, std::string("pause"));
    action_prop.SetMaxLength(16);
    Property volume_prop("volume", kPropertyTypeInteger, 80, 0, 100);
    PropertyList control_props;
    control_props.AddProperty(action_prop);
    control_props.AddProperty(volume_prop);
    mcp_server.AddTool(
        "self.sdcard.player_ctl",
        R"(Control the TF card audio player. `action` is one of: "
                "pause (pause playback), resume (continue playback), stop (stop playback and "
                "clear the whole queue), volume (set software volume, uses `volume` 0-100).)",
        control_props,
        [this](const PropertyList& properties) -> ToolResult {
            return HandleSdCardControl(properties);
        }
    );
}

void BoardMcpTool::RegisterScreenControlTool()
{
    auto& mcp_server = McpServer::GetInstance();

    Property cmd("control", kPropertyTypeBoolean, true);
    PropertyList control_props;
    control_props.AddProperty(cmd);
    mcp_server.AddTool(
        "self.screen.control",
        R"(Control the screen. `control` is a boolean value, `true` to turn on the screen, `false` to turn off the screen.)",
        control_props,
        [this](const PropertyList& properties) -> ToolResult{
            return HandleScreenControl(properties);
        }
    );
}

void BoardMcpTool::RegisterPoemRandomTool()
{
    auto& mcp_server = McpServer::GetInstance();

    Property author("author", kPropertyTypeString, "");     // 作者，如 李白
    author.SetMaxLength(32);
    Property dynasty("dynasty", kPropertyTypeString, "");   // 朝代
    dynasty.SetMaxLength(16);
    Property type("type", kPropertyTypeString, "");         // 诗体/类别
    type.SetMaxLength(16);
    Property ch("char", kPropertyTypeString, "");           // 限定包含某个字
    ch.SetMaxLength(16);

    PropertyList poem_props;
    poem_props.AddProperty(author);
    poem_props.AddProperty(dynasty);
    poem_props.AddProperty(type);
    poem_props.AddProperty(ch);

    mcp_server.AddTool(
        "self.poem.random",
        R"(Get one random classical Chinese poem from the device. Call this when the user
            asks for a poem, a verse, or wants to hear some poetry (e.g. "来一首古诗",
            "念首诗", "来句诗"). All filters are optional - omit them for any poem; set only
            the ones the user mentioned.
            - author: poet's Chinese name, e.g. "李白"
            - dynasty: one of 先秦, 两汉, 魏晋, 南北朝, 隋, 唐, 五代, 宋, 元, 清, 其他
            - type: one of 唐诗, 五言绝句, 七言绝句, 五言律诗, 七言律诗, 五言古诗, 七言古诗,
              乐府诗, 宋词, 五代词, 元曲, 蒙学, 诗经, 论语, 楚辞, 四书五经, 其他
            - char: a single Chinese character the poem must contain, e.g. "春"
            Returns the poem with dynasty, author, title and full lines. If nothing matches,
            the result says so - retry with fewer filters. Read the poem aloud to the user,
            then end the turn. Never say goodbye or ask whether they need anything else.)",
        poem_props,
        [this](const PropertyList& properties, const McpRequestContext&, ToolDone done) {
            HandlePoemRandom(properties, std::move(done));
        }
    );
}

void BoardMcpTool::RegisterPoemSearchTool()
{
    auto& mcp_server = McpServer::GetInstance();

    Property query("query", kPropertyTypeString);  // 诗句关键词/短语
    query.SetMaxLength(64);
    PropertyList search_props;
    search_props.AddProperty(query);

    mcp_server.AddTool(
        "self.poem.search",
        R"(Search classical Chinese poems whose lines contain a keyword or phrase, e.g.
            "明月光" or "春风". Call this when the user wants a poem about specific words, or
            wants to look up / find a verse containing given text. Returns up to 3 candidate
            poems; pick the best match and read it aloud to the user, then end the turn.)",
        search_props,
        [this](const PropertyList& properties, const McpRequestContext&, ToolDone done) {
            HandlePoemSearch(properties, std::move(done));
        }
    );
}
