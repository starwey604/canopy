#include "canopy/ui/app_settings.h"
#include <glibmm/fileutils.h>
#include <glibmm/keyfile.h>
#include <glibmm/miscutils.h>
#include <charconv>
#include <cstdlib>
#include <format>

namespace canopy::ui {
namespace {
constexpr auto k_general = "general", k_connection = "connection", k_window = "window",
               k_favorites = "favorites", k_recent = "recent";
std::filesystem::path default_path() {
    if (auto* dir = std::getenv("CANOPY_CONFIG_DIR"); dir && *dir)
        return std::filesystem::path(dir) / "settings.ini";
    return std::filesystem::path(Glib::get_user_config_dir()) / "canopy" / "settings.ini";
}
std::optional<uint32_t> hex(std::string_view s) {
    uint32_t value{};
    auto [ptr, err] = std::from_chars(s.data(), s.data() + s.size(), value, 16);
    if (s.empty() || err != std::errc{} || ptr != s.data() + s.size())
        return {};
    return value;
}
const char* theme_name(ThemePreference t) {
    return t == ThemePreference::Light ? "light" : t == ThemePreference::Dark ? "dark" : "system";
}
} // namespace

std::string encode_frame(const CanFrame& f) {
    auto out = f.extended ? std::format("{:08X}", f.id) : std::format("{:03X}", f.id);
    if (f.rtr && !f.fd)
        return out + "#R";
    out += f.fd ? std::format("##{:X}", f.brs ? 1 : 0) : "#";
    for (unsigned i = 0; i < f.dlc && i < f.data.size(); ++i)
        out += std::format("{:02X}", f.data[i]);
    return out;
}
std::optional<CanFrame> decode_frame(std::string_view s) {
    auto hash = s.find('#');
    if (hash == std::string_view::npos || hash == 0)
        return {};
    CanFrame f;
    auto id = hex(s.substr(0, hash));
    if (!id)
        return {};
    f.id = *id;
    f.extended = hash > 3 || f.id > 0x7ff;
    auto rest = s.substr(hash + 1);
    if (rest == "R") {
        f.rtr = true;
        return f;
    }
    if (rest.starts_with('#')) {
        auto flags = rest.size() > 1 ? hex(rest.substr(1, 1)) : std::nullopt;
        if (!flags)
            return {};
        f.fd = true;
        f.brs = *flags & 1;
        rest.remove_prefix(2);
    }
    if (rest.size() % 2 || rest.size() / 2 > (f.fd ? 64u : 8u))
        return {};
    for (size_t i = 0; i < rest.size(); i += 2) {
        auto b = hex(rest.substr(i, 2));
        if (!b)
            return {};
        f.data[f.dlc++] = uint8_t(*b);
    }
    return f;
}
bool same_tx_frame(const CanFrame& a, const CanFrame& b) {
    return a.id == b.id && a.extended == b.extended && a.fd == b.fd && a.brs == b.brs && a.rtr == b.rtr &&
           a.dlc == b.dlc && std::equal(a.data.begin(), a.data.begin() + a.dlc, b.data.begin());
}

AppSettings::AppSettings() : AppSettings(default_path()) {}
AppSettings::AppSettings(std::filesystem::path file) : path_(std::move(file)) { load(); }

void AppSettings::load() {
    auto kf = Glib::KeyFile::create();
    try {
        if (!kf->load_from_file(path_.string()))
            return;
    } catch (const Glib::Error&) {
        return; // Missing or unreadable: keep defaults.
    }
    auto str = [&](const char* group, const char* key) -> std::optional<std::string> {
        try {
            if (kf->has_group(group) && kf->has_key(group, key))
                return kf->get_string(group, key).raw();
        } catch (const Glib::Error&) {
        }
        return {};
    };
    auto num = [&](const char* group, const char* key, double fallback) {
        auto value = str(group, key);
        if (!value)
            return fallback;
        char* end{};
        double parsed = std::strtod(value->c_str(), &end);
        return end && *end == 0 ? parsed : fallback;
    };
    if (auto t = str(k_general, "theme"))
        theme_ = *t == "light" ? ThemePreference::Light : *t == "dark" ? ThemePreference::Dark : ThemePreference::System;
    if (auto l = str(k_general, "language"))
        language_ = *l;
    if (auto id = str(k_connection, "adapter"); id && !id->empty()) {
        ConnectionPreset p{*id, {}};
        auto& c = p.config;
        c.nominal_bitrate = uint32_t(num(k_connection, "nominal_bitrate", c.nominal_bitrate));
        c.data_bitrate = uint32_t(num(k_connection, "data_bitrate", c.data_bitrate));
        c.fd = num(k_connection, "fd", 1) != 0;
        c.listen_only = num(k_connection, "listen_only", 0) != 0;
        c.loopback = num(k_connection, "loopback", 0) != 0;
        c.nominal_sample_point = num(k_connection, "nominal_sample_point", 0);
        c.data_sample_point = num(k_connection, "data_sample_point", 0);
        last_ = p;
    }
    width_ = int(num(k_window, "width", 0));
    height_ = int(num(k_window, "height", 0));
    maximized_ = num(k_window, "maximized", 0) != 0;
    for (int i = 0, n = int(num(k_favorites, "count", 0)); i < n && i < 64; ++i) {
        auto name = str(k_favorites, std::format("name{}", i).c_str());
        auto frame = str(k_favorites, std::format("frame{}", i).c_str());
        if (auto f = frame ? decode_frame(*frame) : std::nullopt)
            favorites_.push_back({name.value_or(*frame), *f});
    }
    for (size_t i = 0; i < max_recent; ++i)
        if (auto frame = str(k_recent, std::format("frame{}", i).c_str()))
            if (auto f = decode_frame(*frame))
                recent_.push_back(*f);
}
void AppSettings::save() const {
    auto kf = Glib::KeyFile::create();
    kf->set_string(k_general, "theme", theme_name(theme_));
    kf->set_string(k_general, "language", language_);
    if (last_) {
        auto& c = last_->config;
        kf->set_string(k_connection, "adapter", last_->adapter_id);
        kf->set_string(k_connection, "nominal_bitrate", std::to_string(c.nominal_bitrate));
        kf->set_string(k_connection, "data_bitrate", std::to_string(c.data_bitrate));
        kf->set_string(k_connection, "fd", c.fd ? "1" : "0");
        kf->set_string(k_connection, "listen_only", c.listen_only ? "1" : "0");
        kf->set_string(k_connection, "loopback", c.loopback ? "1" : "0");
        kf->set_string(k_connection, "nominal_sample_point", std::format("{}", c.nominal_sample_point));
        kf->set_string(k_connection, "data_sample_point", std::format("{}", c.data_sample_point));
    }
    if (width_ > 0 && height_ > 0) {
        kf->set_string(k_window, "width", std::to_string(width_));
        kf->set_string(k_window, "height", std::to_string(height_));
        kf->set_string(k_window, "maximized", maximized_ ? "1" : "0");
    }
    kf->set_string(k_favorites, "count", std::to_string(favorites_.size()));
    for (size_t i = 0; i < favorites_.size(); ++i) {
        kf->set_string(k_favorites, std::format("name{}", i), favorites_[i].name);
        kf->set_string(k_favorites, std::format("frame{}", i), encode_frame(favorites_[i].frame));
    }
    for (size_t i = 0; i < recent_.size(); ++i)
        kf->set_string(k_recent, std::format("frame{}", i), encode_frame(recent_[i]));
    try {
        std::error_code error;
        std::filesystem::create_directories(path_.parent_path(), error);
        kf->save_to_file(path_.string());
    } catch (const Glib::Error&) {
        // Preferences are best effort; a read-only profile must not break the workbench.
    }
}
void AppSettings::set_theme(ThemePreference t) {
    theme_ = t;
    save();
}
void AppSettings::set_language(std::string l) {
    language_ = std::move(l);
    save();
}
void AppSettings::set_last_connection(ConnectionPreset p) {
    last_ = std::move(p);
    save();
}
void AppSettings::set_window_state(int width, int height, bool maximized) {
    width_ = width;
    height_ = height;
    maximized_ = maximized;
    save();
}
void AppSettings::add_favorite(SavedFrame f) {
    std::erase_if(favorites_, [&](auto& s) { return same_tx_frame(s.frame, f.frame); });
    favorites_.push_back(std::move(f));
    save();
}
void AppSettings::remove_favorite(size_t index) {
    if (index < favorites_.size())
        favorites_.erase(favorites_.begin() + index);
    save();
}
void AppSettings::push_recent(const CanFrame& f) {
    CanFrame clean{.id = f.id, .extended = f.extended, .fd = f.fd, .brs = f.brs, .rtr = f.rtr, .dlc = f.dlc,
                   .data = f.data};
    std::erase_if(recent_, [&](auto& r) { return same_tx_frame(r, clean); });
    recent_.push_front(clean);
    while (recent_.size() > max_recent)
        recent_.pop_back();
    save();
}
} // namespace canopy::ui
