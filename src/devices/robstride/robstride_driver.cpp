#include "canopy/devices/robstride.h"
#include <algorithm>
#include <format>
#include <limits>

namespace canopy {
namespace {
using enum rs::Comm;
using Mode = RobStrideControlMode;
using Status = RobStrideStatus;
constexpr uint32_t tx_id(uint8_t id) {
    return 0x1f000000u | id;
}
constexpr uint32_t rx_id(uint8_t id) {
    return 0x1e000000u | id;
}
bool valid(const RobStrideConfig& c) {
    if (c.control_period_us < 1000 || c.control_period_us > 50000)
        return false;
    if (c.custom_limits) {
        auto l = *c.custom_limits;
        for (double v : {l.p_max, l.v_max, l.t_max, l.kp_max, l.kd_max, l.i_max})
            if (!(v >= std::numeric_limits<float>::min() && v <= std::numeric_limits<float>::max()))
                return false;
    }
    return true;
}
bool summary(const CanFrame& f, std::string& out, const RobStrideLimits* limits = nullptr,
             std::string_view brand = "RobStride") {
    if (!rs::valid_frame(f))
        return false;
    auto op = rs::comm(f);
    bool reply = op == Feedback || op == FaultReport || (op == ActiveReport && !rs::is_report_request(f)) ||
                 (op == GetDeviceId && rs::target(f) == 0xfe) ||
                 (op == ReadParam && f.source == FrameSource::Rx);
    if (op == GetDeviceId && !reply &&
        (rs::status(f) || !rs::valid_ids(rs::target(f), rs::sender(f)) ||
         !std::all_of(f.data.begin(), f.data.begin() + 8, [](auto b) { return !b; })))
        return false;
    out.clear();
    auto dst = std::back_inserter(out);
    std::format_to(dst, "{} #{} · ", brand, reply ? rs::sender(f) : rs::target(f));
    if (rs::is_version(f))
        std::format_to(dst, "固件 {}.{}.{}.{}", f.data[3], f.data[4], f.data[5], f.data[6]);
    else if (op == Stop && !f.data[0] && f.data[1] == 0xc4)
        out += "读取版本";
    else if (op == Stop && f.data[0] == 1)
        out += "清除故障";
    else if (op == SaveParams && rs::is_cybergear_baudrate_request(f))
        std::format_to(dst, "修改波特率 {}", f.data[0]);
    else {
        out += rs::command_name(op);
        if (op == ReadParam || op == WriteParam) {
            auto i = rs::index(f);
            auto m = rs::parameter(i);
            std::format_to(dst, " 0x{:04X} {}", i, m ? m->name : "");
            if (reply && rs::status(f))
                out += " 失败";
            else if (m && (reply || op == WriteParam))
                std::format_to(dst, " {:.7g}", rs::value(f));
        } else if (op == FaultReport) {
            auto x = rs::decode_faults(f);
            std::format_to(dst, " 0x{:08X} / 0x{:08X}", x.fault_mask, x.warning_mask);
        } else if (op == SetCanId)
            std::format_to(dst, " → {}", rs::status(f));
        else if (op >= SetBaudrate && !reply)
            std::format_to(dst, " {}", f.data[6]);
        else if (reply && (op == Feedback || op == ActiveReport)) {
            if (limits) {
                auto r = *rs::decode_feedback(f, *limits);
                std::format_to(dst, " {:.5g} rad · {:.5g} rad/s · {:.5g} N·m · {:.1f} °C", r.position,
                               r.velocity, r.torque, r.temp_c);
            } else
                std::format_to(dst, " 状态 {} · 故障 0x{:02X}", rs::status(f) >> 6, rs::status(f) & 63);
        }
    }
    return true;
}
} // namespace

std::string robstride_binding_error(std::span<const DeviceInstanceSnapshot> devices,
                                    const RobStrideBindConfig& b, uint64_t skip) {
    if (!rs::valid_ids(b.motor_id, b.host_id))
        return "电机 ID 或主机 ID 无效";
    if (b.model > RobStrideModel::CyberGear || !valid(b.config))
        return "无效的 RobStride 配置";
    for (auto& d : devices) {
        if (skip && d.instance_id == skip)
            continue;
        for (auto claim : d.claimed_tx_slots)
            if (slots_overlap(claim, {tx_id(b.motor_id), 0, 8}))
                return "RobStride TX 已占用";
        if (std::ranges::contains(d.claimed_rx_ids, rx_id(b.motor_id)))
            return "RobStride RX 已占用";
        if ((d.family_id == "robstride" || d.family_id == "cybergear") && d.state &&
            std::static_pointer_cast<const RobStrideState>(d.state)->pending_id == b.motor_id)
            return "电机 ID 正在修改";
    }
    return {};
}

namespace {
class Driver final : public IDeviceDriver {
    std::string family_, name_;
    bool cybergear_{};
    RobStrideState s_;
    RobStrideLimits limits_;
    rs::ParamTable rs_table_;
    rs::CyberGearParamTable cg_table_;
    TxSlotClaim tx_;
    uint32_t rx_{};
    std::shared_ptr<TelemetryStream> stream_ = std::make_shared<TelemetryStream>(kRobStrideTelemetryChannels);
    bool online_{true}, prime_on_anchor_{}, stop_pending_{}, syncing_{}, reading_all_{}, mode_selected_{},
        send_limits_{}, measured_{};
    double elapsed_{}, vbus_elapsed_{}, wait_{};
    // Single outstanding request. A write and its readback share one batch.
    std::array<CanFrame, 64> queue_{};
    size_t head_{};
    unsigned attempts_{};
    std::span<const rs::ParamMeta> params_meta() const noexcept {
        if (cybergear_)
            return cg_table_;
        return rs_table_;
    }
    void refresh_tables() {
        rs_table_ = rs::parameters(limits_);
        cg_table_ = rs::cybergear_parameters(limits_);
    }
    uint8_t host() const { return s_.binding.host_id; }
    uint8_t motor() const { return s_.binding.motor_id; }
    void address(uint8_t id) {
        s_.binding.motor_id = id;
        tx_ = {tx_id(id), 0, 8};
        rx_ = rx_id(id);
    }
    CanFrame request(rs::Comm op, uint8_t arg = 0) const { return rs::request(op, host(), motor(), arg); }
    CanFrame read(uint16_t i) const { return rs::read_param(host(), motor(), i); }
    CanFrame write(uint16_t i, double v) const { return rs::write_param(host(), motor(), i, v); }
    void push(CanFrame f) {
        if (!s_.pending)
            s_.last_status = Status::Ok;
        queue_.at(head_ + s_.pending) = f;
        ++s_.pending;
    }
    void write_verified(uint16_t i, double v) {
        push(write(i, v));
        push(read(i));
    }
    void sync() {
        s_.synced = s_.anchored = measured_ = false;
        syncing_ = true;
        reading_all_ = false;
        s_.params = {};
        s_.uid = {};
        s_.fw_version.clear();
        push(request(GetDeviceId));
        if (cybergear_) {
            for (auto id : {0x7005, 0x700b, 0x7017, 0x7018, 0x7019, 0x701a, 0x701b, 0x701c, 0x701d,
                            0x701e, 0x701f, 0x7020})
                push(read(id));
        } else {
            push(rs::version_request(host(), motor()));
            for (auto id : {0x7005, 0x700b, 0x7017, 0x7018, 0x7019, 0x701c, 0x701e, 0x701f, 0x7020, 0x7022,
                            0x7024, 0x7025, 0x7026, 0x7028, 0x7029, 0x702e})
                push(read(id));
        }
    }
    void reset_queue() {
        head_ = s_.pending = attempts_ = s_.pending_id = 0;
        syncing_ = reading_all_ = false;
        wait_ = 0;
    }
    void prime() {
        s_.motion.p_des = s_.pp.p_des = s_.csp.p_des = s_.position;
        s_.current.iq_ref = s_.velocity_target.v_des = s_.motion.v_des = s_.motion.t_ff = 0;
    }
    void idle(std::string_view why) {
        s_.enabled = prime_on_anchor_ = false;
        s_.disarmed_reason = why;
        elapsed_ = vbus_elapsed_ = 0;
        prime();
    }
    void trip(std::string_view reason) {
        idle(reason);
        stop_pending_ = true;
    }
    void faults() {
        s_.faulted = s_.fault6 || s_.fault_mask_32;
        rs::describe_faults(s_.fault_text, s_.fault6, {s_.fault_mask_32, s_.warning_mask_32});
        if (enabled() && faulted())
            trip("电机故障已保护");
    }
    void sample() {
        TelemetrySample t{.timestamp_us = telemetry_now_us()};
        t.flags = (enabled() ? kTelemetryEnabled : 0) | (faulted() ? kTelemetryFaulted : 0);
        t.mode = uint8_t(s_.mode);
        if (s_.anchored || measured_)
            t.set(0, s_.position);
        if (measured_ || s_.params[0x1b])
            t.set(2, s_.velocity);
        if (measured_) {
            t.set(4, s_.torque);
            t.set(7, s_.temp_c);
        }
        if (s_.params[0x1c])
            t.set(6, s_.vbus);
        switch (s_.mode) {
        case Mode::Motion:
            t.set(1, s_.motion.p_des);
            t.set(3, s_.motion.v_des);
            t.set(5, s_.motion.t_ff);
            break;
        case Mode::PositionCSP: t.set(1, s_.csp.p_des); break;
        case Mode::PositionPP: t.set(1, cybergear_ ? s_.csp.p_des : s_.pp.p_des); break;
        case Mode::Velocity: t.set(3, s_.velocity_target.v_des); break;
        case Mode::Current: break;
        }
        stream_->push(t);
    }
    bool store(const CanFrame& f) {
        auto i = rs::index(f);
        auto v = rs::value(f);
        if (rs::status(f) || !std::isfinite(v) || (i == 0x7005 && !rs::valid_mode(uint8_t(v), cybergear_)))
            return false;
        s_.params[i - 0x7000] = v;
        switch (i) {
        case 0x7005:
            if (!mode_selected_)
                s_.mode = Mode(uint8_t(v));
            if (enabled() && v != uint8_t(s_.mode))
                trip("运行模式不符");
            break;
        case 0x7019:
            s_.position = v;
            s_.anchored = true;
            if (prime_on_anchor_)
                prime();
            prime_on_anchor_ = false;
            break;
        case 0x701a: s_.iq = v; break;
        case 0x701b: s_.velocity = v; break;
        case 0x701c: s_.vbus = v; break;
        case 0x7017: s_.csp.limit_spd = std::clamp(v, 0., limits_.v_max); break;
        case 0x7018: s_.velocity_target.limit_cur = std::clamp(v, 0., limits_.i_max); break;
        case 0x7022: s_.velocity_target.acc_rad = std::clamp(v, 0., 1000.); break;
        case 0x7024: s_.pp.vel_max = std::clamp(v, 0., limits_.v_max); break;
        case 0x7025: s_.pp.acc_set = std::clamp(v, 0., 1000.); break;
        case 0x702e: s_.pp.dcc_set = std::clamp(v, 0., 1000.); break;
        }
        return true;
    }
    static bool sync_optional(const CanFrame& q) {
        auto op = rs::comm(q);
        if (op == Stop && q.data[1] == 0xc4)
            return true;
        return op == ReadParam && rs::index(q) != 0x7005 && rs::index(q) != 0x7019;
    }
    void pop(Status result) {
        auto& q = queue_[head_];
        bool ignore_error =
            (syncing_ && sync_optional(q) &&
             (result == Status::Failed || (rs::comm(q) == Stop && q.data[1] == 0xc4))) ||
            (reading_all_ && rs::comm(q) == ReadParam && result == Status::Failed);
        if (result != Status::Ok && !ignore_error) {
            s_.last_status = result;
            if (rs::comm(q) == SetCanId || rs::comm(q) == SetZero ||
                ((rs::comm(q) == ReadParam || rs::comm(q) == WriteParam) && rs::index(q) == 0x7005))
                s_.synced = false;
            if (enabled() && rs::comm(q) == SetZero)
                trip("标零确认超时");
        }
        attempts_ = 0;
        wait_ = 0;
        ++head_;
        if (!--s_.pending) {
            if (syncing_) {
                s_.synced = s_.last_status == Status::Ok && s_.anchored && s_.params[0x05].has_value();
                prime();
            }
            reset_queue();
        }
    }
    void acknowledge(const CanFrame& f, bool ok) {
        if (!attempts_)
            return;
        auto& q = queue_[head_];
        auto op = rs::comm(f);
        switch (rs::comm(q)) {
        case GetDeviceId:
        case SetBaudrate:
        case SetProtocol:
        case SetCanId:
            if (op != GetDeviceId)
                return;
            if (s_.pending_id) {
                if (rs::sender(f) != s_.pending_id)
                    return;
                address(s_.pending_id);
            }
            break;
        case SaveParams:
            if (cybergear_) {
                if (op != GetDeviceId && (op != Feedback || rs::is_version(f)))
                    return;
            } else if (op != Feedback || rs::is_version(f)) {
                return;
            }
            break;
        case ReadParam:
            if (op != ReadParam || rs::index(f) != rs::index(q))
                return;
            if (head_ && rs::comm(queue_[head_ - 1]) == WriteParam)
                ok = ok && rs::value(f) == rs::value(queue_[head_ - 1]);
            break;
        case ActiveReport:
            if (op != ActiveReport)
                return;
            s_.active_report = q.data[6];
            break;
        case Stop:
            if (op != Feedback || rs::is_version(f) != (q.data[1] == 0xc4))
                return;
            if (q.data[0] == 1) {
                ok = !s_.fault6;
                if (ok) {
                    s_.fault_mask_32 = s_.warning_mask_32 = 0;
                    faults();
                }
            }
            break;
        default:
            if (op != Feedback || rs::is_version(f))
                return;
            if (rs::comm(q) == SetZero) {
                s_.position = 0;
                s_.anchored = true;
                s_.params[0x19] = 0;
                prime();
            }
        }
        pop(ok ? Status::Ok : Status::Failed);
    }
    static void send(TxBusContext& bus, const CanFrame& f) {
        if (!bus.send_immediate(f))
            throw std::runtime_error("RobStride TX failed");
    }
    void service(double dt, TxBusContext& bus) {
        auto& q = queue_[head_];
        if (attempts_) {
            wait_ += dt;
            if (wait_ + 1e-9 < .1)
                return;
            // Never replay a zero, flash save or address change after a missing ACK.
            if (attempts_ >= 3 || !(rs::comm(q) == ReadParam || rs::comm(q) == GetDeviceId ||
                                    (rs::comm(q) == Stop && q.data[1] == 0xc4))) {
                pop(Status::Timeout);
                return;
            }
        }
        send(bus, q);
        ++attempts_;
        wait_ = 0;
    }
    void control(TxBusContext& bus) {
        auto limit = [&](uint16_t i, double v) {
            auto& last = s_.params[i - 0x7000];
            if (send_limits_ || last != v) {
                send(bus, write(i, v));
                last = v;
            }
        };
        switch (s_.mode) {
        case Mode::Motion: {
            auto m = s_.motion;
            // Priming uses the multi-turn anchor; only the MIT wire field wraps.
            m.p_des = std::remainder(m.p_des, 2 * limits_.p_max);
            send(bus, rs::motion(motor(), m, limits_));
            break;
        }
        case Mode::Current: send(bus, write(0x7006, s_.current.iq_ref)); break;
        case Mode::Velocity:
            limit(0x7018, s_.velocity_target.limit_cur);
            if (!cybergear_)
                limit(0x7022, s_.velocity_target.acc_rad);
            send(bus, write(0x700a, s_.velocity_target.v_des));
            break;
        case Mode::PositionCSP:
            limit(0x7017, s_.csp.limit_spd);
            send(bus, write(0x7016, s_.csp.p_des));
            break;
        case Mode::PositionPP:
            if (cybergear_) {
                limit(0x7017, s_.csp.limit_spd);
                send(bus, write(0x7016, s_.csp.p_des));
            } else {
                limit(0x7024, s_.pp.vel_max);
                limit(0x7025, s_.pp.acc_set);
                if (s_.params[0x2e])
                    limit(0x702e, s_.pp.dcc_set);
                send(bus, write(0x7016, s_.pp.p_des));
            }
            break;
        }
        send_limits_ = false;
    }
    bool target(const RobStrideCommand& c) {
        auto& l = limits_;
        auto range = [](double v, double lo, double hi) { return v >= lo && v <= hi; };
        if (auto m = std::get_if<RobStrideMotion>(&c)) {
            if (s_.mode != Mode::Motion ||
                !(std::abs(m->p_des) <= l.p_max && std::abs(m->v_des) <= l.v_max &&
                  std::abs(m->t_ff) <= l.t_max && range(m->kp, 0, l.kp_max) && range(m->kd, 0, l.kd_max)))
                return false;
            s_.motion = *m;
        } else if (auto v = std::get_if<RobStrideVelocity>(&c)) {
            if (s_.mode != Mode::Velocity || !(std::abs(v->v_des) <= l.v_max &&
                                               range(v->limit_cur, 0, l.i_max) &&
                                               (cybergear_ || range(v->acc_rad, 0, 1000))))
                return false;
            s_.velocity_target = *v;
        } else if (auto a = std::get_if<RobStrideCurrent>(&c)) {
            if (s_.mode != Mode::Current || !(std::abs(a->iq_ref) <= l.i_max))
                return false;
            s_.current = *a;
        } else if (auto p = std::get_if<RobStrideCSP>(&c)) {
            bool ok_mode = cybergear_ ? s_.mode == Mode::PositionPP : s_.mode == Mode::PositionCSP;
            if (!ok_mode || !rs::parameter(0x7016)->accepts(p->p_des) || !range(p->limit_spd, 0, l.v_max))
                return false;
            s_.csp = *p;
            if (cybergear_)
                s_.pp.p_des = p->p_des;
        } else if (auto p = std::get_if<RobStridePP>(&c)) {
            if (s_.mode != Mode::PositionPP || !rs::parameter(0x7016)->accepts(p->p_des) ||
                !range(p->vel_max, 0, l.v_max) ||
                (!cybergear_ && (!range(p->acc_set, 0, 1000) || !range(p->dcc_set, 0, 1000))))
                return false;
            s_.pp = *p;
            if (cybergear_)
                s_.csp = {p->p_des, p->vel_max};
        } else
            return false;
        prime_on_anchor_ = false;
        return true;
    }
    bool select(Mode mode, TxBusContext& bus) {
        if (!rs::valid_mode(uint8_t(mode), cybergear_))
            return false;
        if (enabled())
            disarm("切换模式已自动失能", true, bus);
        mode_selected_ = true;
        s_.mode = mode;
        prime();
        if (online_)
            write_verified(0x7005, uint8_t(mode));
        return true;
    }

public:
    Driver(std::string family, std::string name, RobStrideBindConfig b)
        : family_(std::move(family)), name_(std::move(name)),
          cybergear_(family_ == "cybergear" || rs::is_cybergear(b.model)) {
        if (family_ == "cybergear")
            b.model = RobStrideModel::CyberGear;
        if (auto err = robstride_binding_error({}, b); !err.empty())
            throw std::invalid_argument(err);
        s_.binding = b;
        limits_ = b.limits();
        refresh_tables();
        address(b.motor_id);
        s_.disarmed_reason.reserve(128);
        s_.fault_text.reserve(768);
        s_.fw_version.reserve(24);
        sync();
    }
    std::string_view family_id() const noexcept override { return family_; }
    std::string_view name() const noexcept override { return name_; }
    std::string_view model() const noexcept override { return rs::preset(s_.binding.model).name; }
    std::string binding_summary() const override {
        return std::format("#{} · 主机 0x{:02X} · CAN 2.0 EXT", motor(), host());
    }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&tx_, 1}; }
    std::span<const uint32_t> claimed_rx_ids() const noexcept override { return {&rx_, 1}; }
    bool enabled() const noexcept override { return s_.enabled; }
    bool faulted() const noexcept override { return s_.faulted; }
    std::string_view disarmed_reason() const noexcept override { return s_.disarmed_reason; }
    std::string_view fault_text() const noexcept override { return s_.fault_text; }
    std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept override { return stream_; }
    std::shared_ptr<const void> snapshot() const override {
        return std::make_shared<const RobStrideState>(s_);
    }
    uint32_t desired_tick_us() const noexcept override {
        if (!online_)
            return 0;
        if (stop_pending_)
            return 1000;
        if (s_.pending)
            return std::min(5000u, s_.binding.config.control_period_us);
        return enabled() ? s_.binding.config.control_period_us : 20000;
    }
    bool on_rx_frame(const CanFrame& f, std::string& out) override {
        if (!online_ || f.source != FrameSource::Rx || !rs::valid_frame(f))
            return false;
        auto op = rs::comm(f);
        auto src = rs::sender(f);
        bool ok = true, publish = false;
        if (op == GetDeviceId) {
            if (rs::target(f) != 0xfe || rs::status(f))
                return false;
            if (src != motor()) {
                if (!attempts_ || !s_.pending_id || src != s_.pending_id ||
                    !std::equal(s_.uid.begin(), s_.uid.end(), f.data.begin()))
                    return false;
            } else if (!s_.pending_id)
                std::copy_n(f.data.begin(), 8, s_.uid.begin());
        } else {
            if (src != motor() || rs::target(f) != host())
                return false;
            if (op == Feedback || op == ActiveReport) {
                if (rs::is_report_request(f))
                    return false;
                if (op == ActiveReport)
                    s_.active_report = true;
                s_.mode_state = rs::status(f) >> 6;
                s_.fault6 = rs::status(f) & 63;
                faults();
                if (rs::is_version(f)) {
                    s_.fw_version.clear();
                    std::format_to(std::back_inserter(s_.fw_version), "{}.{}.{}.{}", f.data[3], f.data[4],
                                   f.data[5], f.data[6]);
                } else {
                    auto r = *rs::decode_feedback(f, limits_);
                    if (s_.anchored || measured_)
                        s_.position += std::remainder(r.position - s_.position, 2 * limits_.p_max);
                    else
                        s_.position = r.position;
                    s_.velocity = r.velocity;
                    s_.torque = r.torque;
                    s_.temp_c = r.temp_c;
                    measured_ = publish = true;
                }
            } else if (op == ReadParam) {
                if (f.data[2] || f.data[3] || !rs::parameter(rs::index(f)))
                    return false;
                ok = store(f);
                publish = ok && (rs::index(f) == 0x701c || rs::index(f) == 0x7019);
            } else if (op == FaultReport) {
                auto x = rs::decode_faults(f);
                s_.fault_mask_32 = x.fault_mask;
                s_.warning_mask_32 = x.warning_mask;
                faults();
                publish = true;
            } else
                return false;
        }
        acknowledge(f, ok);
        if (publish)
            sample();
        return summary(f, out, &limits_, cybergear_ ? "CyberGear" : "RobStride");
    }
    void tick(double dt, TxBusContext& bus) override {
        if (!online_)
            return;
        if (stop_pending_) {
            disarm("电机故障已保护", true, bus);
            return;
        }
        if (s_.pending) {
            service(dt, bus);
            if (!enabled() || stop_pending_ || (s_.pending && rs::comm(queue_[head_]) == SetZero))
                return;
        }
        elapsed_ += dt;
        vbus_elapsed_ += dt;
        double period = enabled() ? s_.binding.config.control_period_us * 1e-6 : .05;
        if (elapsed_ + 1e-9 >= period) {
            elapsed_ = std::clamp(elapsed_ - period, 0., period * .9);
            if (enabled())
                control(bus);
            else if (!s_.active_report) {
                send(bus, read(0x7019));
                send(bus, read(0x701b));
            }
        }
        if (vbus_elapsed_ + 1e-9 >= (enabled() ? .2 : .5)) {
            send(bus, read(0x701c));
            vbus_elapsed_ = 0;
        }
    }
    bool set_enabled(bool on, TxBusContext& bus) override {
        if (!online_)
            return false;
        if (!on) {
            disarm("已失能", true, bus);
            return true;
        }
        if (!s_.synced || !s_.anchored || s_.pending || faulted() || stop_pending_)
            return false;
        if (enabled())
            return true;
        prime();
        if (s_.params[5] != uint8_t(s_.mode)) {
            send(bus, write(0x7005, uint8_t(s_.mode)));
            send(bus, read(0x7005));
        }
        send(bus, read(0x7019));
        send(bus, request(Enable));
        s_.enabled = prime_on_anchor_ = send_limits_ = true;
        s_.disarmed_reason.clear();
        elapsed_ = vbus_elapsed_ = 0;
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& bus) override {
        bool emit = force || enabled() || stop_pending_;
        // A forced stop must not be followed by an unsent maintenance write.
        // Keep sync reads and in-flight ACKs (especially a pending ID change).
        if (s_.pending && !syncing_ && !attempts_ && rs::comm(queue_[head_]) != ReadParam)
            reset_queue();
        if (!stop_pending_)
            idle(reason);
        stop_pending_ = false;
        if (online_ && emit)
            send(bus, request(Stop));
    }
    void on_disconnect() override {
        reset_queue();
        online_ = stop_pending_ = s_.synced = s_.active_report = false;
        idle("断连已自动失能");
    }
    void on_reconnect() override {
        on_disconnect();
        online_ = true;
        stream_->clear();
        sync();
    }
    bool apply_command(const std::any& a, TxBusContext& bus) override {
        auto c = std::any_cast<RobStrideCommand>(&a);
        if (!c || stop_pending_)
            return false;
        if (s_.pending)
            return enabled() && rs::comm(queue_[head_]) == ActiveReport && target(*c);
        if (auto mode = std::get_if<Mode>(c))
            return select(*mode, bus);
        if (auto cfg = std::get_if<RobStrideConfig>(c)) {
            if (enabled() || !valid(*cfg))
                return false;
            s_.binding.config = *cfg;
            limits_ = s_.binding.limits();
            refresh_tables();
            s_.motion = {};
            s_.velocity_target.limit_cur = std::min(s_.velocity_target.limit_cur, limits_.i_max);
            s_.csp.limit_spd = std::min(s_.csp.limit_spd, limits_.v_max);
            s_.pp.vel_max = std::min(s_.pp.vel_max, limits_.v_max);
            prime();
            return true;
        }
        if (!online_)
            return false;
        if (auto p = std::get_if<RobStrideActiveReport>(c)) {
            if (cybergear_)
                return false;
            push(request(ActiveReport, p->enable));
        } else if (std::holds_alternative<RobStrideSetZero>(*c)) {
            bool pp_blocked = !cybergear_ && (s_.mode == Mode::PositionPP || s_.params[5] == 1);
            if (!s_.synced || pp_blocked || faulted())
                return false;
            push(request(SetZero));
        } else if (enabled())
            return target(*c);
        else if (std::holds_alternative<RobStrideSyncEssentials>(*c))
            sync();
        else if (std::holds_alternative<RobStrideClearFaults>(*c))
            push(request(Stop, 1));
        else if (std::holds_alternative<RobStrideSaveParams>(*c)) {
            if (cybergear_)
                return false;
            push(request(SaveParams));
        } else if (std::holds_alternative<RobStrideReadAllParams>(*c)) {
            reading_all_ = true;
            for (auto& m : params_meta())
                push(read(m.index));
        } else if (auto p = std::get_if<RobStrideReadParam>(c)) {
            auto meta = params_meta();
            if (std::ranges::find(meta, p->index, &rs::ParamMeta::index) == meta.end())
                return false;
            push(read(p->index));
        } else if (auto p = std::get_if<RobStrideWriteParam>(c)) {
            auto meta = params_meta();
            auto m = std::ranges::find(meta, p->index, &rs::ParamMeta::index);
            if (m == meta.end() || !m->accepts(p->value, cybergear_))
                return false;
            if (p->index == 0x7005)
                return select(Mode(uint8_t(p->value)), bus);
            write_verified(p->index, p->value);
        } else if (auto p = std::get_if<RobStrideSetCanId>(c)) {
            if (!s_.synced || !rs::valid_ids(p->new_id, host()) || p->new_id == motor())
                return false;
            s_.pending_id = p->new_id;
            push(request(SetCanId, p->new_id));
        } else if (auto p = std::get_if<RobStrideSetBaudrate>(c)) {
            if (p->code < 1 || p->code > 4)
                return false;
            push(cybergear_ ? rs::cybergear_baudrate_request(host(), motor(), p->code)
                            : request(SetBaudrate, p->code));
        } else if (auto p = std::get_if<RobStrideSetProtocol>(c)) {
            if (cybergear_ || p->proto > 2)
                return false;
            push(request(SetProtocol, p->proto));
        } else
            return false;
        return true;
    }
};

class Family final : public IDeviceFamily {
    std::string family_, title_;
    bool cybergear_{};

    RobStrideBindConfig extract(const std::any& config) const {
        RobStrideBindConfig out{};
        if (auto b = std::any_cast<RobStrideBindConfig>(&config))
            out = *b;
        else {
            auto ptr = std::any_cast<std::shared_ptr<const void>>(config);
            if (!ptr)
                throw std::invalid_argument("Missing RobStride binding");
            out = *std::static_pointer_cast<const RobStrideBindConfig>(ptr);
        }
        if (cybergear_)
            out.model = RobStrideModel::CyberGear;
        return out;
    }

public:
    Family(std::string family, std::string title, bool cybergear)
        : family_(std::move(family)), title_(std::move(title)), cybergear_(cybergear) {}
    std::string_view family_id() const noexcept override { return family_; }
    std::string_view display_name() const noexcept override { return title_; }
    std::unique_ptr<IDeviceDriver> create(std::string name, const std::any& config) const override {
        return std::make_unique<Driver>(family_, std::move(name), extract(config));
    }
    void probe_rx(const CanFrame& f, std::vector<DiscoveryCandidate>& out) const override {
        // CyberGear shares the 29-bit extended frame format with RobStride; avoid duplicate passive entries.
        if (cybergear_ || f.source != FrameSource::Rx || !rs::valid_frame(f))
            return;
        auto id = rs::sender(f), host = rs::target(f);
        if (rs::comm(f) == GetDeviceId) {
            if (host != 0xfe || rs::status(f))
                return;
            host = id == 0xfd ? 0xfc : 0xfd;
        } else if (rs::comm(f) != Feedback && (rs::comm(f) != ActiveReport || rs::is_report_request(f)))
            return;
        if (!rs::valid_ids(id, host))
            return;
        for (auto& c : out)
            if (c.family_id == family_id() && c.rx_id == rx_id(id)) {
                // Type 0 only supplies the motor ID. Learn the host from telemetry.
                if (rs::comm(f) != GetDeviceId && c.bind_config &&
                    std::static_pointer_cast<const RobStrideBindConfig>(c.bind_config)->host_id != host)
                    c.bind_config =
                        std::make_shared<const RobStrideBindConfig>(RobStrideBindConfig{id, host});
                return;
            }
        auto name = std::format("灵足 #{}", id);
        out.push_back({"robstride", std::format("robstride:{}", id), "绑定 " + name, name, "RobStride",
                       rx_id(id), false,
                       std::make_shared<const RobStrideBindConfig>(RobStrideBindConfig{id, host})});
    }
    bool matches_candidate(const IDeviceDriver& d, const DiscoveryCandidate& c) const override {
        bool same_bus_family =
            d.family_id() == family_id() || (!cybergear_ && d.family_id() == "cybergear");
        return same_bus_family && c.family_id == family_id() &&
               std::ranges::contains(d.claimed_rx_ids(), c.rx_id);
    }
    bool decode_frame_summary(const CanFrame& f, std::string& out) const override {
        return !cybergear_ && summary(f, out);
    }
    std::string decode_frame_detail(const CanFrame& f) const override {
        if (cybergear_)
            return {};
        std::string out;
        if (!summary(f, out))
            return {};
        auto op = rs::comm(f);
        out += std::format("\nType {} · extra 0x{:04X} · 目标 0x{:02X}", uint8_t(op), rs::extra(f),
                           rs::target(f));
        std::string errors;
        if (op == FaultReport)
            rs::describe_faults(errors, 0, rs::decode_faults(f));
        if (op == Feedback || (op == ActiveReport && !rs::is_report_request(f)))
            rs::describe_faults(errors, rs::status(f) & 63, {});
        if (!errors.empty())
            out += "\n" + errors;
        if (op == GetDeviceId && rs::target(f) == 0xfe) {
            out += "\nUID ";
            for (int i = 0; i < 8; ++i)
                std::format_to(std::back_inserter(out), "{:02X}", f.data[i]);
        }
        // No binding in Bus View: preserve the raw fields rather than assume a model.
        if (op == OperationControl || rs::decode_feedback(f, {})) {
            out += op == OperationControl ? "\nP / V / Kp / Kd (raw)" : "\nP / V / T / 温度 (raw)";
            for (int i = 0; i < 8; i += 2)
                std::format_to(std::back_inserter(out), " {}", (f.data[i] << 8) | f.data[i + 1]);
        }
        return out;
    }
};
} // namespace
std::shared_ptr<const IDeviceFamily> make_robstride_family() {
    return std::make_shared<Family>("robstride", "灵足 RobStride", false);
}
std::shared_ptr<const IDeviceFamily> make_cybergear_family() {
    return std::make_shared<Family>("cybergear", "小米 CyberGear", true);
}
} // namespace canopy
