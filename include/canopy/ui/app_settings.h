#pragma once
#include "canopy/can_types.h"
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace canopy::ui {
enum class ThemePreference { System, Light, Dark };

struct SavedFrame {
    std::string name;
    CanFrame frame;
};
struct ConnectionPreset {
    std::string adapter_id;
    CanBitrateConfig config;
};

// User preferences in an INI file under the user config directory. Set
// CANOPY_CONFIG_DIR to isolate tests or portable installs. Every mutator saves
// immediately; the file is small and writes are user-driven.
class AppSettings {
public:
    static constexpr size_t max_recent = 10;
    AppSettings();
    explicit AppSettings(std::filesystem::path file);
    const std::filesystem::path& path() const noexcept { return path_; }

    ThemePreference theme() const noexcept { return theme_; }
    void set_theme(ThemePreference);
    const std::string& language() const noexcept { return language_; }
    void set_language(std::string);

    const std::optional<ConnectionPreset>& last_connection() const noexcept { return last_; }
    void set_last_connection(ConnectionPreset);

    int window_width() const noexcept { return width_; }
    int window_height() const noexcept { return height_; }
    bool window_maximized() const noexcept { return maximized_; }
    void set_window_state(int width, int height, bool maximized);

    const std::vector<SavedFrame>& favorites() const noexcept { return favorites_; }
    void add_favorite(SavedFrame);
    void remove_favorite(size_t index);
    const std::deque<CanFrame>& recent() const noexcept { return recent_; }
    void push_recent(const CanFrame&);

    void save() const;

private:
    void load();
    std::filesystem::path path_;
    ThemePreference theme_{ThemePreference::System};
    std::string language_{"zh_CN"};
    std::optional<ConnectionPreset> last_;
    int width_{}, height_{};
    bool maximized_{};
    std::vector<SavedFrame> favorites_;
    std::deque<CanFrame> recent_;
};

// "123#R", "1ABCDEF0#0102" (extended), "123##1AABB" (FD, flags nibble: 1 = BRS) — candump syntax.
std::string encode_frame(const CanFrame&);
std::optional<CanFrame> decode_frame(std::string_view);
bool same_tx_frame(const CanFrame&, const CanFrame&);
} // namespace canopy::ui
