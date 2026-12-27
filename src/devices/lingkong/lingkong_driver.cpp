#include "canopy/devices/lingkong.h"
#include "canopy/devices/damiao.h"
#include <algorithm>
#include <format>
#include <numbers>

namespace canopy {
namespace {
using Mode = LingKongControlMode;
using Series = LingKongSeries;
using Protocol = LingKongProtocol;
using Status = lk::Status;
using Maintenance = LingKongMaintenance;
constexpr double turn = 2 * std::numbers::pi;
double wrap(double v) {
    v = std::fmod(v, turn);
    return v < 0 ? v + turn : v;
}
uint32_t tx_id(const LingKongBindConfig& b) {
    return 0x140 + b.node_id;
}
uint32_t rx_id(const LingKongBindConfig& b) {
    return tx_id(b) + (b.different_ack_id ? 0x40 : 0);
}
bool valid(const LingKongConfig& c) {
    return c.control_period_us >= 1000 && c.control_period_us <= 50000 && c.encoder_cpr >= 2 &&
           c.encoder_cpr <= 65536 &&
           (!c.manual_gear_ratio || (*c.manual_gear_ratio >= 1. / 65535 && *c.manual_gear_ratio <= 65535)) &&
           c.kt_nm_per_a >= 0 && std::isfinite(c.kt_nm_per_a) && c.soft_limit_lsb > 0 &&
           c.soft_limit_lsb <= 2048;
}
bool summary(const CanFrame& f, std::string& out) {
    auto op = f.data[0];
    if (!lk::valid_frame(f) || !lk::known_command(op))
        return false;
    out.clear();
    auto dst = std::back_inserter(out);
    std::format_to(dst, "LingKong #{} · 0x{:02X} {}", f.id & 63, op, lk::command_name(op));
    if (f.source == FrameSource::Rx) {
        if (lk::state2_command(op)) {
            auto r = lk::state2(f);
            std::format_to(dst, " · {} LSB · {} °/s · {} °C", r.output, r.speed_dps, r.temperature);
        } else if (op == 0x92)
            std::format_to(dst, " · {} × 0.01°", lk::multi_angle(f));
        else if (op == 0x9a || op == 0x9b)
            std::format_to(dst, " · {} cV · {} °C", lk::u16(f, 2), int8_t(f.data[1]));
    }
    return true;
}
} // namespace

std::string lingkong_binding_error(std::span<const DeviceInstanceSnapshot> devices,
                                   const LingKongBindConfig& b, uint64_t skip) {
    if (!b.node_id || b.node_id > (b.protocol_pref == Protocol::V236 ? 32 : 63))
        return "节点 ID 超出协议范围";
    if (b.series > Series::Ms || b.protocol_pref > Protocol::V240 || !valid(b.config))
        return "无效的翎控配置";
    auto tx = tx_id(b), rx = rx_id(b);
    for (auto& d : devices) {
        if (skip && d.instance_id == skip)
            continue;
        for (auto claim : d.claimed_tx_slots)
            if (slots_overlap(claim, {tx, 0, 8}))
                return std::format("TX 0x{:03X} 已由 {} 占用", tx, d.name);
        if (std::ranges::contains(d.claimed_rx_ids, rx))
            return std::format("RX 0x{:03X} 已由 {} 占用", rx, d.name);
        if (d.family_id == "damiao" && d.state) {
            auto dm = std::static_pointer_cast<const DamiaoState>(d.state);
            if (dm->rx_id == rx)
                return std::format("与 {} 的反馈 ID 冲突", d.name);
            for (auto a : dm->pending_addresses)
                if (a.claims(tx) || (a.esc && a.mst == rx))
                    return std::format("与 {} 的新地址冲突", d.name);
        }
    }
    return {};
}

namespace {
class LingKongDriver final : public IDeviceDriver {
    std::string name_;
    LingKongState s_;
    TxSlotClaim tx_;
    uint32_t rx_;
    std::shared_ptr<TelemetryStream> stream_;
    bool online_{true}, off_pending_{}, syncing_{}, sync_failed_{};
    double period_elapsed_{}, angle_elapsed_{}, state_elapsed_{}, wait_{}, correction_{};
    // One batch at a time: at most 68 parameters + 29 product blocks + brake query.
    std::array<CanFrame, 100> queue_{};
    std::array<std::array<uint8_t, 40>, 2> names_{};
    size_t head_{};
    unsigned attempts_{};

    Protocol protocol() const { return s_.detected_protocol; }
    bool ms() const { return s_.binding.series == Series::Ms; }
    double scale() const { return ms() ? 1 : s_.i_scale_a_per_lsb; }
    double dps() const { return 360 * s_.gear_ratio / turn; }
    CanFrame address(CanFrame f) const {
        f.id = tx_.can_id;
        f.extended = s_.binding.extended;
        return f;
    }
    CanFrame request(uint8_t op, uint8_t selector = 0) const {
        return address(lk::request(op, protocol(), selector));
    }
    void ratio() {
        double gear = s_.binding.series == Series::Mg ? 10 : 1;
        if (protocol() == Protocol::V240 && s_.params[0xbe].raw && s_.params[0xbf].raw)
            gear = double(s_.params[0xbe].raw) / s_.params[0xbf].raw;
        auto old = s_.gear_ratio;
        s_.gear_ratio = s_.binding.config.manual_gear_ratio.value_or(gear);
        s_.position *= old / s_.gear_ratio;
        s_.velocity *= old / s_.gear_ratio;
    }
    void push(CanFrame f) { queue_.at(head_ + s_.pending++) = address(f); }
    void pop() {
        ++head_;
        if (!--s_.pending) {
            head_ = 0;
            if (syncing_)
                s_.synced = !sync_failed_;
            syncing_ = false;
        }
        attempts_ = 0;
        wait_ = 0;
    }
    void cancel() {
        syncing_ = false;
        head_ = s_.pending = attempts_ = 0;
        wait_ = 0;
    }
    void read(uint16_t id) { push(lk::param(protocol(), {id}, false)); }
    void sync(Protocol p) {
        s_.detected_protocol = p;
        s_.synced = false;
        sync_failed_ = false;
        syncing_ = true;
        if (p == Protocol::Auto) {
            push(lk::param(Protocol::V240, {0xe042}, false));
            return;
        }
        if (p == Protocol::V240) {
            if (s_.binding.protocol_pref == Protocol::V240)
                read(0xe042);
            for (auto id : {0xa4, 0xbe, 0xbf, 0x50, 0x1f, 0xe040, 0xe041})
                read(id);
            for (int base : {0xe010, 0xe020})
                for (int i = 0; i < 10; ++i)
                    read(base + i);
        }
        push(request(0x9a));
        push(request(0x92));
        for (auto sel : lk::selectors)
            push(lk::runtime({sel}, false));
    }
    void start() {
        s_.params = {};
        s_.runtime = {};
        names_ = {};
        s_.driver_name.clear();
        s_.motor_name.clear();
        s_.chip_id = {};
        s_.hw_version = s_.motor_version = s_.fw_version = s_.device_type = 0;
        s_.brake_supported = s_.brake_released = s_.spin_direction = false;
        s_.anchored = s_.measured = false;
        s_.state1 = {};
        s_.state2 = {};
        s_.state3 = {};
        s_.encoder = {};
        s_.calibration = {};
        s_.position = s_.velocity = s_.output = s_.torque_nm = correction_ = 0;
        s_.multi_angle_001deg = s_.single_angle_001deg = 0;
        s_.i_scale_a_per_lsb = (s_.binding.series == Series::Mg ? 66. : 33.) / 4096;
        ratio();
        sync(s_.binding.protocol_pref);
    }
    void store(const lk::Param& v, const CanFrame& f) {
        if (v.id < 256)
            s_.params[v.id] = v;
        if (protocol() != Protocol::V240)
            return;
        if (v.id == 0xa4 && v.value() > 0 && std::isfinite(v.value()))
            s_.i_scale_a_per_lsb = v.value();
        if (v.id == 0xbe || v.id == 0xbf)
            ratio();
        if (v.id == 0x50) {
            s_.brake_supported = v.raw == 2;
            if (s_.brake_supported)
                push(request(0x8c, 0x10));
        }
        if (v.id == 0x1f)
            s_.spin_direction = v.raw;
        if (v.id == 0xe000)
            s_.device_type = v.raw;
        if (v.id == 0xe040)
            s_.hw_version = v.raw;
        if (v.id == 0xe041)
            s_.motor_version = v.raw;
        if (v.id == 0xe042)
            s_.fw_version = v.raw;
        if (v.id >= 0xe030 && v.id <= 0xe034)
            std::copy_n(f.data.begin() + 4, 4, s_.chip_id.begin() + 4 * (v.id - 0xe030));
        if (v.id >= 0xe010 && v.id <= 0xe029) {
            auto& name = v.id < 0xe020 ? s_.driver_name : s_.motor_name;
            auto& bytes = names_[v.id >= 0xe020];
            std::copy_n(f.data.begin() + 4, 4, bytes.begin() + 4 * (v.id & 15));
            name.clear();
            for (auto ch : bytes) {
                if (!ch)
                    break;
                name += ch >= 32 && ch < 127 ? char(ch) : '?';
            }
        }
    }
    void idle(std::string_view reason) {
        s_.enabled = s_.verified = false;
        s_.output_target = s_.speed_target_rad_s = 0;
        s_.disarmed_reason = reason;
        period_elapsed_ = 0;
    }
    void protect(std::string_view reason) {
        idle(reason);
        off_pending_ = true; // RX has no TxBusContext: send before anything else in tick.
    }
    void power(const CanFrame& f) {
        s_.state1 = lk::state1(f, protocol());
        auto mask = s_.state1.errors;
        s_.faulted = mask || s_.state1.state == lk::MotorState::Error;
        s_.fault_text.clear();
        for (unsigned i = 0; i < 12; ++i)
            if (mask & (1 << i)) {
                if (!s_.fault_text.empty())
                    s_.fault_text += " / ";
                s_.fault_text += lk::fault_name(protocol(), i);
            }
        if (s_.faulted && s_.fault_text.empty())
            s_.fault_text = "电机错误";
        if (!enabled())
            return;
        if (faulted())
            protect("电机故障已保护");
        else if (s_.state1.state != lk::MotorState::On)
            protect("电机未开启");
        else
            s_.verified = true;
    }
    void feedback(const CanFrame& f) {
        auto r = lk::state2(f);
        auto cpr = int(s_.binding.config.encoder_cpr);
        if (!s_.measured && !s_.anchored)
            s_.position = r.encoder * turn / cpr / (protocol() == Protocol::V236 ? s_.gear_ratio : 1.);
        if (s_.measured) {
            int delta = (int(r.encoder) - s_.state2.encoder) % cpr;
            if (delta > cpr / 2)
                delta -= cpr;
            if (delta < -cpr / 2)
                delta += cpr;
            // V2.40 reports the normalized module encoder. Legacy counts are rotor counts.
            double span = protocol() == Protocol::V236 ? turn / s_.gear_ratio : turn;
            s_.position += delta * span / cpr + correction_ * .25;
            correction_ *= .75;
        }
        s_.measured = true;
        s_.state2 = r;
        s_.velocity = r.speed_dps / dps();
        s_.output = r.output * scale();
        s_.torque_nm = ms() ? 0 : s_.output * s_.binding.config.kt_nm_per_a * s_.gear_ratio;
        TelemetrySample t{.timestamp_us = telemetry_now_us()};
        t.mode = uint8_t(s_.mode);
        t.flags = (enabled() ? kTelemetryEnabled : 0) | (faulted() ? kTelemetryFaulted : 0);
        t.set(0, s_.position);
        if (s_.mode == Mode::MultiPos)
            t.set(1, s_.multi_pos_target_rad);
        if (s_.mode == Mode::SinglePos)
            t.set(1, s_.single_pos_target_rad);
        t.set(2, s_.velocity);
        if (s_.mode == Mode::Speed)
            t.set(3, s_.speed_target_rad_s);
        t.set(4, s_.output);
        if (s_.mode == Mode::TorqueOrPower)
            t.set(5, s_.output_target);
        t.set(6, s_.state1.voltage);
        t.set(7, r.temperature);
        stream_->push(t);
    }
    void anchor(int64_t raw) {
        s_.multi_angle_001deg = raw;
        double exact = raw / (100 * dps());
        correction_ = exact - s_.position;
        if (!s_.anchored || !s_.measured || std::abs(correction_) > .05) {
            s_.position = exact;
            correction_ = 0;
        }
        s_.anchored = true;
    }
    // Only a reply to the outstanding selector/ID can advance the queue.
    bool acknowledge(const CanFrame& f) {
        if (!s_.pending || !attempts_)
            return false;
        auto& q = queue_[head_];
        auto op = f.data[0];
        if (q.data[0] != op)
            return false;
        auto status = Status::Ok;
        if (protocol() == Protocol::Auto) {
            if (f.data[1] != 3 || lk::u16(f, 2) != 0xe042)
                return false;
            pop();
            sync(Protocol::V240);
            store(lk::decode_param(f, protocol()), f);
            return true;
        }
        if (op == 0x40 || op == 0x42 || op == 0x44) {
            auto v = lk::decode_param(f, protocol());
            status = v.status;
            if (op == 0x44) {
                if (protocol() == Protocol::V240 && status == Status::Ok &&
                    !std::equal(f.data.begin(), f.data.begin() + 8, q.data.begin()))
                    return false;
                if (protocol() == Protocol::V236 && f.data[1] != 5)
                    return false;
            } else {
                auto expected = lk::decode_param(q, protocol());
                if (v.id != expected.id || (status == Status::Ok && v.type != expected.type))
                    return false;
                if (status == Status::Ok) {
                    store(v, f);
                    if (op == 0x42 && (v.raw != expected.raw || v.pid != expected.pid))
                        status = Status::Failed;
                }
            }
        } else if (op == 0xc0 || op == 0xc1) {
            if (f.data[1] != q.data[1])
                return false;
            s_.runtime[f.data[1]] = lk::decode_runtime(f);
        } else if (op == 0x18 || op == 0x1b || op == 0x20) {
            s_.calibrating = false;
            s_.calibration = lk::calibration(f, protocol());
            if (!s_.calibration.done)
                status = s_.calibration.busy ? Status::Busy : Status::Failed;
        } else if (op == 0x90) {
            if (f.data[1] != q.data[1])
                return false;
            auto enc = lk::encoder(f, protocol());
            if (protocol() == Protocol::V236)
                s_.encoder = enc;
            else if (f.data[1])
                s_.encoder.raw = enc.raw;
            else
                s_.encoder.corrected = enc.corrected;
        } else if (op == 0x19)
            s_.encoder.offset = lk::u32(f, 4);
        else if (op == 0x93 || op == 0x95) {
            s_.anchored = s_.measured = false;
            anchor(0);
        } else if (op == 0x48 || op == 0x4a) {
            if (!std::all_of(f.data.begin() + 1, f.data.begin() + 8, [](auto b) { return b == 0; }))
                return false;
            s_.params = {};
            sync(protocol());
        }
        s_.last_command = op;
        s_.last_status = status;
        if (status != Status::Ok)
            sync_failed_ = true;
        pop();
        return true;
    }
    void service(double dt, TxBusContext& bus) {
        auto& f = queue_[head_];
        uint8_t op = f.data[0];
        bool probe = protocol() == Protocol::Auto;
        if (attempts_) {
            wait_ += dt;
            if (wait_ + 1e-9 < (s_.calibrating ? 15. : probe ? .08 : .1))
                return;
            if (s_.calibrating || attempts_ == 3) {
                s_.calibrating = false;
                sync_failed_ = true;
                s_.last_command = op;
                s_.last_status = Status::Timeout;
                pop();
                if (probe)
                    sync(Protocol::V236);
                if (op == 0x9a && enabled())
                    disarm("开启确认超时", true, bus);
                return;
            }
        }
        if (!bus.send_immediate(f))
            throw std::runtime_error("LingKong TX failed");
        ++attempts_;
        wait_ = 0;
        s_.calibrating = op == 0x18 || op == 0x1b;
        if (op == 7) {
            pop();
            s_.rebooting = true;
            s_.synced = false;
            s_.last_command = 7;
            s_.last_status = Status::Ok;
        }
    }
    int max_speed(double rad_s) const {
        return rad_s == 0 ? 0 : int(std::round(std::clamp(rad_s * dps(), 1., 65535.)));
    }
    int32_t signed_target(double v) const {
        return int32_t(std::round(std::clamp(v * dps() * 100, double(INT32_MIN), double(INT32_MAX))));
    }
    int raw_output(double v) const {
        double cap = ms() ? 850 : s_.binding.config.soft_limit_lsb;
        return int(std::round(std::clamp(v / scale(), -cap, cap)));
    }
    CanFrame control() const {
        auto limit = max_speed(s_.max_speed_rad_s);
        switch (s_.mode) {
        case Mode::TorqueOrPower:
            return lk::motion(ms() ? 0xa0 : 0xa1, raw_output(s_.output_target));
        case Mode::Speed:
            return lk::motion(0xa2, signed_target(s_.speed_target_rad_s), raw_output(s_.output_limit));
        case Mode::MultiPos:
            return lk::motion(limit ? 0xa4 : 0xa3, signed_target(s_.multi_pos_target_rad), limit);
        case Mode::SinglePos: {
            auto raw = std::round(s_.single_pos_target_rad * dps() * 100);
            return lk::motion(limit ? 0xa6 : 0xa5, std::min(raw, std::ceil(36000 * s_.gear_ratio) - 1), limit,
                              s_.direction);
        }
        case Mode::Increment:
            return lk::request(0x9c);
        }
        return lk::request(0x9c);
    }
    void prime() {
        s_.multi_pos_target_rad = s_.position;
        s_.single_pos_target_rad = wrap(s_.position);
        s_.output_target = s_.speed_target_rad_s = s_.output_limit = s_.max_speed_rad_s = 0;
        s_.direction = 0;
    }
    bool enqueue(const LingKongCommand& cmd) {
        if (s_.pending || enabled() || protocol() == Protocol::Auto)
            return false;
        if (std::holds_alternative<LingKongSyncEssentials>(cmd))
            sync(protocol());
        else if (std::holds_alternative<LingKongClearFaults>(cmd))
            push(request(0x9b));
        else if (std::holds_alternative<LingKongSaveFlash>(cmd))
            push(request(0x44));
        else if (std::holds_alternative<LingKongReadAllParams>(cmd)) {
            for (auto& m : lk::parameters(protocol()))
                read(m.id);
            if (protocol() == Protocol::V240)
                for (auto& m : lk::product_info())
                    read(m.id);
        } else if (auto p = std::get_if<LingKongReadParam>(&cmd)) {
            if (!lk::parameter(protocol(), p->id))
                return false;
            read(p->id);
        } else if (auto p = std::get_if<LingKongWriteParam>(&cmd)) {
            auto m = lk::parameter(protocol(), p->id);
            if (!m || !m->writable)
                return false;
            lk::Param v{p->id, p->raw, p->pid, m->type};
            if (!v.in_range(*m, ms()))
                return false;
            push(lk::param(protocol(), v, true));
        } else if (auto p = std::get_if<LingKongReadRuntime>(&cmd)) {
            if (!std::ranges::contains(lk::selectors, p->selector))
                return false;
            push(lk::runtime({p->selector}, false));
        } else if (auto p = std::get_if<LingKongWriteRuntime>(&cmd)) {
            auto v = p->value;
            if (!std::ranges::contains(lk::selectors, v.selector) ||
                (v.selector == 30 && (v.limit < INT16_MIN || v.limit > INT16_MAX)))
                return false;
            push(lk::runtime(v, true));
        } else if (auto p = std::get_if<LingKongReadEncoder>(&cmd)) {
            if (p->selector > 1 || (protocol() == Protocol::V236 && p->selector))
                return false;
            push(request(0x90, p->selector));
        } else if (auto p = std::get_if<Maintenance>(&cmd)) {
            switch (*p) {
            case Maintenance::Linearize:
            case Maintenance::Realign:
            case Maintenance::ResetSettings:
            case Maintenance::ResetEncoder:
                if (protocol() != Protocol::V240)
                    return false;
                break;
            case Maintenance::ReadPhases:
                if (ms())
                    return false;
                break;
            case Maintenance::Reboot:
            case Maintenance::Align:
            case Maintenance::SaveZero:
            case Maintenance::ClearTurns:
            case Maintenance::ReadSingle:
            case Maintenance::RamZero:
                break;
            default:
                return false;
            }
            if (faulted() && (*p == Maintenance::Align || *p == Maintenance::Linearize))
                return false;
            push(request(uint8_t(*p)));
        } else
            return false;
        return true;
    }

public:
    LingKongDriver(std::string name, LingKongBindConfig b)
        : name_(std::move(name)), tx_{tx_id(b), 0, 8}, rx_(rx_id(b)) {
        if (auto err = lingkong_binding_error({}, b); !err.empty())
            throw std::invalid_argument(err);
        s_.binding = b;
        s_.driver_name.reserve(40);
        s_.motor_name.reserve(40);
        s_.fault_text.reserve(256);
        s_.disarmed_reason.reserve(128);
        auto channels = kLingKongTelemetryChannels;
        if (ms()) {
            channels[4].label = "功率";
            channels[5].label = "目标功率";
            for (int i : {4, 5}) {
                channels[i].unit = "Power";
                channels[i].group = TelemetryGroup::Other;
            }
        }
        stream_ = std::make_shared<TelemetryStream>(channels);
        start();
    }
    std::string_view family_id() const noexcept override { return "lingkong"; }
    std::string_view name() const noexcept override { return name_; }
    std::string_view model() const noexcept override {
        if (!s_.motor_name.empty())
            return s_.motor_name;
        return ms() ? "MS" : s_.binding.series == Series::Mg ? "MG" : "MF/MHF";
    }
    std::string binding_summary() const override {
        return std::format("#{} · TX 0x{:03X} / RX 0x{:03X}", s_.binding.node_id, tx_.can_id, rx_);
    }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&tx_, 1}; }
    std::span<const uint32_t> claimed_rx_ids() const noexcept override { return {&rx_, 1}; }
    bool enabled() const noexcept override { return s_.enabled; }
    bool faulted() const noexcept override { return s_.faulted; }
    std::string_view disarmed_reason() const noexcept override { return s_.disarmed_reason; }
    std::string_view fault_text() const noexcept override { return s_.fault_text; }
    std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept override { return stream_; }
    std::shared_ptr<const void> snapshot() const override {
        return std::make_shared<const LingKongState>(s_);
    }
    uint32_t desired_tick_us() const noexcept override {
        if (!online_)
            return 0;
        return enabled() || s_.pending || off_pending_ ? s_.binding.config.control_period_us : 20000;
    }
    bool on_rx_frame(const CanFrame& f, std::string& out) override {
        if (!online_ || f.source != FrameSource::Rx || f.id != rx_ || f.extended != s_.binding.extended ||
            !lk::valid_frame(f) || !lk::known_command(f.data[0]))
            return false;
        auto op = f.data[0];
        if (op == 0x9d && ms())
            return false;
        if (op == 0x8c && f.data[1] > 1)
            return false;
        if ((op == 0x9a || op == 0x9b) && protocol() == Protocol::V236 && f.data[6] != 0 && f.data[6] != 0x10)
            return false;
        if (protocol() != Protocol::Auto) {
            if (op == 0x9a || op == 0x9b)
                power(f);
            else if (lk::state2_command(op))
                feedback(f);
            else if (op == 0x92)
                anchor(lk::multi_angle(f));
            else if (op == 0x94)
                s_.single_angle_001deg = lk::u32(f, 4);
            else if (op == 0x9d)
                s_.state3 = lk::state3(f);
            else if (op == 0x8c && f.data[1] <= 1) {
                s_.brake_released = f.data[1];
                s_.brake_supported = true;
            }
        }
        acknowledge(f);
        return summary(f, out);
    }
    void tick(double dt, TxBusContext& bus) override {
        if (!online_)
            return;
        if (s_.rebooting) {
            wait_ += dt;
            if (wait_ >= .5) {
                s_.rebooting = false;
                start();
            }
            return;
        }
        if (off_pending_) {
            disarm("电机保护", true, bus);
            return;
        }
        if (s_.pending) {
            // Only brake commands can run alongside verified motion.
            bool concurrent = enabled() && s_.verified && queue_[head_].data[0] == 0x8c;
            service(dt, bus);
            if (!concurrent)
                return;
        }
        period_elapsed_ += dt;
        angle_elapsed_ += dt;
        state_elapsed_ += dt;
        double period = desired_tick_us() * 1e-6;
        if (period_elapsed_ + 1e-9 < period)
            return;
        period_elapsed_ = std::clamp(period_elapsed_ - period, 0., period * .9);
        auto send = [&](CanFrame f) {
            if (!bus.send_immediate(address(f)))
                throw std::runtime_error("LingKong TX failed");
        };
        send(enabled() && s_.verified ? control() : request(0x9c));
        if (angle_elapsed_ >= .099999) {
            send(request(0x92));
            angle_elapsed_ = 0;
        }
        if (state_elapsed_ >= .199999) {
            send(request(0x9a));
            state_elapsed_ = 0;
        }
    }
    bool set_enabled(bool on, TxBusContext& bus) override {
        if (!online_ || s_.calibrating || s_.rebooting)
            return false;
        if (!on) {
            disarm("已失能", true, bus);
            return true;
        }
        if (faulted() || off_pending_ || s_.pending || !s_.anchored || protocol() == Protocol::Auto)
            return false;
        if (enabled())
            return true;
        if (!bus.send_immediate(request(0x88)))
            return false;
        prime();
        s_.enabled = true;
        s_.verified = false;
        s_.disarmed_reason.clear();
        period_elapsed_ = 0;
        push(request(0x9a));
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& bus) override {
        bool emit = force || enabled() || off_pending_;
        if (s_.calibrating || s_.rebooting)
            return;
        // Do not strand Auto detection or lose the first position anchor on an early stop.
        if (!syncing_)
            cancel();
        if (!off_pending_)
            idle(reason);
        off_pending_ = false;
        if (online_ && emit && !bus.send_immediate(request(0x80)))
            throw std::runtime_error("LingKong disable failed");
    }
    void on_disconnect() override {
        cancel();
        online_ = off_pending_ = s_.calibrating = s_.rebooting = s_.synced = false;
        idle("断连已自动失能");
    }
    void on_reconnect() override {
        on_disconnect();
        online_ = true;
        stream_->clear();
        start();
    }
    bool apply_command(const std::any& a, TxBusContext& bus) override {
        auto c = std::any_cast<LingKongCommand>(&a);
        if (!c || s_.calibrating || s_.rebooting || off_pending_)
            return false;
        if (auto mode = std::get_if<Mode>(c)) {
            if (*mode > Mode::Increment)
                return false;
            if (enabled() && *mode == Mode::Increment && s_.mode != *mode &&
                !bus.send_immediate(request(0x81)))
                return false;
            s_.mode = *mode;
            prime();
            return true;
        }
        if (auto cfg = std::get_if<LingKongConfig>(c)) {
            if (enabled() || !valid(*cfg))
                return false;
            s_.binding.config = *cfg;
            ratio();
            prime();
            return true;
        }
        if (!online_)
            return false;
        if (std::holds_alternative<LingKongStop>(*c)) {
            if (!syncing_)
                cancel();
            idle("已停止 (0x81)");
            return bus.send_immediate(request(0x81));
        }
        if (auto b = std::get_if<LingKongBrake>(c)) {
            if (s_.pending || (b->action > 1 && b->action != 0x10))
                return false;
            push(request(0x8c, b->action));
            return true;
        }
        if (auto step = std::get_if<LingKongStepIncrement>(c)) {
            if (!enabled() || !s_.verified || s_.mode != Mode::Increment || !std::isfinite(step->delta_rad) ||
                !std::isfinite(step->max_speed_rad_s) || step->max_speed_rad_s < 0)
                return false;
            int limit = max_speed(step->max_speed_rad_s);
            return bus.send_immediate(
                address(lk::motion(limit ? 0xa8 : 0xa7, signed_target(step->delta_rad), limit)));
        }
        if (auto t = std::get_if<LingKongTarget>(c)) {
            if (!enabled() || !std::isfinite(t->value) || !std::isfinite(t->max_speed_rad_s) ||
                t->max_speed_rad_s < 0 || !std::isfinite(t->output_limit) || t->direction > 1)
                return false;
            switch (s_.mode) {
            case Mode::TorqueOrPower:
                s_.output_target = raw_output(t->value) * scale();
                break;
            case Mode::Speed:
                s_.speed_target_rad_s = t->value;
                s_.output_limit = t->output_limit;
                break;
            case Mode::MultiPos:
                s_.multi_pos_target_rad = t->value;
                break;
            case Mode::SinglePos:
                s_.single_pos_target_rad = wrap(t->value);
                s_.direction = t->direction;
                break;
            case Mode::Increment:
                return false;
            }
            s_.max_speed_rad_s = t->max_speed_rad_s;
            return true;
        }
        return enqueue(*c);
    }
};

class LingKongFamily final : public IDeviceFamily {
public:
    std::string_view family_id() const noexcept override { return "lingkong"; }
    std::string_view display_name() const noexcept override { return "翎控 LingKong"; }
    std::unique_ptr<IDeviceDriver> create(std::string name, const std::any& config) const override {
        if (auto b = std::any_cast<LingKongBindConfig>(&config))
            return std::make_unique<LingKongDriver>(std::move(name), *b);
        auto ptr = std::any_cast<std::shared_ptr<const void>>(config);
        if (!ptr)
            throw std::invalid_argument("Missing binding");
        return std::make_unique<LingKongDriver>(std::move(name),
                                                *std::static_pointer_cast<const LingKongBindConfig>(ptr));
    }
    void probe_rx(const CanFrame& f, std::vector<DiscoveryCandidate>& out) const override {
        auto op = f.data[0];
        if (f.source != FrameSource::Rx || !lk::valid_frame(f) ||
            !(lk::state2_command(op) || op == 0x9a || op == 0x9b || op == 0x92))
            return;
        for (auto& c : out)
            if (c.family_id == family_id() && c.rx_id == f.id)
                return;
        LingKongBindConfig b{
            .node_id = uint8_t(f.id & 63), .different_ack_id = f.id > 0x180, .extended = f.extended};
        if (op == 0xa0)
            b.series = Series::Ms;
        auto name = std::format("翎控 #{}", b.node_id);
        out.push_back({"lingkong", std::format("lingkong:{}", f.id),
                       std::format("绑定 {} (0x{:03X})", name, f.id), name, "LingKong", f.id, false,
                       std::make_shared<const LingKongBindConfig>(b)});
    }
    bool matches_candidate(const IDeviceDriver& d, const DiscoveryCandidate& c) const override {
        return d.family_id() == family_id() && c.family_id == family_id() &&
               std::ranges::contains(d.claimed_rx_ids(), c.rx_id);
    }
    bool decode_frame_summary(const CanFrame& f, std::string& out) const override { return summary(f, out); }
    std::string decode_frame_detail(const CanFrame& f) const override {
        std::string out;
        if (!summary(f, out))
            return {};
        auto op = f.data[0];
        if (f.source == FrameSource::Rx && lk::state2_command(op))
            out += std::format("\n编码器 {} · 电机侧速度", lk::state2(f).encoder);
        else if (f.source == FrameSource::Rx && (op == 0x9a || op == 0x9b)) {
            auto r = lk::state1(f, Protocol::V240);
            out += std::format("\n母线 {:.2f} V / {:.2f} A · 状态字 0x{:02X} · 故障 0x{:03X}", r.voltage,
                               r.current, f.data[6], r.errors);
        } else if (op == 0xc0 || op == 0xc1) {
            auto r = lk::decode_runtime(f);
            out += std::format("\n运行参数 {} · ", r.selector);
            out += r.selector <= 12 ? std::format("PID {} / {} / {}", r.pid.kp, r.pid.ki, r.pid.kd)
                                    : std::format("{}", r.limit);
        } else if (op == 0x40 || op == 0x42) {
            // Legacy single reads and modern U32 reads both use Byte1=5.
            auto type = f.data[1];
            if (type == 0xa0 || type == 0xa4 || type == 0xa8) {
                auto pid = lk::decode_param(f, Protocol::V236).pid;
                out += std::format("\n参数 0x{:02X} · PID {} / {} / {}", type, pid.kp, pid.ki, pid.kd);
            } else {
                auto id = lk::u16(f, 2);
                auto m = lk::parameter(Protocol::V240, id);
                bool legacy = type == 5 && !m;
                if (legacy)
                    m = lk::parameter(Protocol::V236, id);
                auto v = lk::decode_param(f, legacy ? Protocol::V236 : Protocol::V240);
                out += std::format("\n参数 0x{:04X} {} · 状态 {}", id, m ? m->name : "", uint8_t(v.status));
                if (op == 0x42 || f.source == FrameSource::Rx)
                    out += std::format(" · {} {}", v.value(), m ? m->unit : "");
            }
        } else if (op == 0xa0 || op == 0xa1)
            out += std::format("\n目标 {} LSB", int16_t(lk::u16(f, 4)));
        else if (op == 0xa2)
            out += std::format("\n目标 {:.2f} °/s · 限制 {} LSB", int32_t(lk::u32(f, 4)) * .01,
                               int16_t(lk::u16(f, 2)));
        else if (op >= 0xa3 && op <= 0xa8) {
            if (op == 0xa5 || op == 0xa6)
                out += std::format("\n目标 {:.2f}° · 方向 {}", lk::u32(f, 4) * .01, f.data[1]);
            else
                out += std::format("\n角度 {:.2f}°", int32_t(lk::u32(f, 4)) * .01);
            if (!(op & 1))
                out += std::format(" · 限速 {} °/s", lk::u16(f, 2));
        }
        return out;
    }
};
} // namespace
std::shared_ptr<const IDeviceFamily> make_lingkong_family() {
    return std::make_shared<LingKongFamily>();
}
} // namespace canopy
