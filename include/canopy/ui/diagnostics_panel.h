#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <gtkmm/label.h>
#include <gtkmm/button.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/filedialog.h>

namespace canopy::ui {
class DiagnosticsPanel final : public Gtk::Box {
public:
    DiagnosticsPanel(CanopySession&, const std::function<void()>& close);
    void update(const SessionSnapshot&);

private:
    void choose();
    void selected(const Glib::RefPtr<Gio::AsyncResult>&);
    void inspect(const std::string&, std::vector<uint8_t>);
    CanopySession& session_;
    Gtk::Label state_, tec_, iso_, overruns_, scheduler_, fw_, uid_, slot_, confirmed_, uptime_, resets_,
        fps_, drops_;
    Gtk::Box faults_{Gtk::Orientation::VERTICAL, 5}, ota_{Gtk::Orientation::VERTICAL, 7};
    Gtk::ToggleButton bus_off_{"注入 Bus-Off"};
    Gtk::Button generate_{"生成虚拟测试镜像"}, choose_{"选择 .bin"}, start_{"开始一键升级"}, abort_{"中止"},
        confirm_{"确认新固件"};
    Gtk::Label unsupported_{"当前适配器不支持 Wisp Extension OTA"},
        notice_{"升级前将自动停止 CAN 总线与周期调度"}, image_, phase_;
    Gtk::ProgressBar progress_;
    Glib::RefPtr<Gtk::FileDialog> dialog_;
    std::vector<uint8_t> bytes_;
    std::string adapter_id_;
    bool valid_{};
};
} // namespace canopy::ui
