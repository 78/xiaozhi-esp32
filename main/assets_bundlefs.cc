#include "assets.h"
#include "display.h"

#if HAVE_LVGL && !defined(ASSETS_DISABLE_BUNDLEFS)

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <cbin_font.h>

#include <array>
#include <cstring>
#include <new>

#include "application.h"
#include "board.h"
#include "display.h"
#include "lvgl_theme.h"
#include "platform/memory/bundlefs_heap.h"
#include "platform/storage/partition_block_storage.hpp"
#include "runtime/bundle/bundle.h"
#include "runtime/bundlefs/bundlefs.hpp"
#include "runtime/bundlefs/bundlefs_format.h"
#include "settings.h"

#define TAG "AssetsBundleFS"

namespace {

constexpr uint32_t kAssetsEntryCapacity = 16U;
constexpr char kBundleFsMagic[8] = {'M', 'P', 'B', 'U', 'N', 'D', 'L', 'E'};

bool EndsWith(const char* str, const char* suffix) {
    if (str == nullptr || suffix == nullptr) {
        return false;
    }
    const size_t str_len = std::strlen(str);
    const size_t suffix_len = std::strlen(suffix);
    return str_len >= suffix_len &&
           std::memcmp(str + str_len - suffix_len, suffix, suffix_len) == 0;
}

void ApplySkinTheme(LvglTheme* theme, const cJSON* skin_cfg, const bundle_t* bundle,
                    const char* bg_entry_name) {
    if (theme == nullptr) {
        return;
    }
    if (cJSON_IsObject(skin_cfg)) {
        const cJSON* text_color = cJSON_GetObjectItemCaseSensitive(skin_cfg, "text_color");
        if (cJSON_IsString(text_color)) {
            theme->set_text_color(LvglTheme::ParseColor(text_color->valuestring));
        }
        const cJSON* bg_color = cJSON_GetObjectItemCaseSensitive(skin_cfg, "background_color");
        if (cJSON_IsString(bg_color)) {
            lv_color_t color = LvglTheme::ParseColor(bg_color->valuestring);
            theme->set_background_color(color);
            theme->set_chat_background_color(color);
        }
    }
    bundle_entry_t bg_entry{};
    if (bundle_find_entry(bundle, bg_entry_name, &bg_entry) && bg_entry.size > 0U) {
        auto bg_image = std::make_shared<LvglCBinImage>(const_cast<uint8_t*>(bg_entry.data));
        theme->set_background_image(bg_image);
    }
}

}  // namespace

struct Assets::BundleFsStrategy::Storage {
    micropixel::platform::storage::PartitionBlockStorage device;
    micropixel::runtime::BundleFs fs;
    std::array<bundlefs_mapping_t, static_cast<size_t>(Slot::kCount)> mappings{};

    explicit Storage(const esp_partition_t* partition)
        : device(partition), fs(device, 0U, kAssetsEntryCapacity) {}
};

Assets::BundleFsStrategy::~BundleFsStrategy() { ReleaseStorage(); }

bool Assets::BundleFsStrategy::HasBundleFsPartition(const esp_partition_t* partition) {
    if (partition == nullptr || partition->size < MICROPIXEL_BUNDLEFS_METADATA_SIZE) {
        return false;
    }
    // Peek the 4 standard 16 KiB catalog bank headers before mounting so a completely
    // erased (0xFF) factory partition is never auto-formatted unexpectedly on boot.
    uint8_t magic[sizeof(kBundleFsMagic)]{};
    for (uint32_t bank = 0U; bank < MICROPIXEL_BUNDLEFS_BANK_COUNT; ++bank) {
        const size_t offset = static_cast<size_t>(bank) * MICROPIXEL_BUNDLEFS_BANK_SIZE;
        if (offset + sizeof(magic) > partition->size) {
            break;
        }
        if (esp_partition_read(partition, offset, magic, sizeof(magic)) == ESP_OK &&
            std::memcmp(magic, kBundleFsMagic, sizeof(kBundleFsMagic)) == 0) {
            return true;
        }
    }
    return false;
}

void Assets::BundleFsStrategy::ReleaseStorage() {
    if (storage_ == nullptr) {
        return;
    }
    for (auto& mapping : storage_->mappings) {
        if (mapping.data != nullptr) {
            storage_->fs.Unmap(mapping);
            mapping = {};
        }
    }
    storage_->~Storage();
    heap_caps_free(storage_);
    storage_ = nullptr;
}

bool Assets::BundleFsStrategy::InitializePartition(Assets* assets) {
    ReleaseStorage();
    assets->partition_valid_ = false;

    if (assets->partition_ == nullptr && !Assets::FindPartition(assets)) {
        return false;
    }

    void* memory = heap_caps_malloc(sizeof(Storage), MICROPIXEL_BUNDLEFS_BUFFER_CAPS);
    if (memory == nullptr) {
        ESP_LOGE(TAG, "Failed to allocate BundleFS storage (%zu bytes)", sizeof(Storage));
        return false;
    }
    storage_ = new (memory) Storage(assets->partition_);

    const bundlefs_error_t err = storage_->fs.Mount();
    if (err != BUNDLEFS_OK) {
        ESP_LOGW(TAG, "BundleFS Mount() failed: %d", static_cast<int>(err));
        ReleaseStorage();
        return false;
    }

    bundlefs_store_info_t info{};
    if (storage_->fs.GetStoreInfo(info) == BUNDLEFS_OK) {
        ESP_LOGI(TAG, "Mounted BundleFS assets: files=%lu blocks=%lu/%lu block=%lu KiB",
                 static_cast<unsigned long>(info.file_count),
                 static_cast<unsigned long>(info.used_blocks),
                 static_cast<unsigned long>(info.total_blocks),
                 static_cast<unsigned long>(info.data_block_size / 1024U));
    }
    assets->partition_valid_ = true;
    return true;
}

void Assets::BundleFsStrategy::UnApplyPartition(Assets* assets) {
    ReleaseStorage();
    if (assets != nullptr) {
        assets->partition_valid_ = false;
    }
}

bool Assets::BundleFsStrategy::MapSlot(Slot slot, const char* name) {
    if (storage_ == nullptr) {
        return false;
    }
    auto& mapping = storage_->mappings[static_cast<size_t>(slot)];
    if (mapping.data != nullptr) {
        return true;
    }

    bundlefs_file_t file{};
    const bundlefs_error_t open_err = storage_->fs.Open(name, file);
    if (open_err == BUNDLEFS_ERR_NOT_FOUND) {
        return false;
    }
    if (open_err != BUNDLEFS_OK) {
        ESP_LOGE(TAG, "Failed to open bundle '%s': %d", name, static_cast<int>(open_err));
        return false;
    }

    bundlefs_file_info_t info{};
    if (storage_->fs.GetFileInfo(file, info) != BUNDLEFS_OK || info.size == 0U) {
        ESP_LOGE(TAG, "Failed to stat bundle '%s'", name);
        return false;
    }

    const bundlefs_error_t map_err = storage_->fs.Map(file, 0U, info.size, mapping);
    if (map_err != BUNDLEFS_OK) {
        ESP_LOGE(TAG, "Failed to map bundle '%s' (%lu bytes): %d", name,
                 static_cast<unsigned long>(info.size), static_cast<int>(map_err));
        mapping = {};
        return false;
    }

    if (!bundle_has_magic(mapping.data, mapping.size)) {
        ESP_LOGE(TAG, "Bundle '%s' does not have valid generic Bundle magic", name);
        storage_->fs.Unmap(mapping);
        mapping = {};
        return false;
    }
    return true;
}

bool Assets::BundleFsStrategy::GetBundleData(Assets* assets, const std::string& name,
                                             const void*& ptr, size_t& size) {
    (void)assets;
    Slot slot = Slot::kCount;
    if (name == "wake") {
        slot = Slot::kWake;
    } else if (name == "font") {
        slot = Slot::kFont;
    } else if (name == "emoji") {
        slot = Slot::kEmoji;
    } else if (name == "skin") {
        slot = Slot::kSkin;
    } else {
        return false;
    }

    if (!MapSlot(slot, name.c_str())) {
        return false;
    }
    const auto& mapping = storage_->mappings[static_cast<size_t>(slot)];
    ptr = mapping.data;
    size = mapping.size;
    return true;
}

bool Assets::BundleFsStrategy::GetAssetData(Assets* assets, const std::string& name, void*& ptr,
                                            size_t& size) {
    (void)assets;
    // Allow boards that fetch individual animation/image files by name (e.g. esp-hi `.eaf`)
    // to read entries directly from the mapped `emoji` Bundle with zero resident index RAM.
    if (!MapSlot(Slot::kEmoji, "emoji")) {
        return false;
    }
    const auto& mapping = storage_->mappings[static_cast<size_t>(Slot::kEmoji)];
    bundle_t bundle{};
    if (!bundle_open(mapping.data, mapping.size, &bundle)) {
        return false;
    }
    bundle_entry_t entry{};
    const bool found = bundle_find_entry(&bundle, name.c_str(), &entry);
    bundle_close(&bundle);
    if (!found) {
        return false;
    }
    ptr = const_cast<uint8_t*>(entry.data);
    size = entry.size;
    return true;
}

bool Assets::BundleFsStrategy::Apply(Assets* assets, bool refresh_display_theme) {
    if (storage_ == nullptr) {
        return false;
    }

    // 1. Wake Bundle: map now; if ESP-SR, load srmodels.bin into AudioService.
    //    If XiaozhiWake, leave mapped for XiaozhiWake::ParseAssetsConfig().
    if (MapSlot(Slot::kWake, "wake")) {
        const auto& m = storage_->mappings[static_cast<size_t>(Slot::kWake)];
        bundle_t bundle{};
        if (bundle_open(m.data, m.size, &bundle)) {
            const cJSON* meta = bundle_meta(&bundle);
            const cJSON* engine =
                meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "engine") : nullptr;
            if (cJSON_IsString(engine) && std::strcmp(engine->valuestring, "esp_sr") == 0) {
                bundle_entry_t srm{};
                if (bundle_find_entry(&bundle, "srmodels.bin", &srm) && srm.size > 0U) {
                    if (assets->models_list_ != nullptr) {
                        esp_srmodel_deinit(assets->models_list_);
                        assets->models_list_ = nullptr;
                    }
                    assets->models_list_ = srmodel_load(const_cast<uint8_t*>(srm.data));
                    if (assets->models_list_ != nullptr) {
                        Application::GetInstance().GetAudioService().SetModelsList(
                            assets->models_list_);
                    } else {
                        ESP_LOGE(TAG, "Failed to load srmodels.bin from wake bundle");
                    }
                }
            }
            bundle_close(&bundle);
        } else {
            ESP_LOGE(TAG, "Invalid wake bundle header");
            storage_->fs.Unmap(storage_->mappings[static_cast<size_t>(Slot::kWake)]);
            storage_->mappings[static_cast<size_t>(Slot::kWake)] = {};
        }
    }

    // Skip mapping UI bundles when LVGL display is unavailable (saves MMU pages on headless C3).
    auto display = Board::GetInstance().GetDisplay();
    if (display == nullptr || !display->SupportsGuiOperations() || !lv_is_initialized()) {
        assets->DisableTextFontGlyphPush();
        ESP_LOGI(TAG, "Skipping UI bundles: LVGL display is unavailable");
        return true;
    }

    auto& theme_manager = LvglThemeManager::GetInstance();
    auto light_theme = theme_manager.GetTheme("light");
    auto dark_theme = theme_manager.GetTheme("dark");

    // 2. Font Bundle
    if (MapSlot(Slot::kFont, "font")) {
        const auto& m = storage_->mappings[static_cast<size_t>(Slot::kFont)];
        bundle_t bundle{};
        if (bundle_open(m.data, m.size, &bundle)) {
            bundle_entry_t font_entry{};
            if (bundle_find_entry(&bundle, "font.cbin", &font_entry) && font_entry.size > 0U) {
                auto text_font =
                    std::make_shared<LvglCBinFont>(const_cast<uint8_t*>(font_entry.data));
                if (text_font->font() == nullptr || !display->SetTextFont(text_font)) {
                    ESP_LOGW(TAG, "Ignoring invalid font.cbin in font bundle");
                } else {
                    assets->DisableTextFontGlyphPush();
                    const cJSON* meta = bundle_meta(&bundle);
                    const cJSON* charset = meta != nullptr
                                               ? cJSON_GetObjectItemCaseSensitive(meta, "charset")
                                               : nullptr;
                    const cJSON* font_size =
                        meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "size") : nullptr;
                    const cJSON* font_bpp =
                        meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "bpp") : nullptr;
                    const cJSON* font_bundle =
                        meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "bundle")
                                        : nullptr;
                    bool supports_glyph_push =
                        cJSON_IsString(charset) &&
                        (std::strcmp(charset->valuestring, "basic") == 0 ||
                         std::strcmp(charset->valuestring, "common") == 0) &&
                        cJSON_IsNumber(font_size) && font_size->valueint > 0 &&
                        font_size->valuedouble == font_size->valueint && cJSON_IsNumber(font_bpp) &&
                        font_bpp->valuedouble == font_bpp->valueint &&
                        (font_bpp->valueint == 1 || font_bpp->valueint == 4) &&
                        font_bpp->valueint == text_font->bpp() && cJSON_IsString(font_bundle) &&
                        font_bundle->valuestring[0] != '\0' &&
                        std::strlen(font_bundle->valuestring) <= 64;
                    if (supports_glyph_push) {
                        assets->text_font_capability_ = {
                            .glyph_push = true,
                            .bundle = font_bundle->valuestring,
                            .charset = charset->valuestring,
                            .size = font_size->valueint,
                            .bpp = font_bpp->valueint,
                        };
                    } else {
                        ESP_LOGW(TAG, "Loaded font bundle without compatible glyph push metadata");
                    }
                }
            }
            bundle_close(&bundle);
        } else {
            ESP_LOGE(TAG, "Invalid font bundle header");
            storage_->fs.Unmap(storage_->mappings[static_cast<size_t>(Slot::kFont)]);
            storage_->mappings[static_cast<size_t>(Slot::kFont)] = {};
        }
    }

    // 3. Emoji Bundle
    if (MapSlot(Slot::kEmoji, "emoji")) {
        const auto& m = storage_->mappings[static_cast<size_t>(Slot::kEmoji)];
        bundle_t bundle{};
        if (bundle_open(m.data, m.size, &bundle)) {
            struct EmojiBuilder {
                std::shared_ptr<EmojiCollection> collection;
                size_t added = 0;
            };
            EmojiBuilder builder{std::make_shared<EmojiCollection>(), 0};
            bundle_foreach_entry(
                &bundle,
                [](const bundle_entry_t* entry, void* ctx) -> bool {
                    // Skip .eaf animation assets (fetched on-demand via GetAssetData by esp-hi).
                    if (entry->size == 0U || EndsWith(entry->name, ".eaf")) {
                        return true;
                    }
                    auto* b = static_cast<EmojiBuilder*>(ctx);
                    b->collection->AddEmoji(
                        entry->name,
                        new LvglRawImage(const_cast<uint8_t*>(entry->data), entry->size));
                    b->added++;
                    return true;
                },
                &builder);
            bundle_close(&bundle);

            if (builder.added > 0U) {
                if (light_theme != nullptr) {
                    light_theme->set_emoji_collection(builder.collection);
                }
                if (dark_theme != nullptr) {
                    dark_theme->set_emoji_collection(builder.collection);
                }
                display->SetEmojiCollection(builder.collection);
            }
        } else {
            ESP_LOGE(TAG, "Invalid emoji bundle header");
            storage_->fs.Unmap(storage_->mappings[static_cast<size_t>(Slot::kEmoji)]);
            storage_->mappings[static_cast<size_t>(Slot::kEmoji)] = {};
        }
    }

    // 4. Skin Bundle
    if (MapSlot(Slot::kSkin, "skin")) {
        const auto& m = storage_->mappings[static_cast<size_t>(Slot::kSkin)];
        bundle_t bundle{};
        if (bundle_open(m.data, m.size, &bundle)) {
            const cJSON* meta = bundle_meta(&bundle);
            const cJSON* light_skin =
                meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "light") : nullptr;
            const cJSON* dark_skin =
                meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "dark") : nullptr;
            ApplySkinTheme(light_theme, light_skin, &bundle, "light_bg.cbin");
            ApplySkinTheme(dark_theme, dark_skin, &bundle, "dark_bg.cbin");
            bundle_close(&bundle);
        } else {
            ESP_LOGE(TAG, "Invalid skin bundle header");
            storage_->fs.Unmap(storage_->mappings[static_cast<size_t>(Slot::kSkin)]);
            storage_->mappings[static_cast<size_t>(Slot::kSkin)] = {};
        }
    }

    // 5. Refresh active display theme and apply NVS display preferences
    if (refresh_display_theme) {
        ESP_LOGI(TAG, "Refreshing display theme...");
        auto current_theme = display->GetTheme();
        if (current_theme != nullptr) {
            display->SetTheme(current_theme);
        }
        Settings display_settings("display", false);
        const bool hide = display_settings.GetBool("hide_subtitle", false);
        display->SetHideSubtitle(hide);
        if (hide) {
            ESP_LOGI(TAG, "Set hide_subtitle to true (from NVS)");
        }
    }

    return true;
}

#endif  // HAVE_LVGL && !defined(ASSETS_DISABLE_BUNDLEFS)
