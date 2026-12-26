#include "dji_ui.h"
#include "wire.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/mode_segmented_bar.h"
#include "../../ui/widgets.h"
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/stack.h>
#include <gtkmm/stringlist.h>

namespace canopy::ui {
Gtk::Box& make_no_response_banner(std::function<void()> switch_to_voltage) {
    auto& row = box();
    row.add_css_class("canopy-banner-warn");
    auto& hint = label("GM6020 未响应 0x1FE/0x2FE 电流指令：请确认固件 ≥ 1.0.11.2 且已在 RoboMaster Assistant "
                       "开启电流环，或切换至电压环。");
    hint.set_wrap(true);
    hint.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    hint.set_hexpand(true);
    row.append(hint);
    auto& action = *Gtk::make_managed<Gtk::Button>("切换至电压环");
    action.set_valign(Gtk::Align::CENTER);
    action.set_tooltip_text("点击切换至电压环 (0x1FF/0x2FF)，切换前自动失能");
    action.signal_clicked().connect(std::move(switch_to_voltage));
    row.append(action);
    row.hide();
    return row;
}

namespace {
using enum DjiModel;
using enum DjiControlMode;

class DjiBindForm final : public DeviceBindForm {
    CanopySession& session_;
    Gtk::Entry name_;
    Gtk::DropDown model_{std::vector<Glib::ustring>{"C610 / M2006 (电流环)", "C620 / M3508 (电流环)",
                                                    "GM6020 (电流环 · 0x1FE/0x2FE)",
                                                    "GM6020 (电压环 · 0x1FF/0x2FF)"}};
    Gtk::SpinButton id_, gear_;
    Gtk::CheckButton custom_{"覆盖出厂减速比"};
    Gtk::Label hint_, kt_, preview_, shared_, notice_;
    Gtk::Button ok_{"确认绑定"};
    uint32_t prefilled_{};
    bool initialized_{};
    DjiBindConfig config() const {
        auto idx = model_.get_selected();
        DjiBindConfig c{idx >= 2 ? GM6020 : DjiModel(idx), uint8_t(id_.get_value_as_int()),
                        idx == 3 ? DjiDriveMode::Voltage : DjiDriveMode::Current};
        if (custom_.get_active())
            c.custom_gear_ratio = gear_.get_value();
        return c;
    }
    static std::string conflict(DjiBindConfig c, const SessionSnapshot& snap) {
        auto slot = dji_slot(c);
        for (auto& dev : snap.devices) {
            for (auto& claim : dev.claimed_tx_slots)
                if (slots_overlap(claim, slot))
                    return std::format("TX 槽位冲突：0x{:03X} DATA[{}..{}] 已被「{}」占用", slot.can_id,
                                       slot.offset, slot.offset + 1, dev.name);
            if (dev.family_id == "dji_rm" &&
                dji_rx_id(std::static_pointer_cast<const DjiState>(dev.state)->config) == dji_rx_id(c))
                return std::format(
                    "RX 反馈 ID 冲突：0x{:03X} 已被「{}」占用。C610/C620 #5–8 与 GM6020 #1–4 共用反馈 ID。",
                    dji_rx_id(c), dev.name);
        }
        return {};
    }
    void refresh() {
        bool gm = model_.get_selected() >= 2;
        id_.set_range(1, gm ? 7 : 8);
        auto c = config();
        auto spec = dji_spec(c.model);
        auto slot = dji_slot(c);
        auto rx = dji_rx_id(c);
        text(hint_, gm ? std::format("拨码 {:03b} · 1:{} 2:{} 3:{}", c.id, c.id & 1 ? "ON" : "OFF",
                                     c.id & 2 ? "ON" : "OFF", c.id & 4 ? "ON" : "OFF")
                       : std::format("绿灯每 1 s 闪 {} 次", c.id));
        gear_.set_sensitive(custom_.get_active());
        if (!custom_.get_active())
            gear_.set_value(spec.gear);
        auto mech = dji::mechanics(c, spec);
        text(kt_, std::format("有效 Kt = {:.4f} N·m/A   (转子 {:.5f} × {:.4f})", mech.kt, spec.kt_rotor,
                              mech.gear));
        name_.set_placeholder_text(std::format("{}{} #{}", spec.name, dji::voltage(c) ? "(V)" : "", c.id));
        text(preview_, std::format("TX 0x{:03X} [{}] DATA[{}..{}] · RX 0x{:03X} · 1 kHz", slot.can_id,
                                   slot.offset / 2, slot.offset, slot.offset + 1, rx));
        text(shared_, std::format("标准帧 8B · {} ID {} 共享发送帧", gm ? "GM6020" : "C610/C620",
                                  c.id <= 4 ? "1..4"
                                  : gm      ? "5..7"
                                            : "5..8"));
        auto snap = session_.snapshot();
        auto msg = conflict(c, snap);
        bool blocked = !msg.empty();
        ok_.set_sensitive(!blocked);
        if (!blocked) {
            if (prefilled_ == rx && rx >= 0x205 && rx <= 0x208)
                msg = std::format("0x{:03X} 可能为 GM6020 #{} 或 C610/C620 #{}，请确认型号。\n", rx,
                                  rx - 0x204, rx - 0x200);
            if (gm)
                msg += dji::voltage(c)
                           ? "电压环 (0x1FF/0x2FF) 适配出厂默认或未开启电流环的 GM6020；若已开启电流环请"
                             "切回电流环（否则电机橙灯常亮）。"
                           : "GM6020 出厂默认为电压环 (0x1FF/0x2FF)。电流环 (0x1FE/0x2FE) 需要固件 ≥ "
                             "1.0.11.2 且在 RoboMaster Assistant 中开启电流环开关；绑定后也可随时切换。";
            if (dji::voltage(c) && slot.can_id == 0x1ff)
                for (auto& dev : snap.devices)
                    if (dev.family_id == "dji_rm" &&
                        std::static_pointer_cast<const DjiState>(dev.state)->config.model != GM6020 &&
                        std::ranges::any_of(dev.claimed_tx_slots,
                                            [](auto& claim) { return claim.can_id == 0x1ff; })) {
                        msg += "\n0x1FF 与 C610/C620 共享发送帧，已自动合成各槽位。";
                        break;
                    }
        }
        text(notice_, msg);
        style(notice_, "canopy-banner-err", blocked);
        style(notice_, "canopy-banner-warn", !blocked);
        notice_.set_visible(!msg.empty());
    }

public:
    DjiBindForm(CanopySession& session, std::function<void()> close)
        : DeviceBindForm(Gtk::Orientation::VERTICAL, 10), session_(session) {
        set_margin(14);
        auto field = [&](const char* title, Gtk::Widget& w) {
            auto& row = box();
            row.append(label(title));
            w.set_hexpand(true);
            row.append(w);
            append(row);
        };
        model_.set_selected(1);
        field("型号与驱动", model_);
        numeric(id_, 1, 8, 1, 0, 1);
        id_.set_name("dji-id");
        auto& ids = box();
        ids.append(id_);
        ids.append(hint_);
        field("ESC ID", ids);
        auto& gears = box();
        numeric(gear_, .01, 500, .5, 4, 1);
        gear_.set_name("dji-gear");
        gear_.set_hexpand(true);
        gears.append(custom_);
        gears.append(gear_);
        append(gears);
        append(kt_);
        field("显示名称 (可选)", name_);
        auto& map = box(4, Gtk::Orientation::VERTICAL);
        map.add_css_class("canopy-metrics");
        preview_.add_css_class("canopy-mono");
        preview_.add_css_class("canopy-small");
        map.append(preview_);
        map.append(shared_);
        append(map);
        for (auto l : {&kt_, &hint_, &shared_})
            l->add_css_class("canopy-muted");
        for (auto l : {&preview_, &shared_, &kt_, &notice_})
            l->set_xalign(0);
        notice_.set_wrap(true);
        notice_.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        append(notice_);
        auto& actions = box();
        actions.set_halign(Gtk::Align::END);
        auto& cancel = *Gtk::make_managed<Gtk::Button>("取消");
        cancel.signal_clicked().connect(close);
        actions.append(cancel);
        ok_.add_css_class("canopy-primary");
        actions.append(ok_);
        append(actions);
        ok_.signal_clicked().connect([this, close] {
            auto n = name_.get_text();
            if (n.empty())
                n = name_.get_placeholder_text();
            if (session_.bind_device("dji_rm", n, config()))
                close();
            else {
                refresh();
                if (ok_.get_sensitive()) {
                    text(notice_, "绑定失败，请检查 ESC ID 和发送槽位。");
                    notice_.show();
                }
            }
        });
        auto changed = [this] { refresh(); };
        signal_map().connect(changed);
        model_.property_selected().signal_changed().connect(changed);
        id_.signal_value_changed().connect(changed);
        custom_.signal_toggled().connect(changed);
        gear_.signal_value_changed().connect(changed);
        refresh();
    }
    void focus_initial() override {
        if (!prefilled_ && !initialized_) {
            initialized_ = true;
            auto snap = session_.snapshot();
            auto c = config();
            for (c.id = 1; c.id <= (c.model == GM6020 ? 7 : 8); ++c.id)
                if (conflict(c, snap).empty()) {
                    id_.set_value(c.id);
                    break;
                }
        }
        id_.grab_focus();
    }
    bool prefill(const CanFrame& f) override {
        if (!dji::feedback(f))
            return false;
        prefilled_ = f.id;
        bool gm = f.id >= 0x209 || (f.id >= 0x205 && f.data[6]);
        model_.set_selected(gm ? 2 : f.data[6] ? 1 : 0);
        id_.set_value(f.id - (gm ? 0x204 : 0x200));
        name_.set_text("");
        refresh();
        return true;
    }
};

struct Track {
    SliderConfig cfg;
    double target, actual;
};
Track track(const DjiState& s) {
    auto& m = s.mech;
    if (s.mode == Position || s.mode == Mit) {
        SliderConfig cfg{m.pos_limit_min, m.pos_limit_max, .01, .1, 3, "rad",
                         s.mode == Mit ? "MIT 位置目标" : "位置目标"};
        if (m.soft_pos_limit_active) {
            cfg.hard_min = cfg.min;
            cfg.hard_max = cfg.max;
        }
        return {cfg, s.mode == Mit ? s.mit_target.p_ref : s.target, s.position};
    }
    if (s.mode == Velocity) {
        auto spec = dji_spec(s.config.model);
        double v = std::round(spec.no_load_rad_s * spec.gear / m.gear_ratio * 10.) / 10.;
        return {{-v, v, .1, 1, 2, "rad/s", "目标转速"}, s.target, s.velocity};
    }
    auto direct = [&](SliderConfig cfg, double actual) {
        cfg.hard_min = cfg.min;
        cfg.hard_max = cfg.max;
        return Track{std::move(cfg), s.target, actual};
    };
    if (dji::voltage(s.config)) {
        double lim = m.soft_output_limit;
        auto& cfg = s.mit_config;
        double v = s.current * cfg.r_phase + cfg.ke_rotor * s.rotor_velocity;
        if (s.direct_unit == DjiDirectUnit::Volts) {
            lim *= cfg.v_bus / dji::voltage_raw;
            return direct({-lim, lim, .1, 1, 2, "V", "电压限幅 (实测为估算)"}, v);
        }
        return direct({-lim, lim, 50, 500, 0, "raw", "电压原码 (实测为估算)"},
                      std::round(v / cfg.v_bus * dji::voltage_raw));
    }
    double lim = dji::amp_limit(s);
    if (s.direct_unit == DjiDirectUnit::TorqueNm) {
        lim *= m.kt_effective;
        return direct({-lim, lim, .02, .2, 3, "N·m", "力矩限幅"}, s.torque);
    }
    return direct({-lim, lim, .05, .5, 2, "A", "安全限流"}, s.current);
}

class DjiMotorCard final : public DeviceCardBase {
    CanopySession& session_;
    uint64_t id_;
    DjiState state_;
    Gtk::Label binding_, status_, reason_, metrics_, command_, advisory_;
    Gtk::Button drive_switch_;
    Gtk::Box* no_response_box_{};
    bool switch_failed_{};
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, remove_{"×"};
    ModeSegmentedBar mode_{"电流", "速度", "位置", "MIT"};
    DualTrackSlider slider_{SliderConfig{}};
    std::array<std::optional<std::pair<double, double>>, 4> custom_bounds_;
    Gtk::Stack pages_;
    Gtk::DropDown units_;
    bool syncing_{};
    struct Page {
        Gtk::SpinButton target;
        Gtk::Label unit;
        Gtk::Label* limit_caption{};
        Gtk::Button clear{"归零"};
        std::array<Gtk::SpinButton, 5> fields;
    };
    std::array<Page, 4> page_;
    static constexpr const char* names[] = {"direct", "vel", "pos", "mit"};
    static bool editing(Gtk::SpinButton& spin) {
        return (spin.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
    }
    void send(DjiCommand cmd) {
        if (!syncing_)
            session_.send_device_command(id_, std::move(cmd));
    }
    void switch_drive(DjiDriveMode drive) {
        switch_failed_ = !session_.send_device_command(id_, DjiCommand{drive});
    }
    void sync_drive() {
        bool volt = dji::voltage(state_.config);
        mode_.set_item_label(0, volt ? "电压" : "电流");
        units_.set_model(Gtk::StringList::create({volt ? "raw" : "A", volt ? "V" : "N·m"}));
        for (auto mode : {Direct, Velocity, Position})
            text(*page_[int(mode)].limit_caption, volt ? "电压限幅 · raw" : "安全限流 · A");
        if (state_.config.model == GM6020) {
            drive_switch_.set_label(volt ? "电压环" : "电流环");
            drive_switch_.set_tooltip_text(volt ? "点击切换至电流环 (0x1FE/0x2FE)，切换前自动失能"
                                                : "点击切换至电压环 (0x1FF/0x2FF)，切换前自动失能");
            mode_.set_item_tooltip(3, volt ? advisory_.get_text() : "");
        }
    }
    void edit(DjiControlMode mode, int index) {
        if (syncing_ || mode != state_.mode)
            return;
        // A slider drag or detail-panel edit can precede the next UI refresh. Merge
        // just this field into the worker's latest target rather than replaying the row.
        auto snap = session_.snapshot();
        auto dev = std::ranges::find(snap.devices, id_, &DeviceInstanceSnapshot::instance_id);
        if (dev == snap.devices.end())
            return;
        auto& current = *std::static_pointer_cast<const DjiState>(dev->state);
        if (current.mode != mode || current.config.drive != state_.config.drive)
            return;
        double value = page_[int(mode)].fields[index].get_value();
        if (mode == Mit) {
            if (index == 4) {
                auto cfg = current.mit_config;
                cfg.torque_limit = value;
                send(cfg);
            } else {
                auto t = current.mit_target;
                std::array targets{&t.kp, &t.kd, &t.v_ref, &t.t_ff};
                *targets[index] = value;
                send(t);
            }
            return;
        }
        auto t = current.full_tuning;
        if (mode == Position && index < 4) {
            std::array gains{&t.pos.kp, &t.pos.output_limit, &t.vel.kp, &t.vel.ki};
            *gains[index] = value;
        } else if (mode == Velocity && index < 3) {
            std::array gains{&t.vel.kp, &t.vel.ki, &t.vel.kd};
            *gains[index] = value;
        } else {
            t.soft_output_limit = t.vel.output_limit = value;
        }
        send(t);
    }
    void build_page(DjiControlMode mode, std::initializer_list<const char*> labels) {
        auto& p = page_[int(mode)];
        auto& row = box(8);
        row.add_css_class("canopy-param-row");
        pages_.add(row, names[int(mode)]);
        auto add = [&](Gtk::Widget& caption, Gtk::Widget& input) {
            auto& col = box(2, Gtk::Orientation::VERTICAL);
            caption.add_css_class("canopy-muted");
            col.append(caption);
            col.append(input);
            col.set_hexpand(true);
            row.append(col);
        };
        if (mode != Mit) {
            p.unit.set_xalign(0);
            add(p.unit, p.target);
            p.target.signal_value_changed().connect([this, mode, &p] {
                if (mode == state_.mode)
                    send(DjiTarget{p.target.get_value()});
            });
            if (mode != Position) {
                p.clear.set_valign(Gtk::Align::END);
                p.clear.signal_clicked().connect([this] { send(DjiTarget{0}); });
                row.append(p.clear);
            }
        }
        int i = 0;
        auto field = [&](Gtk::Label& caption) {
            auto& f = p.fields[i];
            add(caption, f);
            f.signal_value_changed().connect([this, mode, i] { edit(mode, i); });
            ++i;
        };
        for (auto title : labels)
            field(label(title));
        if (mode != Mit) {
            p.limit_caption = &label("");
            field(*p.limit_caption);
        }
        if (mode == Direct)
            add(label("目标单位"), units_);
    }
    void parameters(const Track& tr, bool ready, bool active, bool force) {
        auto& s = state_;
        auto& p = page_[int(s.mode)];
        pages_.set_visible_child(names[int(s.mode)]);
        auto set = [force](Gtk::SpinButton& f, double value, double lo, double hi, double step, int digits,
                           bool sensitive) {
            f.set_sensitive(sensitive);
            if (!force && sensitive && editing(f))
                return;
            f.set_width_chars(6);
            f.set_max_width_chars(8);
            numeric(f, lo, hi, step, digits, value);
        };
        if (s.mode != Mit) {
            auto& c = tr.cfg;
            text(p.unit, "目标 · " + c.unit);
            set(p.target, tr.target, c.hard_min, c.hard_max, c.step, c.precision, active && c.min < c.max);
            p.clear.set_sensitive(active);
        }
        auto& f = p.fields;
        auto& t = s.full_tuning;
        bool volt = dji::voltage(s.config);
        if (s.mode == Mit) {
            auto& m = s.mit_target;
            auto& cfg = s.mit_config;
            set(f[0], m.kp, 0, cfg.kp_max, .1, 2, active);
            set(f[1], m.kd, 0, cfg.kd_max, .01, 3, active);
            set(f[2], m.v_ref, -1e6, 1e6, .1, 2, active);
            set(f[3], m.t_ff, -cfg.torque_limit, cfg.torque_limit, .01, 3, active);
            set(f[4], cfg.torque_limit, 0, 1e5, .01, 3, ready);
            return;
        }
        if (s.mode == Direct) {
            units_.set_selected(s.direct_unit == DjiDirectUnit::Native ? 0 : 1);
            units_.set_sensitive(ready);
        } else if (s.mode == Velocity) {
            set(f[0], t.vel.kp, 0, 1e6, .05, 3, ready);
            set(f[1], t.vel.ki, 0, 1e6, .05, 3, ready);
            set(f[2], t.vel.kd, 0, 1e6, .0001, 5, ready);
        } else {
            set(f[0], t.pos.kp, 0, 1e6, .1, 3, ready);
            set(f[1], t.pos.output_limit, 0, 1e6, .1, 2, ready);
            set(f[2], t.vel.kp, 0, 1e6, .05, 3, ready);
            set(f[3], t.vel.ki, 0, 1e6, .05, 3, ready);
        }
        set(f[s.mode == Direct     ? 0
              : s.mode == Velocity ? 3
                                   : 4],
            t.soft_output_limit, 0, volt ? dji::voltage_raw : dji_spec(s.config.model).amps, volt ? 50 : .05,
            volt ? 0 : 2, ready);
    }

public:
    DjiMotorCard(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(Gtk::Orientation::VERTICAL, 6), session_(session), id_(dev.instance_id),
          state_(*std::static_pointer_cast<const DjiState>(dev.state)) {
        for (auto css : {"canopy-surface", "canopy-card", "canopy-motor-bar", "canopy-dji"})
            add_css_class(css);
        auto& head = box(8);
        head.add_css_class("canopy-motor-header");
        head.append(icon("motor", 20));
        auto& title = label(dev.name, "canopy-heading");
        expand(title);
        title.set_tooltip_text(dev.name);
        head.append(title);
        head.append(label(dev.model.substr(dev.model.find('/') + 1), "canopy-pill-wisp"));
        bool gm = state_.config.model == GM6020;
        if (gm) {
            drive_switch_.set_name("dji-drive-switch");
            drive_switch_.signal_clicked().connect([this] {
                switch_drive(dji::voltage(state_.config) ? DjiDriveMode::Current : DjiDriveMode::Voltage);
            });
            head.append(drive_switch_);
        }
        binding_.add_css_class("canopy-mono");
        binding_.add_css_class("canopy-id-chip");
        head.append(binding_);
        status_.add_css_class("canopy-motor-status");
        status_.set_valign(Gtk::Align::CENTER);
        enable_.set_valign(Gtk::Align::CENTER);
        head.append(status_);
        head.append(enable_);
        head.append(zero_);
        auto& detail = *Gtk::make_managed<Gtk::Button>("详情");
        detail.set_name("motor-detail");
        detail.signal_clicked().connect([this] { detail_requested.emit(); });
        head.append(detail);
        remove_.set_tooltip_text("移除电机");
        head.append(remove_);
        append(head);
        metrics_.add_css_class("canopy-metrics-strip");
        metrics_.add_css_class("canopy-mono");
        metrics_.set_xalign(0);
        append(metrics_);
        reason_.add_css_class("canopy-banner-warn");
        append(reason_);
        if (gm) {
            no_response_box_ = &make_no_response_banner([this] { switch_drive(DjiDriveMode::Voltage); });
            append(*no_response_box_);
            advisory_.set_text("电压环 MIT 为开环估算 (V = I·R + Ke·ω)，受母线电压及温升影响。建议使用固件 ≥ "
                               "1.0.11.2 的电流环。");
            advisory_.set_wrap(true);
            advisory_.add_css_class("canopy-banner-warn");
            append(advisory_);
        }
        auto& control = box();
        control.append(mode_);
        command_.set_hexpand(true);
        command_.set_xalign(1);
        command_.add_css_class("canopy-mono");
        control.append(command_);
        append(control);
        append(slider_);
        pages_.set_name("dji-mode-params");
        build_page(Direct, {});
        build_page(Velocity, {"Vel Kp", "Vel Ki", "Vel Kd"});
        build_page(Position, {"Pos Kp", "最大转速 · rad/s", "Vel Kp", "Vel Ki"});
        build_page(Mit, {"Kp · N·m/rad", "Kd · N·m·s/rad", "速度 · rad/s", "前馈 · N·m", "力矩限幅 · N·m"});
        append(pages_);
        sync_drive();
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { send(DjiSetZero{}); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
        mode_.selected.connect([this](int i) {
            // Don't accept a value in the old units while waiting for the new snapshot.
            pages_.set_sensitive(false);
            slider_.set_sensitive(false);
            send(DjiControlMode(i));
        });
        units_.property_selected().signal_changed().connect([this] {
            if (syncing_)
                return;
            pages_.set_sensitive(false);
            slider_.set_sensitive(false);
            send(units_.get_selected() == 0    ? DjiDirectUnit::Native
                 : dji::voltage(state_.config) ? DjiDirectUnit::Volts
                                               : DjiDirectUnit::TorqueNm);
        });
        slider_.changed.connect([this](double v) { send(DjiTarget{v}); });
        slider_.bounds_changed.connect(
            [this](double lo, double hi) { custom_bounds_[int(state_.mode)] = std::pair{lo, hi}; });
    }
    void update(const SessionSnapshot& session, const DeviceInstanceSnapshot& dev) override {
        syncing_ = true;
        auto& next = *std::static_pointer_cast<const DjiState>(dev.state);
        bool drive_changed = next.config.drive != state_.config.drive;
        if (next.direct_unit != state_.direct_unit)
            custom_bounds_[int(Direct)].reset();
        state_ = next;
        auto& s = state_;
        if (drive_changed) {
            custom_bounds_ = {};
            switch_failed_ = false;
            sync_drive();
        }
        text(binding_, dev.binding_summary);
        bool online = session.connected && session.channel_started, ready = can_send(session) && !dev.faulted,
             active = ready && dev.enabled;
        text(status_, !online ? "离线" : dev.faulted ? "故障" : dev.enabled ? "已使能" : "未使能");
        pill(status_, dev.faulted ? "err" : dev.enabled ? "ok" : "idle");
        enable_.set_label(dev.enabled ? "失能" : "使能");
        enable_.set_active(dev.enabled);
        enable_.set_sensitive(ready || dev.enabled);
        style(enable_, "canopy-primary", !dev.enabled);
        zero_.set_sensitive(ready && s.measured);
        remove_.set_sensitive(!dev.enabled && !upgrading(session));
        text(reason_, dev.faulted ? dev.fault_text : switch_failed_ ? drive_error : dev.disarmed_reason);
        reason_.set_visible(!reason_.get_text().empty());
        if (no_response_box_) {
            drive_switch_.set_sensitive(ready || !session.connected);
            no_response_box_->set_visible(!dji::voltage(s.config) && s.current_no_response);
            no_response_box_->set_sensitive(ready);
        }
        text(metrics_,
             s.measured
                 ? std::format(
                       "角度 {:+.3f} rad     转速 {:+.2f} rad/s     力矩 {:+.3f} N·m ({:+.2f} A)     温度 {}",
                       s.position, s.velocity, s.torque, s.current,
                       s.config.model == C610_M2006 ? "—" : std::format("{} °C", s.temperature))
                 : "等待反馈");
        mode_.set_active_index(int(s.mode));
        mode_.set_sensitive(ready);
        advisory_.set_visible(dji::voltage(s.config) && s.mode == Mit);
        text(command_, dji::voltage(s.config)
                           ? std::format("输出 {:+.2f} V · raw {:+}", s.command_volts, s.raw_tx_cmd)
                           : std::format("输出 {:+.2f} A · raw {:+}", s.command_amps, s.raw_tx_cmd));
        auto tr = track(s);
        tr.cfg.apply_window(custom_bounds_[int(s.mode)], tr.target);
        // A zero safety limit leaves no draggable range.
        slider_.set_visible(tr.cfg.min < tr.cfg.max);
        if (tr.cfg.min < tr.cfg.max)
            slider_.configure(tr.cfg);
        slider_.update(tr.target, s.measured ? std::optional(tr.actual) : std::nullopt,
                       active && tr.cfg.min < tr.cfg.max);
        parameters(tr, ready, active, drive_changed);
        pages_.set_sensitive(ready);
        slider_.set_sensitive(true); // Only the scale requires an armed motor.
        syncing_ = false;
    }
};
class DjiUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "dji_rm"; }
    DeviceBrandMeta brand_meta() const override {
        return {"dji_rm",
                "DJI RoboMaster",
                "C610 / C620 / GM6020",
                "CAN 2.0 · 1 Mbps",
                "/org/wispcan/canopy/brands/dji_rm.png",
                "canopy-motor-symbolic",
                "DJI",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<DjiBindForm>(s, std::move(close));
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<DjiMotorCard>(s, d);
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& d) const override {
        return make_dji_detail_panel(s, d);
    }
};
} // namespace
std::shared_ptr<const IDeviceUiPlugin> make_dji_rm_ui() {
    return std::make_shared<DjiUi>();
}
} // namespace canopy::ui
