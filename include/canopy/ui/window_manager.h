#pragma once
#include "canopy/session.h"
#include "canopy/ui/device_ui.h"
#include <gtkmm/window.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace canopy::ui {

class MainWindow;
class DeviceDetailWindow;

class WindowManager final {
  public:
    WindowManager(MainWindow& owner, CanopySession& session, const DeviceUiRegistry& registry);
    ~WindowManager();

    WindowManager(const WindowManager&) = delete;
    WindowManager& operator=(const WindowManager&) = delete;

    // Open a DeviceDetailWindow for instance_id, or focus/present the existing one.
    // Returns pointer to the window (or nullptr if instance_id is not present in snap.devices).
    DeviceDetailWindow* open_device_detail(uint64_t instance_id, const SessionSnapshot& snap);

    // Close a specific detail window if open. Safe to call from inside signal_close_request.
    void close_device_detail(uint64_t instance_id);

    // Check if a detail window is currently open for instance_id.
    DeviceDetailWindow* find_device_detail(uint64_t instance_id) const noexcept;

    // Generic keyed top-level window pop-out (prevents duplicates by key).
    using WindowFactory = std::function<std::unique_ptr<Gtk::Window>()>;
    Gtk::Window* open_aux_window(std::string_view key, const WindowFactory& factory);
    void close_aux_window(std::string_view key);

    // Called at 30 Hz from MainWindow::refresh():
    // - Updates all open DeviceDetailWindows with fresh SessionSnapshot & DeviceInstanceSnapshot.
    // - Automatically closes any DeviceDetailWindow whose device was unbound/removed.
    // - Keeps windows open (showing offline state) when adapter disconnects.
    void update(const SessionSnapshot& snap);

    // Called by MainWindow::update_theme() whenever light/dark changes.
    void set_dark_theme(bool dark);

    // Called by MainWindow::shutdown() BEFORE session_->request_shutdown().
    // Synchronously prepares and destroys all secondary windows.
    void close_all();

    size_t open_detail_count() const noexcept { return detail_windows_.size(); }
    size_t open_aux_count() const noexcept { return aux_windows_.size(); }

  private:
    void apply_window_chrome(Gtk::Window& win);
    void retire_window(std::unique_ptr<Gtk::Window> win);

    MainWindow& owner_;
    CanopySession& session_;
    const DeviceUiRegistry& registry_;
    bool dark_{false};

    std::unordered_map<uint64_t, std::unique_ptr<DeviceDetailWindow>> detail_windows_;
    std::unordered_map<std::string, std::unique_ptr<Gtk::Window>> aux_windows_;
    // Windows closed from inside their own GTK signal handlers are moved here and
    // destroyed on the next idle tick to prevent use-after-free during signal unwinding.
    std::vector<std::unique_ptr<Gtk::Window>> retiring_;
    sigc::connection retire_idle_;
};

} // namespace canopy::ui
