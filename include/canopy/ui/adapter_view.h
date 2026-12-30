#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/entry.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/label.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/stack.h>
#include <gtkmm/togglebutton.h>
#include <functional>

namespace canopy::ui {
// The "适配器" page: identity, bus health, firmware update and tools.
class AdapterView final : public Gtk::Box {
public:
    AdapterView(CanopySession&, std::function<void()> open_connect);
    void update(const SessionSnapshot&);

private:
    Gtk::Box& row(Gtk::Box& card, const char* key, Gtk::Widget& value, const char* tip = nullptr);
    void choose(uint16_t target = 0);
    void load(const Glib::RefPtr<Gio::File>&, uint16_t target);
    void selected(const Glib::RefPtr<Gio::AsyncResult>&, uint16_t target, uint64_t epoch);
    void inspect(const std::string&, std::vector<uint8_t>);
    void update_steps(const SessionSnapshot&);
    CanopySession& session_;
    Gtk::Stack stack_;
    // Overview
    Gtk::Label name_, fw_, uid_, protocol_, rate_, uptime_, fps_, note_;
    Gtk::Entry alias_entry_;
    Gtk::Button save_alias_{"保存"}, identify_{"闪灯寻线"}, copy_uid_;
    Gtk::Box *alias_row_{}, *fw_row_{}, *uid_row_{}, *uptime_row_{};
    std::string shown_alias_;
    // Health
    Gtk::Label state_, errors_, overruns_, tx_drops_, iso_, tdcv_, scheduler_, clock_;
    Gtk::Button sync_{"重新同步"};
    Gtk::Box *tx_drops_row_{}, *iso_row_{}, *tdcv_row_{}, *scheduler_row_{}, *clock_row_{};
    // Firmware
    Gtk::Box firmware_{Gtk::Orientation::VERTICAL, 10}, trial_{Gtk::Orientation::HORIZONTAL, 10},
        mode_{Gtk::Orientation::VERTICAL, 4}, steps_{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Label current_, mode_value_, image_, notice_{"更新期间会停止 CAN 总线和周期发送"}, phase_;
    std::array<Gtk::Label*, 5> step_labels_{};
    Gtk::Button mode_switch_, choose_{"选择固件文件…"}, generate_{"生成测试镜像"}, start_{"开始更新"},
        abort_{"中止"}, confirm_{"保留此固件"};
    Gtk::ProgressBar progress_;
    // Simulator
    Gtk::Box faults_{Gtk::Orientation::VERTICAL, 10};
    Gtk::ToggleButton bus_off_{"注入 Bus-Off"};
    Glib::RefPtr<Gtk::FileDialog> dialog_;
    std::vector<uint8_t> bytes_;
    std::string adapter_id_;
    uint16_t selected_target_pid_{};
    int reached_{-1};
    bool valid_{};
};
} // namespace canopy::ui
