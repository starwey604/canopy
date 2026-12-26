#include "canopy/ui/window_manager.h"
#include "canopy/ui/device_detail_window.h"
#include "canopy/ui/main_window.h"
#include <gtkmm/application.h>
#include <algorithm>

namespace canopy::ui {
namespace {
void apply_theme(Gtk::Window& win, bool dark) {
    win.remove_css_class(dark ? "canopy-light" : "canopy-dark");
    win.add_css_class(dark ? "canopy-dark" : "canopy-light");
}
} // namespace
WindowManager::WindowManager(MainWindow& owner, CanopySession& session, const DeviceUiRegistry& registry)
    : owner_(owner), session_(session), registry_(registry) {
}
WindowManager::~WindowManager() {
    close_all();
}
void WindowManager::apply_window_chrome(Gtk::Window& win) {
    win.add_css_class("canopy");
    apply_theme(win, dark_);
    if (auto app = owner_.get_application())
        app->add_window(win);
}
void WindowManager::set_dark_theme(bool dark) {
    dark_ = dark;
    for (auto& [id, win] : detail_windows_)
        apply_theme(*win, dark);
    for (auto& [key, win] : aux_windows_)
        apply_theme(*win, dark);
}
DeviceDetailWindow* WindowManager::find_device_detail(uint64_t id) const noexcept {
    auto it = detail_windows_.find(id);
    return it == detail_windows_.end() ? nullptr : it->second.get();
}
DeviceDetailWindow* WindowManager::open_device_detail(uint64_t id, const SessionSnapshot& snap) {
    if (auto* win = find_device_detail(id)) {
        win->present();
        return win;
    }
    auto dev = std::ranges::find(snap.devices, id, &DeviceInstanceSnapshot::instance_id);
    if (dev == snap.devices.end())
        return nullptr;
    auto owned = std::make_unique<DeviceDetailWindow>(session_, registry_, *dev);
    auto* win = owned.get();
    detail_windows_.emplace(id, std::move(owned));
    apply_window_chrome(*win);
    win->signal_close_request().connect(
        [this, id] {
            close_device_detail(id);
            return true;
        },
        false);
    win->update(snap, *dev);
    win->present();
    return win;
}
void WindowManager::close_device_detail(uint64_t id) {
    if (auto node = detail_windows_.extract(id)) {
        node.mapped()->prepare_close();
        retire_window(std::move(node.mapped()));
    }
}
Gtk::Window* WindowManager::open_aux_window(std::string_view key, const WindowFactory& factory) {
    std::string name(key);
    if (auto it = aux_windows_.find(name); it != aux_windows_.end()) {
        it->second->present();
        return it->second.get();
    }
    auto owned = factory();
    if (!owned)
        return nullptr;
    auto* win = owned.get();
    aux_windows_.emplace(name, std::move(owned));
    apply_window_chrome(*win);
    win->signal_close_request().connect(
        [this, name] {
            close_aux_window(name);
            return true;
        },
        false);
    win->present();
    return win;
}
void WindowManager::close_aux_window(std::string_view key) {
    if (auto node = aux_windows_.extract(std::string(key)))
        retire_window(std::move(node.mapped()));
}
void WindowManager::retire_window(std::unique_ptr<Gtk::Window> win) {
    win->hide();
    if (auto app = win->get_application())
        app->remove_window(*win);
    retiring_.push_back(std::move(win));
    if (!retire_idle_.connected())
        retire_idle_ = Glib::signal_idle().connect([this] {
            retiring_.clear();
            return false;
        });
}
void WindowManager::update(const SessionSnapshot& snap) {
    std::vector<uint64_t> removed;
    for (auto& [id, win] : detail_windows_) {
        auto dev = std::ranges::find(snap.devices, id, &DeviceInstanceSnapshot::instance_id);
        if (dev == snap.devices.end())
            removed.push_back(id);
        else
            win->update(snap, *dev);
    }
    for (auto id : removed)
        close_device_detail(id);
}
void WindowManager::close_all() {
    while (!detail_windows_.empty())
        close_device_detail(detail_windows_.begin()->first);
    while (!aux_windows_.empty())
        close_aux_window(aux_windows_.begin()->first);
    retire_idle_.disconnect();
    retiring_.clear();
}
} // namespace canopy::ui
