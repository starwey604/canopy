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
} // namespace canopy::ui
