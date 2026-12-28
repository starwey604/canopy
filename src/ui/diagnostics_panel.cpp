#include "canopy/ui/diagnostics_panel.h"
#include "canopy/ota_image.h"
#include "widgets.h"
#include "canopy/version.h"
#include <filesystem>
#include <cstdlib>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/window.h>
#include <gtkmm/filefilter.h>
#include <giomm/liststore.h>
#include <giomm/fileinputstream.h>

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
std::string phase_text(const SessionSnapshot& s) {
    switch (s.ota_phase) {
    case OtaPhase::Uploading:
        return std::format("上传中 ({} / {} B)", s.ota_written, s.ota_total);
    case OtaPhase::Rebooting:
        return "重启回连中…";
    case OtaPhase::Verified:
        return s.ota_info.img_confirmed ? "校验完成（已确认）" : "校验完成（待确认）";
    case OtaPhase::Aborted:
        return "已中止";
    case OtaPhase::Failed:
        return "失败 · " + s.banner;
    default:
        return "空闲";
    }
}
} // namespace
DiagnosticsPanel::DiagnosticsPanel(CanopySession& session, const std::function<void()>& close)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session) {
    add_css_class("canopy-drawer");
    add_css_class("canopy-surface");
    set_size_request(390, -1);
    auto& header = box();
    header.add_css_class("canopy-toolbar");
    header.append(icon("diag"));
    auto& title = label("诊断与 OTA", "canopy-heading");
    expand(title);
    header.append(title);
    auto& dismiss = *Gtk::make_managed<Gtk::Button>("×");
    dismiss.signal_clicked().connect(close);
    header.append(dismiss);
    append(header);
    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll.set_vexpand(true);
    append(scroll);
    auto& body = box(7, Gtk::Orientation::VERTICAL);
    body.set_margin(13);
    scroll.set_child(body);
    body.append(label("分层链路自诊断", "canopy-heading"));
    auto& hw = box(4, Gtk::Orientation::VERTICAL);
    auto& host = box(4, Gtk::Orientation::VERTICAL);
    auto row = [](Gtk::Box& section, const char* name, Gtk::Label& value, const char* name2 = nullptr,
                  Gtk::Label* value2 = nullptr) {
        auto& fields = box(16);
        fields.set_homogeneous(true);
        auto field = [&](const char* key, Gtk::Label& reading) {
            auto& pair = box(5);
            auto& l = label(key, "canopy-muted");
            l.set_hexpand(true);
            pair.append(l);
            pair.append(reading);
            fields.append(pair);
        };
        field(name, value);
        if (value2)
            field(name2, *value2);
        section.append(fields);
    };
    hw.append(label("硬件与总线层 · GetLinkDiag", "canopy-section"));
    row(hw, "CAN 状态", state_, "TEC / REC", &tec_);
    row(hw, "ISO_EN 隔离供电", iso_, "MCU RX 溢出", &overruns_);
    row(hw, "TDCV", tdcv_, "TX 丢帧", &tx_drops_);
    row(hw, "MCU 调度  tx_ok / tx_err", scheduler_);
    host.append(label("适配器与主机层", "canopy-section"));
    row(host, "固件版本", fw_, "Active Slot", &slot_);
    uid_.add_css_class("canopy-mono");
    row(host, "UID", uid_);
    row(host, "img_confirmed", confirmed_, "复位次数", &resets_);
    row(host, "运行时间", uptime_, "主机丢帧", &drops_);
    row(host, "主机 RX/TX fps", fps_);
    auto& clock_row = box();
    auto& clock_title = label("时钟同步", "canopy-muted");
    expand(clock_title);
    clock_row.append(clock_title);
    clock_row.append(clock_);
    clock_row.append(sync_);
    host.append(clock_row);
    sync_.signal_clicked().connect([this] { session_.sync_device_clock(); });
    auto& controls = box(4);
    alias_entry_.set_placeholder_text("设备别名");
    alias_entry_.set_width_chars(9);
    alias_entry_.set_hexpand(true);
    controls.append(alias_entry_);
    controls.append(save_alias_);
    controls.append(identify_);
    host.append(controls);
    save_alias_.signal_clicked().connect(
        [this] { session_.set_device_alias(alias_entry_.get_text().raw()); });
    identify_.signal_clicked().connect([this] { session_.identify_device(); });
    body.append(hw);
    body.append(host);
#if CANOPY_HAS_VIRTUAL_BACKEND
    faults_.append(label("虚拟故障注入", "canopy-section"));
    auto& inject = box(4);
    auto& overflow = *Gtk::make_managed<Gtk::Button>("注入 RX 溢出 (+5)");
    auto& reconnect = *Gtk::make_managed<Gtk::Button>("模拟断连/重连");
    inject.append(bus_off_);
    inject.append(overflow);
    inject.append(reconnect);
    faults_.append(inject);
    body.append(faults_);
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
#endif
    auto& heading = label("一体化 MCUboot OTA", "canopy-heading");
    heading.set_margin_top(6);
    body.append(heading);
    unsupported_.add_css_class("canopy-banner-info");
    body.append(unsupported_);
    auto& selection = box();
    selection.append(choose_);
    selection.append(generate_);
    ota_.append(selection);
    ota_.append(mode_switch_);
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
    image_.add_css_class("canopy-banner-info");
    image_.set_xalign(0);
    image_.set_ellipsize(Pango::EllipsizeMode::MIDDLE);
    image_.set_visible(false);
    ota_.append(image_);
    notice_.add_css_class("canopy-banner-warn");
    ota_.append(notice_);
    phase_.set_xalign(0);
    phase_.set_wrap(true);
    phase_.set_max_width_chars(36);
    ota_.append(phase_);
    ota_.append(progress_);
    auto& actions = box(6);
    start_.add_css_class("canopy-primary");
    start_.set_hexpand(true);
    actions.append(start_);
    actions.append(abort_);
    actions.append(confirm_);
    ota_.append(actions);
    body.append(ota_);
    choose_.signal_clicked().connect([this] { choose(); });
#if CANOPY_HAS_VIRTUAL_BACKEND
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
        inspect("Virtual WispCAN · " + version_text(v) + ".bin",
                build_synthetic_mcuboot_image(v.major, v.minor, v.revision, v.build_num + 1, 32768));
    });
#endif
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
void DiagnosticsPanel::choose(uint16_t target) {
    auto* parent = dynamic_cast<Gtk::Window*>(get_root());
    if (!parent || dialog_)
        return;
    dialog_ = Gtk::FileDialog::create();
    dialog_->set_title("选择 MCUboot 固件");
    auto filters = Gio::ListStore<Gtk::FileFilter>::create();
    auto filter = Gtk::FileFilter::create();
    filter->add_suffix("bin");
    filters->append(filter);
    dialog_->set_filters(filters);
    dialog_->open(*parent, sigc::bind(sigc::mem_fun(*this, &DiagnosticsPanel::selected), target,
                                      session_.snapshot().capture_epoch));
}
void DiagnosticsPanel::selected(const Glib::RefPtr<Gio::AsyncResult>& result, uint16_t target,
                                uint64_t epoch) {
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
void DiagnosticsPanel::load(const Glib::RefPtr<Gio::File>& file, uint16_t target) {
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
void DiagnosticsPanel::inspect(const std::string& name, std::vector<uint8_t> bytes) {
    bytes_ = std::move(bytes);
    auto header = parse_mcuboot_image(bytes_);
    valid_ = header.has_value();
    auto info = std::format("{}\nMCUboot Header Magic · {}    {}\n{} / 90,112 B    CRC-32  {}", name,
                            valid_ ? "有效" : "无效", header ? version_text(header->ih_ver) : "—",
                            bytes_.size() > max_image_size ? "超限" : std::to_string(bytes_.size()),
                            valid_ ? std::format("0x{:08X}", crc32_ieee(bytes_)) : "—");
    text(image_, info);
    image_.show();
    style(image_, "canopy-banner-warn", !valid_);
    update(session_.snapshot());
}
void DiagnosticsPanel::update(const SessionSnapshot& s) {
    if (adapter_id_ != s.adapter.id || shown_alias_ != s.device_alias) {
        shown_alias_ = s.device_alias;
        alias_entry_.set_text(shown_alias_);
    }
    if (adapter_id_ != s.adapter.id) {
        adapter_id_ = s.adapter.id;
        selected_target_pid_ = 0;
        bytes_.clear();
        valid_ = false;
        image_.hide();
        bus_off_.set_active(false);
    }
    auto& d = s.diag;
    auto& info = s.device_info;
    bool wisp = s.has_wisp_ext, link = wisp && (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG);
    const char* states[] = {"正常", "告警", "被动错误", "Bus-Off", "已停止"};
    text(state_, !s.connected ? "离线" : d.can_state < 5 ? states[d.can_state] : "未知");
    pill(state_, !s.connected ? "idle" : d.can_state == 3 ? "err" : d.can_state ? "warn" : "ok");
    text(tec_, s.connected ? std::format("{} / {}", d.tx_err_cnt, d.rx_err_cnt) : "—");
    text(iso_, !link ? "—" : d.iso_en_active ? "已开启" : "已关断");
    pill(iso_, !link ? "idle" : d.iso_en_active ? "ok" : "warn");
    text(overruns_, link ? std::to_string(d.rx_overruns) : "—");
    text(scheduler_, link ? std::format("{} / {}", d.sched_tx_ok, d.sched_tx_err) : "—");
    auto& c = s.capabilities;
    text(tdcv_, !d.has_tdcv         ? "—"
                : c.can_core_clk_hz ? std::format("{} (~{:.0f} ns)", d.tdcv, d.tdcv * 1e9 / c.can_core_clk_hz)
                                    : std::to_string(d.tdcv));
    text(tx_drops_, d.has_tx_drops ? std::to_string(d.tx_drops) : "—");
    text(clock_, s.clock_synced ? std::format("RMS {:.1f} µs", s.clock_rms_us) : "—");
    sync_.set_visible(s.is_wisp_native);
    sync_.set_sensitive(!upgrading(s));
    bool controls = wisp && !upgrading(s) && (c.caps_flags & WISP_CAP_ALIAS_STORE);
    alias_entry_.set_sensitive(controls);
    save_alias_.set_sensitive(controls);
    identify_.set_sensitive(controls);
    text(fw_, wisp ? std::format("v{}.{}.{}", c.fw_major, c.fw_minor, c.fw_patch) : "—");
    std::string uid;
    if (wisp)
        for (unsigned i = 0; i < info.uid.length; ++i)
            uid += std::format("{:02X}", info.uid.data[i]);
    text(uid_, uid.empty() ? "—" : uid);
    text(slot_, wisp ? std::to_string(info.active_slot) : "—");
    text(confirmed_, !wisp ? "—" : info.img_confirmed ? "已确认" : "待确认");
    text(uptime_, wisp ? std::format("{} s", info.uptime_ms / 1000) : "—");
    text(resets_, wisp ? std::to_string(info.reset_count) : "—");
    auto& b = s.sparkline.back();
    text(fps_, s.connected ? std::format("{:.0f} / {:.0f}", b.rx_fps, b.tx_fps) : "—");
    text(drops_, std::to_string(s.host_rx_drops));
    bool demo = s.connected && session_.virtual_device(s.adapter.id);
    faults_.set_visible(demo);
    faults_.set_sensitive(!upgrading(s));
    bool available = (wisp && (c.caps_flags & WISP_CAP_FW_OTA)) || s.ota_phase == OtaPhase::Rebooting ||
                     s.ota_phase == OtaPhase::Failed;
    unsupported_.set_visible(!available);
    ota_.set_visible(available);
    generate_.set_visible(demo && wisp);
    choose_.set_sensitive(wisp && !upgrading(s) && !dialog_);
    generate_.set_sensitive(!upgrading(s) && !dialog_);
    notice_.set_visible(s.channel_started || active_slots(s));
    text(phase_, phase_text(s));
    double fraction = s.ota_total ? double(s.ota_written) / s.ota_total : 0;
    if (progress_.get_fraction() != fraction)
        progress_.set_fraction(fraction);
    bool idle = wisp && !upgrading(s) && !dialog_;
    mode_switch_.set_visible(wisp && !demo && s.adapter.vid == wisp_usb_vid &&
                             (s.is_wisp_native || s.adapter.pid == wisp_usb_pid) &&
                             (c.caps_flags & WISP_CAP_FW_OTA));
    auto target = s.is_wisp_native ? "切换至 gs_usb 固件" : "切换至 WispNative 固件";
    if (mode_switch_.get_label() != target)
        mode_switch_.set_label(target);
    mode_switch_.set_sensitive(idle && s.ota_info.img_confirmed && !s.ota_info.reboot_pending);
    start_.set_sensitive(idle && valid_ && s.ota_info.img_confirmed &&
                         bytes_.size() <= s.ota_info.max_image_bytes);
    abort_.set_sensitive(s.ota_phase == OtaPhase::Uploading);
    confirm_.set_sensitive(idle && !s.ota_info.img_confirmed && !s.ota_info.reboot_pending);
}
} // namespace canopy::ui
