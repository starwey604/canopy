#include "canopy/ui/adapter_view.h"
#include "canopy/ota_image.h"
#include "canopy/version.h"
#include "widgets.h"
#include <gdkmm/clipboard.h>
#include <giomm/liststore.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/window.h>
#include <cstdlib>
#include <filesystem>

namespace canopy::ui {
namespace {
std::filesystem::path firmware_path(bool native) {
    namespace fs = std::filesystem;
    auto regular = [](const fs::path& p) {
        std::error_code error;
        return fs::is_regular_file(p, error);
    };
    if (auto* path = std::getenv(native ? "WISPCAN_NATIVE_BIN" : "WISPCAN_GS_USB_BIN"); path && *path)
        return regular(path) ? fs::path(path) : fs::path{};
    fs::path relative = fs::path(native ? "build_app_native" : "build_app") / "app/zephyr/zephyr.signed.bin";
    if (auto* dir = std::getenv("WISPCAN_FIRMWARE_DIR"); dir && *dir) {
        for (auto path :
             {fs::path(dir) / (native ? "wispcan_native.signed.bin" : "wispcan_gs_usb.signed.bin"),
              fs::path(dir) / relative})
            if (regular(path))
                return path;
        return {};
    }
    auto path = fs::path(CANOPY_FIRMWARE_TREE) / relative;
    return regular(path) ? path : fs::path{};
}
std::string version_text(image_version_t v) {
    return std::format("v{}.{}.{}", v.major, v.minor, v.revision);
}
std::string grouped(size_t n) {
    auto digits = std::to_string(n);
    for (int i = int(digits.size()) - 3; i > 0; i -= 3)
        digits.insert(size_t(i), ",");
    return digits;
}
std::string duration(uint64_t ms) {
    auto s = ms / 1000;
    if (s >= 3600)
        return std::format("{} 小时 {} 分", s / 3600, s % 3600 / 60);
    if (s >= 60)
        return std::format("{} 分 {} 秒", s / 60, s % 60);
    return std::format("{} 秒", s);
}
Gtk::Box& card(const char* title, const char* name = nullptr) {
    auto& c = box(10, Gtk::Orientation::VERTICAL);
    c.add_css_class("canopy-surface");
    c.add_css_class("canopy-card");
    if (name)
        c.set_name(name);
    if (title)
        c.append(label(title, "canopy-card-title"));
    return c;
}
} // namespace

AdapterView::AdapterView(CanopySession& session, std::function<void()> open_connect)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session) {
    add_css_class("canopy-page");
    // Disconnected: one clear call to action instead of a wall of dashes.
    auto& empty = box(10, Gtk::Orientation::VERTICAL);
    empty.set_name("adapter-empty");
    empty.set_valign(Gtk::Align::CENTER);
    empty.set_halign(Gtk::Align::CENTER);
    auto& art = icon("adapter", 40);
    art.add_css_class("canopy-target");
    empty.append(art);
    auto& title = label("未连接适配器", "canopy-empty-title");
    title.set_halign(Gtk::Align::CENTER);
    empty.append(title);
    auto& hint = label("连接后可在这里查看适配器信息、总线健康和固件版本", "canopy-muted");
    hint.set_halign(Gtk::Align::CENTER);
    empty.append(hint);
    auto& cta = *Gtk::make_managed<Gtk::Button>("连接适配器");
    cta.add_css_class("canopy-primary");
    cta.set_halign(Gtk::Align::CENTER);
    cta.set_margin_top(6);
    cta.set_name("adapter-connect-cta");
    cta.signal_clicked().connect(open_connect);
    empty.append(cta);
    stack_.add(empty, "empty");

    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    auto& columns = box(16);
    columns.set_homogeneous(true);
    columns.set_margin(20);
    columns.set_valign(Gtk::Align::START);
    auto& left = box(16, Gtk::Orientation::VERTICAL);
    auto& right = box(16, Gtk::Orientation::VERTICAL);
    columns.append(left);
    columns.append(right);
    scroll.set_child(columns);
    stack_.add(scroll, "content");
    stack_.set_vexpand(true);
    append(stack_);

    // Overview
    auto& overview = card(nullptr, "adapter-overview");
    auto& head = box(10);
    name_.add_css_class("canopy-card-title");
    expand(name_);
    head.append(name_);
    identify_.set_name("adapter-identify");
    identify_.set_tooltip_text("让适配器指示灯闪烁 3 秒，便于在多台设备中找到它");
    head.append(identify_);
    overview.append(head);
    auto& alias = box(6);
    alias_entry_.set_placeholder_text("给这台适配器起个名字");
    alias_entry_.set_hexpand(true);
    alias_entry_.set_name("adapter-alias");
    save_alias_.set_name("adapter-alias-save");
    alias.append(alias_entry_);
    alias.append(save_alias_);
    alias_row_ = &row(overview, "别名", alias);
    fw_row_ = &row(overview, "固件", fw_);
    auto& uid = box(6);
    uid_.add_css_class("canopy-mono");
    uid_.set_selectable(true);
    uid_.set_ellipsize(Pango::EllipsizeMode::MIDDLE);
    uid_.set_hexpand(true);
    uid_.set_xalign(0);
    set_icon(copy_uid_, "copy");
    copy_uid_.set_tooltip_text("复制序列号");
    copy_uid_.add_css_class("canopy-icon-button");
    copy_uid_.add_css_class("canopy-flat");
    uid.append(uid_);
    uid.append(copy_uid_);
    uid_row_ = &row(overview, "序列号", uid);
    row(overview, "连接方式", protocol_);
    row(overview, "总线速率", rate_);
    uptime_row_ = &row(overview, "运行时间", uptime_);
    row(overview, "主机吞吐", fps_);
    note_.add_css_class("canopy-muted");
    note_.set_xalign(0);
    note_.set_wrap(true);
    note_.set_text("固件更新和链路诊断需要 WispCAN 适配器");
    overview.append(note_);
    left.append(overview);
    save_alias_.signal_clicked().connect([this] { session_.set_device_alias(alias_entry_.get_text().raw()); });
    alias_entry_.signal_activate().connect([this] { session_.set_device_alias(alias_entry_.get_text().raw()); });
    identify_.signal_clicked().connect([this] { session_.identify_device(); });
    copy_uid_.signal_clicked().connect([this] { get_clipboard()->set_text(uid_.get_text()); });

    // Firmware
    firmware_.add_css_class("canopy-surface");
    firmware_.add_css_class("canopy-card");
    firmware_.set_name("fw-card");
    firmware_.append(label("固件", "canopy-card-title"));
    trial_.add_css_class("canopy-banner-warn");
    trial_.set_name("fw-trial");
    auto& trial_text = label("新固件正在试运行。确认前复位或断电会自动回滚到旧版本。");
    trial_text.set_wrap(true);
    trial_text.set_hexpand(true);
    trial_.append(trial_text);
    confirm_.add_css_class("canopy-primary");
    confirm_.set_valign(Gtk::Align::CENTER);
    confirm_.set_name("fw-confirm");
    trial_.append(confirm_);
    firmware_.append(trial_);
    row(firmware_, "当前版本", current_);
    auto& mode_line = box(8);
    mode_value_.set_hexpand(true);
    mode_value_.set_xalign(0);
    mode_line.append(mode_value_);
    mode_switch_.set_name("fw-mode-switch");
    mode_line.append(mode_switch_);
    mode_.append(mode_line);
    auto& mode_hint = label("gs_usb 免驱并兼容 SocketCAN；WispNative 吞吐更高，并提供硬件时间戳与串口", "canopy-muted");
    mode_hint.set_wrap(true);
    mode_.append(mode_hint);
    auto& mode_row = row(firmware_, "USB 模式", mode_);
    mode_row.set_name("fw-mode-row");
    auto& pick = box(6);
    choose_.set_name("fw-choose");
    generate_.set_name("fw-generate");
    pick.append(choose_);
    pick.append(generate_);
    row(firmware_, "更新固件", pick);
    image_.add_css_class("canopy-banner-info");
    image_.add_css_class("canopy-mono");
    image_.set_name("fw-image");
    image_.set_xalign(0);
    image_.set_wrap(true);
    image_.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    image_.set_visible(false);
    firmware_.append(image_);
    notice_.add_css_class("canopy-banner-warn");
    notice_.set_xalign(0);
    firmware_.append(notice_);
    constexpr const char* step_names[] = {"校验", "上传", "重启", "试运行", "完成"};
    steps_.add_css_class("canopy-steps");
    steps_.set_name("fw-steps");
    for (size_t i = 0; i < step_labels_.size(); ++i) {
        if (i) {
            auto& line = label("", "canopy-step-line");
            line.set_hexpand(true);
            line.set_valign(Gtk::Align::CENTER);
            steps_.append(line);
        }
        step_labels_[i] = &label(step_names[i], "canopy-step");
        steps_.append(*step_labels_[i]);
    }
    firmware_.append(steps_);
    phase_.set_xalign(0);
    phase_.set_wrap(true);
    phase_.set_name("fw-phase");
    phase_.add_css_class("canopy-muted");
    firmware_.append(phase_);
    progress_.set_name("fw-progress");
    firmware_.append(progress_);
    auto& actions = box(8);
    actions.set_halign(Gtk::Align::END);
    abort_.set_name("fw-abort");
    start_.set_name("fw-start");
    start_.add_css_class("canopy-primary");
    actions.append(abort_);
    actions.append(start_);
    firmware_.append(actions);
    left.append(firmware_);

    // Health
    auto& health = card("总线健康", "adapter-health");
    state_.set_name("health-state");
    state_.set_halign(Gtk::Align::START);
    row(health, "状态", state_);
    errors_.set_name("health-errors");
    row(health, "错误计数", errors_, "发送错误计数 TEC / 接收错误计数 REC");
    overruns_.set_name("health-overruns");
    row(health, "接收溢出", overruns_, "适配器和电脑两侧因来不及处理而丢弃的帧");
    tx_drops_row_ = &row(health, "发送丢弃", tx_drops_);
    iso_.set_name("health-iso");
    iso_.set_halign(Gtk::Align::START);
    iso_row_ = &row(health, "隔离电源", iso_, "ISO_EN：隔离收发器供电开关");
    tdcv_row_ = &row(health, "延迟补偿", tdcv_, "CAN FD 发送器延迟补偿值 (TDCV)");
    scheduler_row_ = &row(health, "周期发送", scheduler_, "适配器硬件定时器的发送统计");
    auto& clock = box(8);
    clock_.set_hexpand(true);
    clock_.set_xalign(0);
    sync_.set_name("adapter-clock-sync");
    clock.append(clock_);
    clock.append(sync_);
    clock_row_ = &row(health, "时间同步", clock, "主机与适配器硬件时间戳的对齐误差 (RMS)");
    sync_.signal_clicked().connect([this] { session_.sync_device_clock(); });
    right.append(health);

#if CANOPY_HAS_VIRTUAL_BACKEND
    faults_.add_css_class("canopy-surface");
    faults_.add_css_class("canopy-card");
    faults_.set_name("faults-card");
    faults_.append(label("虚拟故障注入", "canopy-card-title"));
    faults_.append(label("仅在虚拟适配器上可用，用于演示告警和恢复流程", "canopy-muted"));
    auto& inject = box(6);
    auto& overflow = *Gtk::make_managed<Gtk::Button>("注入接收溢出");
    auto& reconnect = *Gtk::make_managed<Gtk::Button>("模拟断连重连");
    bus_off_.set_name("fault-bus-off");
    overflow.set_name("fault-overrun");
    reconnect.set_name("fault-reconnect");
    inject.append(bus_off_);
    inject.append(overflow);
    inject.append(reconnect);
    faults_.append(inject);
    right.append(faults_);
    bus_off_.signal_clicked().connect([this] {
        if (auto d = session_.virtual_device(session_.snapshot().adapter.id))
            d->inject_bus_off(bus_off_.get_active());
    });
    overflow.signal_clicked().connect([this] {
        if (auto d = session_.virtual_device(session_.snapshot().adapter.id))
            d->inject_rx_overruns(5);
    });
    reconnect.signal_clicked().connect([this] {
        auto s = session_.snapshot();
        if (auto d = session_.virtual_device(s.adapter.id)) {
            d->simulate_usb_disconnect();
            session_.disconnect();
            d->simulate_usb_reconnect();
            session_.connect(s.adapter.id, s.config);
        }
    });
    generate_.signal_clicked().connect([this] {
        auto s = session_.snapshot();
        if (!session_.virtual_device(s.adapter.id))
            return;
        selected_target_pid_ = 0;
        auto v = s.ota_info.slot0_ver;
        if (v.revision >= 255) {
            ++v.minor;
            v.revision = 0;
        } else
            ++v.revision;
        inspect("virtual-wispcan-" + version_text(v) + ".bin",
                build_synthetic_mcuboot_image(v.major, v.minor, v.revision, v.build_num + 1, 32768));
    });
#endif
    mode_switch_.signal_clicked().connect([this] {
        auto s = session_.snapshot();
        const auto target = s.is_wisp_native ? wisp_usb_pid : wisp_native_pid;
        auto path = firmware_path(!s.is_wisp_native);
        if (path.empty()) {
            choose(target);
            return;
        }
        load(Gio::File::create_for_path(path.string()), target);
        if (valid_ && s.ota_info.img_confirmed && s.adapter.id == adapter_id_)
            session_.start_ota(bytes_, false, true, target);
    });
    choose_.signal_clicked().connect([this] { choose(); });
    start_.signal_clicked().connect([this] {
        auto s = session_.snapshot();
        if (valid_ && s.adapter.id == adapter_id_ && s.has_wisp_ext && !upgrading(s)) {
            session_.start_ota(bytes_, false, true, selected_target_pid_);
            update(session_.snapshot());
        }
    });
    abort_.signal_clicked().connect([this] { session_.abort_ota(); });
    confirm_.signal_clicked().connect([this] { session_.confirm_ota(); });
}

Gtk::Box& AdapterView::row(Gtk::Box& card, const char* key, Gtk::Widget& value, const char* tip) {
    auto& r = box(12);
    r.add_css_class("canopy-kv");
    auto& k = label(key, "canopy-kv-key");
    k.set_size_request(76, -1);
    k.set_valign(Gtk::Align::START);
    r.append(k);
    value.set_hexpand(true);
    if (auto* l = dynamic_cast<Gtk::Label*>(&value); l && l->get_halign() == Gtk::Align::FILL)
        l->set_xalign(0);
    r.append(value);
    if (tip)
        k.set_tooltip_text(tip);
    card.append(r);
    return r;
}

void AdapterView::choose(uint16_t target) {
    auto* parent = dynamic_cast<Gtk::Window*>(get_root());
    if (!parent || dialog_)
        return;
    dialog_ = Gtk::FileDialog::create();
    dialog_->set_title("选择 MCUboot 固件");
    auto filters = Gio::ListStore<Gtk::FileFilter>::create();
    auto filter = Gtk::FileFilter::create();
    filter->set_name("已签名固件 (*.bin)");
    filter->add_suffix("bin");
    filters->append(filter);
    dialog_->set_filters(filters);
    dialog_->open(*parent, sigc::bind(sigc::mem_fun(*this, &AdapterView::selected), target,
                                      session_.snapshot().capture_epoch));
}
void AdapterView::selected(const Glib::RefPtr<Gio::AsyncResult>& result, uint16_t target, uint64_t epoch) {
    auto dialog = std::move(dialog_);
    try {
        auto file = dialog->open_finish(result);
        if (!file || epoch != session_.snapshot().capture_epoch)
            return;
        load(file, target);
    } catch (const Glib::Error& e) {
        if (e.code() != GTK_DIALOG_ERROR_DISMISSED)
            inspect("无法打开文件", {});
    }
}
void AdapterView::load(const Glib::RefPtr<Gio::File>& file, uint16_t target) {
    selected_target_pid_ = target;
    try {
        auto in = file->read();
        std::vector<uint8_t> bytes(max_image_size + 1);
        gsize count{};
        in->read_all(bytes.data(), bytes.size(), count);
        bytes.resize(count);
        if (bytes.empty())
            inspect("文件为空或无法读取", {});
        else
            inspect(file->get_basename(), std::move(bytes));
    } catch (const Glib::Error&) {
        inspect("无法打开文件", {});
    }
}
void AdapterView::inspect(const std::string& name, std::vector<uint8_t> bytes) {
    bytes_ = std::move(bytes);
    auto header = parse_mcuboot_image(bytes_);
    valid_ = header.has_value();
    bool oversize = bytes_.size() > max_image_size;
    std::string info = name + "\n";
    if (bytes_.empty())
        info.pop_back();
    else if (!valid_)
        info += "不是有效的 MCUboot 镜像";
    else
        info += std::format("{} · {} / {} B · CRC-32 0x{:08X}{}", version_text(header->ih_ver), grouped(bytes_.size()),
                            grouped(max_image_size), crc32_ieee(bytes_), oversize ? " · 超出容量" : "");
    text(image_, info);
    image_.show();
    style(image_, "canopy-banner-warn", !valid_ || oversize);
    reached_ = -1;
    update(session_.snapshot());
}

void AdapterView::update_steps(const SessionSnapshot& s) {
    // -1 none, 0 verified locally, 1 uploading, 2 rebooting, 3 trial, 4 done
    int active = -1;
    bool error = false;
    switch (s.ota_phase) {
    case OtaPhase::Uploading:
        active = reached_ = 1;
        break;
    case OtaPhase::Rebooting:
        active = reached_ = 2;
        break;
    case OtaPhase::Verified:
        active = reached_ = s.ota_info.img_confirmed ? 4 : 3;
        break;
    case OtaPhase::Aborted:
    case OtaPhase::Failed:
        active = std::max(reached_, 1);
        error = true;
        break;
    default:
        active = valid_ ? 0 : -1;
    }
    steps_.set_visible(active >= 0);
    for (int i = 0; i < int(step_labels_.size()); ++i) {
        auto& l = *step_labels_[i];
        bool done = i < active || (i == active && (i == 0 || i == 4) && !error);
        style(l, "canopy-step-done", done);
        style(l, "canopy-step-active", i == active && !done && !error);
        style(l, "canopy-step-error", i == active && error);
    }
    std::string phase;
    switch (s.ota_phase) {
    case OtaPhase::Uploading:
        phase = std::format("正在上传 {} / {} B", grouped(s.ota_written), grouped(s.ota_total));
        break;
    case OtaPhase::Rebooting:
        phase = "等待适配器重启并重新连接…";
        break;
    case OtaPhase::Verified:
        phase = s.ota_info.img_confirmed ? "更新完成，新固件已保留" : "新固件已启动，确认保留后更新才算完成";
        break;
    case OtaPhase::Aborted:
        phase = "已中止更新，适配器仍在运行旧固件";
        break;
    case OtaPhase::Failed:
        phase = "更新失败：" + s.banner;
        break;
    default:
        break;
    }
    text(phase_, phase);
    phase_.set_visible(!phase.empty());
    double fraction = s.ota_total ? double(s.ota_written) / s.ota_total : 0;
    progress_.set_visible(s.ota_phase == OtaPhase::Uploading);
    if (progress_.get_fraction() != fraction)
        progress_.set_fraction(fraction);
}

void AdapterView::update(const SessionSnapshot& s) {
    bool show = s.connected || upgrading(s);
    auto page = show ? "content" : "empty";
    if (stack_.get_visible_child_name() != page)
        stack_.set_visible_child(page);
    if (adapter_id_ != s.adapter.id || shown_alias_ != s.device_alias) {
        shown_alias_ = s.device_alias;
        alias_entry_.set_text(shown_alias_);
    }
    if (adapter_id_ != s.adapter.id) {
        adapter_id_ = s.adapter.id;
        selected_target_pid_ = 0;
        bytes_.clear();
        valid_ = false;
        reached_ = -1;
        image_.hide();
        bus_off_.set_active(false);
    }
    if (!show)
        return;
    auto& d = s.diag;
    auto& info = s.device_info;
    auto& c = s.capabilities;
    bool wisp = s.has_wisp_ext, link = wisp && (c.caps_flags & WISP_CAP_LINK_DIAG);
    bool demo = s.connected && session_.virtual_device(s.adapter.id);

    // Overview
    text(name_, s.adapter.kind == BackendKind::VirtualWispCanFd ? "Virtual WispCAN FD" : s.adapter.display_name);
    bool alias_ok = wisp && (c.caps_flags & WISP_CAP_ALIAS_STORE);
    alias_row_->set_visible(alias_ok);
    identify_.set_visible(alias_ok);
    alias_entry_.set_sensitive(!upgrading(s));
    save_alias_.set_sensitive(!upgrading(s));
    identify_.set_sensitive(!upgrading(s));
    fw_row_->set_visible(wisp);
    text(fw_, std::format("v{}.{}.{} · {}", c.fw_major, c.fw_minor, c.fw_patch,
                          info.img_confirmed ? "已确认" : "试运行中"));
    std::string uid;
    for (unsigned i = 0; wisp && i < info.uid.length; ++i)
        uid += std::format("{:02X}", info.uid.data[i]);
    if (uid.empty())
        uid = s.adapter.serial;
    uid_row_->set_visible(!uid.empty());
    text(uid_, uid);
    text(protocol_, s.is_wisp_native                         ? "WispNative · 512 B Bulk"
                    : s.has_wisp_ext                         ? "gs_usb + Wirelink 控制通道"
                    : s.adapter.kind == BackendKind::Slcan     ? "SLCAN 串口"
                    : s.adapter.kind == BackendKind::SocketCan ? "SocketCAN"
                                                               : "gs_usb");
    auto& cfg = s.config;
    if (s.adapter.kind == BackendKind::SocketCan)
        text(rate_, "由系统配置");
    else
        text(rate_, std::format("{} bit/s", rate_text(cfg.nominal_bitrate)) +
                        (cfg.nominal_sample_point ? std::format(" · {:g}%", cfg.nominal_sample_point * 100) : "") +
                        (cfg.fd ? std::format("  /  FD {} bit/s", rate_text(cfg.data_bitrate)) +
                                      (cfg.data_sample_point ? std::format(" · {:g}%", cfg.data_sample_point * 100) : "")
                                : "") +
                        (cfg.listen_only ? " · 只听" : "") + (cfg.loopback ? " · 回环" : ""));
    uptime_row_->set_visible(wisp);
    text(uptime_, std::format("{} · 复位 {} 次", duration(info.uptime_ms), info.reset_count));
    auto& b = s.sparkline.back();
    text(fps_, std::format("RX {:.0f} · TX {:.0f} fps", b.rx_fps, b.tx_fps));
    note_.set_visible(s.connected && !wisp);

    // Health
    text(state_, can_state_text(d.can_state));
    pill(state_, d.can_state == 3 ? "err" : d.can_state ? "warn" : "ok");
    text(errors_, std::format("TEC {} · REC {}", d.tx_err_cnt, d.rx_err_cnt));
    text(overruns_, link ? std::format("适配器 {} · 电脑 {}", d.rx_overruns, s.host_rx_drops)
                         : std::format("电脑 {}", s.host_rx_drops));
    tx_drops_row_->set_visible(d.has_tx_drops);
    text(tx_drops_, std::to_string(d.tx_drops));
    iso_row_->set_visible(link);
    text(iso_, d.iso_en_active ? "已供电" : "已关断");
    pill(iso_, d.iso_en_active ? "ok" : "warn");
    tdcv_row_->set_visible(d.has_tdcv);
    text(tdcv_, c.can_core_clk_hz ? std::format("{} · 约 {:.0f} ns", d.tdcv, d.tdcv * 1e9 / c.can_core_clk_hz)
                                  : std::to_string(d.tdcv));
    scheduler_row_->set_visible(link);
    text(scheduler_, std::format("已发送 {} · 失败 {}", d.sched_tx_ok, d.sched_tx_err));
    clock_row_->set_visible(s.is_wisp_native);
    text(clock_, s.clock_synced ? std::format("{:.1f} µs", s.clock_rms_us) : "尚未同步");
    sync_.set_sensitive(!upgrading(s));
    faults_.set_visible(demo);
    faults_.set_sensitive(!upgrading(s));

    // Firmware
    bool available = (wisp && (c.caps_flags & WISP_CAP_FW_OTA)) || s.ota_phase == OtaPhase::Rebooting ||
                     s.ota_phase == OtaPhase::Failed;
    firmware_.set_visible(available);
    bool idle = wisp && !upgrading(s) && !dialog_;
    trial_.set_visible(wisp && !info.img_confirmed && !s.ota_info.reboot_pending && !upgrading(s));
    confirm_.set_sensitive(idle && !s.ota_info.img_confirmed && !s.ota_info.reboot_pending);
    text(current_, wisp ? std::format("v{}.{}.{} · 镜像槽 {}", c.fw_major, c.fw_minor, c.fw_patch, info.active_slot)
                        : "—");
    bool switchable = wisp && !demo && s.adapter.vid == wisp_usb_vid &&
                      (s.is_wisp_native || s.adapter.pid == wisp_usb_pid) && (c.caps_flags & WISP_CAP_FW_OTA);
    if (auto* r = mode_.get_parent())
        r->set_visible(switchable);
    text(mode_value_, s.is_wisp_native ? "WispNative" : "gs_usb");
    auto target = s.is_wisp_native ? "切换到 gs_usb" : "切换到 WispNative";
    if (mode_switch_.get_label() != target)
        mode_switch_.set_label(target);
    mode_switch_.set_sensitive(idle && s.ota_info.img_confirmed && !s.ota_info.reboot_pending);
    generate_.set_visible(demo && wisp);
    choose_.set_sensitive(idle);
    generate_.set_sensitive(!upgrading(s) && !dialog_);
    notice_.set_visible(valid_ && (s.channel_started || active_slots(s)) && !upgrading(s));
    start_.set_sensitive(idle && valid_ && s.ota_info.img_confirmed && bytes_.size() <= s.ota_info.max_image_bytes);
    start_.set_tooltip_text(valid_ && !s.ota_info.img_confirmed ? "请先保留或回滚当前试运行的固件" : "");
    abort_.set_visible(s.ota_phase == OtaPhase::Uploading);
    abort_.set_sensitive(s.ota_phase == OtaPhase::Uploading);
    update_steps(s);
}
} // namespace canopy::ui
