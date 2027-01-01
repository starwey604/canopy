#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/label.h>
#include <gtkmm/image.h>
#include <gtkmm/entry.h>
#include <gtkmm/spinbutton.h>
#include <algorithm>
#include <charconv>
#include <format>

namespace canopy::ui {
inline void style(Gtk::Widget& w, const char* name, bool on) {
    if (on != w.has_css_class(name)) {
        if (on)
            w.add_css_class(name);
        else
            w.remove_css_class(name);
    }
}
inline void text(Gtk::Label& l, const Glib::ustring& value) {
    if (l.get_text() != value)
        l.set_text(value);
}
inline Gtk::Box& box(int spacing = 8, Gtk::Orientation axis = Gtk::Orientation::HORIZONTAL) {
    return *Gtk::make_managed<Gtk::Box>(axis, spacing);
}
inline Gtk::Label& label(const Glib::ustring& value, const char* css = nullptr) {
    auto& l = *Gtk::make_managed<Gtk::Label>(value);
    l.set_xalign(0);
    if (css)
        l.add_css_class(css);
    return l;
}
inline Gtk::Image& icon(const char* name, int size = 17) {
    auto& i = *Gtk::make_managed<Gtk::Image>();
    i.set_from_icon_name(std::string("canopy-") + name + "-symbolic");
    i.set_pixel_size(size);
    return i;
}
inline void expand(Gtk::Label& l) {
    l.set_hexpand(true);
    l.set_xalign(0);
    l.set_ellipsize(Pango::EllipsizeMode::END);
}
inline void numeric(Gtk::SpinButton& spin, double min, double max, double step, int digits, double value) {
    spin.set_range(min, max);
    spin.set_increments(step, 10 * step);
    spin.set_digits(digits);
    spin.set_numeric(true);
    spin.set_value(value);
    spin.add_css_class("canopy-mono");
}
inline std::optional<uint32_t> parse_id(std::string_view str) {
    if (str.starts_with("0x") || str.starts_with("0X"))
        str.remove_prefix(2);
    uint32_t value{};
    auto end = str.data() + str.size();
    auto [ptr, err] = std::from_chars(str.data(), end, value, 16);
    if (err != std::errc{} || ptr != end)
        return {};
    return value;
}
inline std::string can_id(const CanFrame& f) {
    return std::format("0x{:0{}X}", f.id, f.extended ? 8 : 3);
}
inline std::string payload(const CanFrame& f) {
    std::string result;
    for (unsigned i = 0; i < f.dlc; ++i) {
        if (i)
            result += ' ';
        result += std::format("{:02X}", f.data[i]);
    }
    return result;
}
inline bool active_slots(const SessionSnapshot& s) {
    return s.diag.sched_active_mask || std::ranges::any_of(s.slots, &SlotState::active);
}
inline bool upgrading(const SessionSnapshot& s) {
    return s.ota_phase == OtaPhase::Uploading || s.ota_phase == OtaPhase::Rebooting;
}
inline bool can_send(const SessionSnapshot& s) {
    return s.connected && s.channel_started && !s.config.listen_only &&
           s.diag.can_state != uint8_t(CanBusState::BusOff) && !upgrading(s);
}
inline void pill(Gtk::Widget& w, const std::string& state) {
    for (auto name : {"ok", "warn", "err", "wisp", "idle"})
        style(w, ("canopy-pill-" + std::string(name)).c_str(), state == name);
}
// A small colored status dot (Label "●") whose color follows the same states as pill().
inline void dot(Gtk::Widget& w, const std::string& state) {
    for (auto name : {"ok", "warn", "err", "wisp", "idle"})
        style(w, ("canopy-dot-" + std::string(name)).c_str(), state == name);
}
inline void set_icon(Gtk::Button& b, const char* name) {
    auto full = std::string("canopy-") + name + "-symbolic";
    if (b.get_icon_name().raw() != full)
        b.set_icon_name(full);
}
template <class T = Gtk::Button>
inline T& icon_button(const char* icon_name, const char* tooltip, const char* widget_name = nullptr) {
    auto& b = *Gtk::make_managed<T>();
    set_icon(b, icon_name);
    b.set_tooltip_text(tooltip);
    b.add_css_class("canopy-icon-button");
    if (widget_name)
        b.set_name(widget_name);
    return b;
}
// Overall bus health for header/footer indicators: idle, ok, warn or err.
inline const char* health_state(const SessionSnapshot& s) {
    if (!s.connected)
        return "idle";
    if (s.diag.can_state == uint8_t(CanBusState::BusOff))
        return "err";
    return s.diag.can_state || s.diag.rx_overruns || s.host_rx_drops || s.diag.sched_tx_err ? "warn" : "ok";
}
inline const char* can_state_text(uint8_t state) {
    constexpr const char* states[] = {"正常", "错误告警", "错误被动", "Bus-Off", "已停止"};
    return state < 5 ? states[state] : "未知";
}
inline std::string rate_text(uint32_t bitrate) {
    return bitrate >= 1000000 ? std::format("{:g}M", bitrate / 1e6) : std::format("{:g}k", bitrate / 1e3);
}
inline std::string frame_brief(const CanFrame& f) {
    std::string kind = f.fd ? (f.brs ? "FD·BRS  " : "FD  ") : "";
    return can_id(f) + "  " + kind + (f.dlc ? payload(f) : "—");
}
} // namespace canopy::ui
