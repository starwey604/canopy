#pragma once
#include "canopy/session.h"
#include "canopy/ui/device_ui.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/label.h>
#include <gtkmm/paned.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/sizegroup.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

namespace canopy::ui {

class WaveformWidget;

class DeviceDetailWindow final : public Gtk::Window {
  public:
    DeviceDetailWindow(CanopySession& session, const DeviceUiRegistry& registry,
                       const DeviceInstanceSnapshot& dev);
    ~DeviceDetailWindow() override;

    uint64_t instance_id() const noexcept { return instance_id_; }

    // Called at 30 Hz by WindowManager::update().
    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev);

    // Called by WindowManager before hiding/destroying the window.
    // Detaches frame-clock ticks & pending async operations safely.
    void prepare_close();

  private:
    CanopySession& session_;
    uint64_t instance_id_;
    bool closing_{false};

    // HeaderBar widgets
    Gtk::HeaderBar header_;
    Gtk::Label title_label_;
    Gtk::Label binding_label_;
    Gtk::Label state_pill_;
    Gtk::ToggleButton enable_btn_{"使能"};
    Gtk::Button estop_btn_{"急停"};
    Glib::RefPtr<Gtk::SizeGroup> action_height_{Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::VERTICAL)};

    // Horizontal split body
    Gtk::Paned split_{Gtk::Orientation::HORIZONTAL};
    Gtk::ScrolledWindow left_scroll_;
    DeviceDetailPanelBase* detail_panel_{nullptr};
    WaveformWidget* waveform_{nullptr};
};

} // namespace canopy::ui
