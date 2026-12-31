#include "canopy/devices/cubemars.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

namespace canopy {
namespace {
using enum cm::Packet;
using Mode = CubeMarsControlMode;
using Proto = CubeMarsProtocol;
using Status = CubeMarsStatus;

constexpr uint32_t tx_claim_id(uint8_t id) {
    return 0x1c000000u | id;
}
constexpr uint32_t rx_claim_id(uint8_t id) {
    return 0x1d000000u | id;
}

bool valid_limits(const CubeMarsLimits& l) {
    for (double v : {l.p_max, l.v_max, l.t_max, l.kp_max, l.kd_max, l.i_max, l.kt, l.gear_ratio})
        if (!(v > 0.0 && std::isfinite(v) && v <= std::numeric_limits<float>::max()))
            return false;
    return l.pole_pairs >= 1;
}

bool valid_config(const CubeMarsConfig& c) {
    if (c.control_period_us < 1000 || c.control_period_us > 50000)
        return false;
    if (c.protocol > Proto::V2)
        return false;
    return !c.custom_limits || valid_limits(*c.custom_limits);
}

int32_t be32(const uint8_t* p) {
    return int32_t((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]);
}
int16_t be16(const uint8_t* p) {
    return int16_t((uint16_t(p[0]) << 8) | p[1]);
}

bool summary(const CanFrame& f, std::string& out, const CubeMarsLimits* limits = nullptr,
             uint16_t v4_mask = 0) {
    if (!cm::is_known_ext_frame(f))
        return false;
    auto pkt = cm::packet(f);
    auto id = cm::drive_id(f);
    out.clear();
    auto dst = std::back_inserter(out);
    std::format_to(dst, "CubeMars #{} · ", id);
    switch (pkt) {
    case SetDuty:
        if (f.dlc < 4)
            return false;
        std::format_to(dst, "占空比 {:.3f}", be32(f.data.data()) / 100000.0);
        return true;
    case SetCurrent:
        if (f.dlc < 4)
            return false;
        std::format_to(dst, "电流 {:+.2f} A", be32(f.data.data()) / 1000.0);
        return true;
    case SetBrake:
        if (f.dlc < 4)
            return false;
        std::format_to(dst, "刹车 {:.2f} A", be32(f.data.data()) / 1000.0);
        return true;
    case SetRpm:
        if (f.dlc < 4)
            return false;
        std::format_to(dst, "速度 {} ERPM", be32(f.data.data()));
        return true;
    case SetPos:
        if (f.dlc < 4)
            return false;
        std::format_to(dst, "位置 {:.2f}°", be32(f.data.data()) / 10000.0);
        return true;
    case SetOrigin:
        if (f.dlc < 1)
            return false;
        out += f.data[0] ? "设永久零点" : "设临时原点";
        return true;
    case SetPosSpd:
        if (f.dlc < 8)
            return false;
        std::format_to(dst, "位置速度 {:.2f}° · {} ERPM · {} ERPM/s²", be32(f.data.data()) / 10000.0,
                       int32_t(be16(f.data.data() + 4)) * 10, int32_t(be16(f.data.data() + 6)) * 10);
        return true;
    case SetMit:
        if (f.dlc < 8)
            return false;
        if (limits) {
            auto m = cm::decode_mit_v3(f, *limits);
            std::format_to(dst, "MIT {:.3f} rad · {:.2f} rad/s · Kp {:.1f} · Kd {:.2f} · {:.2f} N·m",
                           m.p_des, m.v_des, m.kp, m.kd, m.t_ff);
        } else {
            out += "力控 MIT";
        }
        return true;
    case Disable:
        out += "失能 (0x0F)";
        return true;
    case Config:
        if (auto p = cm::decode_v4_param(f)) {
            auto* meta = cm::v4_parameter(p->addr);
            if (p->op == cm::V4Op::Save) {
                out += "保存参数到 Flash";
            } else {
                std::format_to(dst, "{}参数 0x{:02X} {}", p->op == cm::V4Op::Read ? "读" : "写", p->addr,
                               meta ? meta->name : "");
                if (p->op == cm::V4Op::Write || f.source == FrameSource::Rx)
                    std::format_to(dst, " = {}", p->value);
            }
            return true;
        }
        if (cm::is_v3_set_frame(f)) {
            std::format_to(dst, "V3 反馈设置 0x{:04X}", uint16_t(be16(f.data.data() + 6)));
            return true;
        }
        out += "参数/报文配置";
        return true;
    case Feedback:
        if (auto fb = cm::decode_feedback_29(f, v4_mask)) {
            std::format_to(dst, "{:+.1f}° · {:.0f} ERPM · {:+.2f} A · {:.0f} °C", fb->position_deg,
                           fb->speed_erpm, fb->current_a, fb->driver_temp_c);
            if (fb->error_code == 0x77)
                out += " · 失能确认";
            else if (fb->error_code)
                std::format_to(dst, " · {}", cm::describe_error(fb->error_code));
            return true;
        }
        return false;
    case FeedbackPos:
        if (auto deg = cm::decode_feedback_2a_deg(f)) {
            std::format_to(dst, "高精度位置 {:+.2f}°", *deg);
            return true;
        }
        return false;
    case Startup:
        if (!cm::is_startup_2c(f))
            return false;
        out += "进入伺服模式";
        return true;
    case Bootloader:
        out += "Bootloader 状态";
        return true;
    case MultiMit:
    case MultiServo:
    case MultiPosSpd:
        std::format_to(dst, "{} ({}B FD)", cm::packet_name(pkt), f.dlc);
        return true;
    }
    return false;
}
} // namespace

std::string cubemars_binding_error(std::span<const DeviceInstanceSnapshot> devices,
                                   const CubeMarsBindConfig& b, uint64_t skip) {
    if (!cm::valid_id(b.drive_id))
        return "电机 ID 须在 1–255 之间";
    if (b.model > CubeMarsModel::AKH70_48 || !valid_config(b.config))
        return "无效的 CubeMars 配置";
    for (auto& d : devices) {
        if (skip && d.instance_id == skip)
            continue;
        for (auto claim : d.claimed_tx_slots)
            if (slots_overlap(claim, {tx_claim_id(b.drive_id), 0, 8}))
                return "CubeMars 电机 ID 已占用";
        if (std::ranges::contains(d.claimed_rx_ids, rx_claim_id(b.drive_id)))
            return "CubeMars 反馈 ID 已占用";
    }
    return {};
}

namespace {
class Driver final : public IDeviceDriver {
    std::string name_;
    CubeMarsState s_;
    CubeMarsLimits limits_;
    TxSlotClaim tx_;
    uint32_t rx_{};
    std::shared_ptr<TelemetryStream> stream_ = std::make_shared<TelemetryStream>(kCubeMarsTelemetryChannels);
    bool online_{true}, stop_pending_{}, probe_pending_{}, v2_mit_entered_{};
    double elapsed_{}, wait_{};
    std::array<CanFrame, 32> queue_{};
    size_t head_{};
    unsigned attempts_{};

    uint8_t id() const noexcept { return s_.binding.drive_id; }
    Proto proto() const noexcept { return s_.binding.config.protocol; }
    bool use_fd() const noexcept { return proto() == Proto::V4 && s_.bus_fd; }
    uint16_t v4_frame_mask() const noexcept {
        return s_.v4_params[0x05] ? uint16_t(*s_.v4_params[0x05]) : 0u;
    }

    void address(uint8_t drive_id) {
        s_.binding.drive_id = drive_id;
        tx_ = {tx_claim_id(drive_id), 0, 8};
        rx_ = rx_claim_id(drive_id);
    }

    void push(const CanFrame& f) {
        if (head_ + s_.pending >= queue_.size())
            return;
        if (!s_.pending)
            s_.last_status = Status::Ok;
        queue_[head_ + s_.pending] = f;
        ++s_.pending;
    }

    void reset_queue() {
        head_ = s_.pending = attempts_ = 0;
        wait_ = 0;
    }

    void prime() {
        s_.mit.p_des = std::clamp(s_.position_rad, -limits_.p_max, limits_.p_max);
        s_.mit.v_des = 0;
        s_.mit.t_ff = 0;
        s_.pos_speed.pos_rad = s_.position_rad;
        s_.position_target.pos_rad = s_.position_rad;
        s_.velocity_target.speed_rad_s = 0;
        s_.current_target.iq_a = 0;
        s_.duty_target.duty = 0;
        s_.brake_target.brake_a = 0;
    }

    void idle(std::string_view why) {
        s_.enabled = false;
        s_.disarmed_reason = why;
        elapsed_ = 0;
        prime();
    }

    void trip(std::string_view reason) {
        idle(reason);
        stop_pending_ = true;
    }

    void update_fault(uint8_t code) {
        if (code == 0x77) {
            s_.disable_acked = true;
            return;
        }
        s_.error_code = code;
        s_.faulted = code != 0;
        s_.fault_text = code ? std::string(cm::describe_error(code)) : std::string{};
        if (s_.enabled && s_.faulted)
            trip("电机故障已保护");
    }

    void sample() {
        TelemetrySample t{.timestamp_us = telemetry_now_us()};
        t.flags = (s_.enabled ? kTelemetryEnabled : 0) | (s_.faulted ? kTelemetryFaulted : 0);
        t.mode = uint8_t(s_.mode);
        if (s_.anchored || s_.measured)
            t.set(0, s_.position_rad);
        if (s_.measured) {
            t.set(2, s_.velocity_rad_s);
            t.set(4, s_.torque_nm);
            t.set(5, s_.current_a);
            t.set(7, s_.driver_temp_c);
        }
        if (s_.has_input_current)
            t.set(6, s_.input_current_a);
        switch (s_.mode) {
        case Mode::Mit:
            t.set(1, s_.mit.p_des);
            t.set(3, s_.mit.v_des);
            break;
        case Mode::PosSpeed: t.set(1, s_.pos_speed.pos_rad); break;
        case Mode::Position: t.set(1, s_.position_target.pos_rad); break;
        case Mode::Velocity: t.set(3, s_.velocity_target.speed_rad_s); break;
        case Mode::Current:
        case Mode::Duty:
        case Mode::Brake: break;
        }
        stream_->push(t);
    }

    static void send(TxBusContext& bus, const CanFrame& f) {
        if (!bus.send_immediate(f))
            throw std::runtime_error("CubeMars TX failed");
    }

    void emit_disable(TxBusContext& bus) {
        if (proto() == Proto::V2) {
            if (v2_mit_entered_ || s_.mode == Mode::Mit) {
                send(bus, cm::mit_v2_special(id(), cm::V2Special::Exit));
                v2_mit_entered_ = false;
            } else {
                send(bus, cm::current(id(), 0.0, false));
            }
        } else {
            send(bus, cm::disable(id(), use_fd()));
        }
    }

    void pop(Status result) {
        if (result != Status::Ok)
            s_.last_status = result;
        attempts_ = 0;
        wait_ = 0;
        ++head_;
        if (!--s_.pending)
            reset_queue();
    }

    void service(double dt, TxBusContext& bus) {
        auto& q = queue_[head_];
        const bool expects_reply =
            proto() == Proto::V4 && cm::is_v4_param_frame(q) && q.data[0] == uint8_t(cm::V4Op::Read);
        if (!expects_reply) {
            send(bus, q);
            if (proto() == Proto::V4 && cm::is_v4_param_frame(q)) {
                auto p = *cm::decode_v4_param(q);
                if (p.op == cm::V4Op::Write) {
                    if (p.addr < s_.v4_params.size())
                        s_.v4_params[p.addr] = p.value;
                    if (p.addr == 0x00 && cm::valid_id(uint8_t(p.value)))
                        address(uint8_t(p.value));
                }
            } else if (proto() == Proto::V3 && cm::is_v3_set_frame(q)) {
                s_.v3_frame_mask = uint16_t(be16(q.data.data() + 6));
            } else if (cm::packet(q) == SetOrigin) {
                s_.position_deg = 0;
                s_.position_rad = 0;
                s_.anchored = true;
                prime();
            }
            pop(Status::Ok);
            return;
        }
        if (attempts_) {
            wait_ += dt;
            if (wait_ + 1e-9 < 0.15)
                return;
            if (attempts_ >= 2) {
                pop(Status::Timeout);
                return;
            }
        }
        send(bus, q);
        ++attempts_;
        wait_ = 0;
    }

    void control(TxBusContext& bus) {
        const bool fd = use_fd();
        switch (s_.mode) {
        case Mode::Mit:
            if (proto() == Proto::V2)
                send(bus, cm::mit_v2(id(), s_.mit, limits_));
            else
                send(bus, cm::mit_v3(id(), s_.mit, limits_, fd));
            break;
        case Mode::PosSpeed:
            send(bus, cm::pos_speed_deg(id(), cm::rad_to_deg(s_.pos_speed.pos_rad),
                                        cm::rad_s_to_erpm(s_.pos_speed.speed_rad_s, limits_),
                                        cm::rad_s_to_erpm(s_.pos_speed.accel_rad_s2, limits_), fd));
            break;
        case Mode::Position:
            send(bus, cm::position_deg(id(), cm::rad_to_deg(s_.position_target.pos_rad), fd));
            break;
        case Mode::Velocity:
            send(bus, cm::rpm(id(), cm::rad_s_to_erpm(s_.velocity_target.speed_rad_s, limits_), fd));
            break;
        case Mode::Current: send(bus, cm::current(id(), s_.current_target.iq_a, fd)); break;
        case Mode::Duty: send(bus, cm::duty(id(), s_.duty_target.duty, fd)); break;
        case Mode::Brake: send(bus, cm::brake(id(), s_.brake_target.brake_a, fd)); break;
        }
    }

    bool target(const CubeMarsCommand& c) {
        auto in = [](double v, double lo, double hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        const double max_pos_rad = cm::deg_to_rad(36000.0);
        const double max_erpm_rad_s = cm::erpm_to_rad_s(327670.0, limits_);
        if (auto m = std::get_if<CubeMarsMit>(&c)) {
            if (s_.mode != Mode::Mit || !in(m->p_des, -limits_.p_max, limits_.p_max) ||
                !in(m->v_des, -limits_.v_max, limits_.v_max) || !in(m->t_ff, -limits_.t_max, limits_.t_max) ||
                !in(m->kp, 0.0, limits_.kp_max) || !in(m->kd, 0.0, limits_.kd_max))
                return false;
            s_.mit = *m;
        } else if (auto ps = std::get_if<CubeMarsPosSpeed>(&c)) {
            if (s_.mode != Mode::PosSpeed || !in(ps->pos_rad, -max_pos_rad, max_pos_rad) ||
                !in(ps->speed_rad_s, 0.0, max_erpm_rad_s) || !in(ps->accel_rad_s2, 0.0, max_erpm_rad_s))
                return false;
            s_.pos_speed = *ps;
        } else if (auto p = std::get_if<CubeMarsPosition>(&c)) {
            if (s_.mode != Mode::Position || !in(p->pos_rad, -max_pos_rad, max_pos_rad))
                return false;
            s_.position_target = *p;
        } else if (auto v = std::get_if<CubeMarsVelocity>(&c)) {
            const double max_vel = cm::erpm_to_rad_s(100000.0, limits_);
            if (s_.mode != Mode::Velocity || !in(v->speed_rad_s, -max_vel, max_vel))
                return false;
            s_.velocity_target = *v;
        } else if (auto a = std::get_if<CubeMarsCurrent>(&c)) {
            if (s_.mode != Mode::Current || !in(a->iq_a, -limits_.i_max, limits_.i_max))
                return false;
            s_.current_target = *a;
        } else if (auto d = std::get_if<CubeMarsDuty>(&c)) {
            if (s_.mode != Mode::Duty || !in(d->duty, -1.0, 1.0))
                return false;
            s_.duty_target = *d;
        } else if (auto b = std::get_if<CubeMarsBrake>(&c)) {
            if (s_.mode != Mode::Brake || !in(b->brake_a, 0.0, limits_.i_max))
                return false;
            s_.brake_target = *b;
        } else {
            return false;
        }
        return true;
    }

public:
    Driver(std::string name, CubeMarsBindConfig b) : name_(std::move(name)) {
        if (auto err = cubemars_binding_error({}, b); !err.empty())
            throw std::invalid_argument(err);
        s_.binding = b;
        limits_ = b.limits();
        address(b.drive_id);
        s_.disarmed_reason.reserve(128);
        s_.fault_text.reserve(128);
        probe_pending_ = b.config.protocol != Proto::V2;
    }

    std::string_view family_id() const noexcept override { return "cubemars"; }
    std::string_view name() const noexcept override { return name_; }
    std::string_view model() const noexcept override { return cm::preset(s_.binding.model).name; }
    std::string binding_summary() const override {
        return std::format("#{} (0x{:02X}) · {}", id(), id(), cm::protocol_name(proto()));
    }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&tx_, 1}; }
    std::span<const uint32_t> claimed_rx_ids() const noexcept override { return {&rx_, 1}; }
    bool enabled() const noexcept override { return s_.enabled; }
    bool faulted() const noexcept override { return s_.faulted; }
    std::string_view disarmed_reason() const noexcept override { return s_.disarmed_reason; }
    std::string_view fault_text() const noexcept override { return s_.fault_text; }
    std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept override { return stream_; }
    std::shared_ptr<const void> snapshot() const override {
        return std::make_shared<const CubeMarsState>(s_);
    }

    void configure_bus(bool fd) override { s_.bus_fd = fd; }

    uint32_t desired_tick_us() const noexcept override {
        if (!online_)
            return 0;
        if (stop_pending_ || probe_pending_)
            return 1000;
        if (s_.pending)
            return std::min(5000u, s_.binding.config.control_period_us);
        return s_.enabled ? s_.binding.config.control_period_us : 20000;
    }

    bool on_rx_frame(const CanFrame& f, std::string& out) override {
        if (!online_ || f.source != FrameSource::Rx)
            return false;
        // V2 legacy standard-frame MIT reply.
        if (!f.extended) {
            if (proto() != Proto::V2 || s_.mode != Mode::Mit || f.id != id())
                return false;
            auto r = cm::decode_mit_v2_reply(f, limits_);
            if (!r || r->motor_id != id())
                return false;
            const bool first = !s_.anchored;
            s_.position_rad = r->position_rad;
            s_.position_deg = cm::rad_to_deg(r->position_rad);
            s_.velocity_rad_s = r->velocity_rad_s;
            s_.speed_erpm = cm::rad_s_to_erpm(r->velocity_rad_s, limits_);
            s_.torque_nm = r->torque_nm;
            s_.current_a = limits_.kt > 0 ? r->torque_nm / limits_.kt : 0;
            s_.driver_temp_c = r->temp_c;
            s_.feedback_format = cm::FeedbackFormat::V2Mit;
            s_.anchored = s_.measured = true;
            if (first && !s_.enabled)
                prime();
            update_fault(r->error_code);
            sample();
            out.clear();
            std::format_to(std::back_inserter(out), "CubeMars #{} · MIT {:+.3f} rad · {:+.2f} N·m", id(),
                           r->position_rad, r->torque_nm);
            return true;
        }
        if (!cm::is_known_ext_frame(f) || cm::drive_id(f) != id())
            return false;
        auto pkt = cm::packet(f);
        if (pkt == Feedback) {
            auto fb = cm::decode_feedback_29(f, v4_frame_mask());
            if (!fb)
                return false;
            const bool first = !s_.anchored;
            if (fb->high_res_pos || !s_.has_2a_pos) {
                s_.position_deg = fb->position_deg;
                s_.position_rad = cm::deg_to_rad(fb->position_deg);
            }
            s_.speed_erpm = fb->speed_erpm;
            s_.velocity_rad_s = cm::erpm_to_rad_s(fb->speed_erpm, limits_);
            s_.current_a = fb->current_a;
            s_.torque_nm = fb->current_a * limits_.kt;
            s_.driver_temp_c = fb->driver_temp_c;
            s_.has_input_current = fb->has_input_current;
            if (fb->has_input_current)
                s_.input_current_a = fb->input_current_a;
            s_.has_motor_temp = fb->has_motor_temp;
            if (fb->has_motor_temp)
                s_.motor_temp_c = fb->motor_temp_c;
            s_.feedback_format = fb->format;
            s_.anchored = s_.measured = true;
            if (first && !s_.enabled)
                prime();
            update_fault(fb->error_code);
            sample();
        } else if (pkt == FeedbackPos) {
            auto deg = cm::decode_feedback_2a_deg(f);
            if (!deg)
                return false;
            const bool first = !s_.anchored;
            s_.has_2a_pos = true;
            s_.position_deg = *deg;
            s_.position_rad = cm::deg_to_rad(*deg);
            s_.anchored = true;
            if (first && !s_.enabled)
                prime();
            sample();
        } else if (pkt == Config && proto() == Proto::V4) {
            auto p = cm::decode_v4_param(f);
            if (!p)
                return false;
            if (p->addr < s_.v4_params.size())
                s_.v4_params[p->addr] = p->value;
            if (attempts_ && s_.pending && cm::is_v4_param_frame(queue_[head_]) &&
                queue_[head_].data[0] == uint8_t(cm::V4Op::Read) && queue_[head_].data[1] == p->addr)
                pop(Status::Ok);
        } else if (pkt == Startup) {
            if (!cm::is_startup_2c(f))
                return false;
        } else {
            return false;
        }
        return summary(f, out, &limits_, v4_frame_mask());
    }

    void tick(double dt, TxBusContext& bus) override {
        if (!online_)
            return;
        if (stop_pending_) {
            disarm("电机故障已保护", true, bus);
            return;
        }
        if (probe_pending_) {
            probe_pending_ = false;
            if (!s_.enabled && proto() != Proto::V2)
                send(bus, cm::disable(id(), use_fd()));
        }
        if (s_.pending) {
            service(dt, bus);
            if (!s_.enabled)
                return;
        }
        if (!s_.enabled)
            return;
        elapsed_ += dt;
        const double period = s_.binding.config.control_period_us * 1e-6;
        if (elapsed_ + 1e-9 >= period) {
            elapsed_ = std::clamp(elapsed_ - period, 0.0, period * 0.9);
            control(bus);
        }
    }

    bool set_enabled(bool on, TxBusContext& bus) override {
        if (!online_)
            return false;
        if (!on) {
            disarm("已失能", true, bus);
            return true;
        }
        if (s_.faulted || stop_pending_ || s_.pending)
            return false;
        if (s_.enabled)
            return true;
        prime();
        if (proto() == Proto::V2 && s_.mode == Mode::Mit) {
            send(bus, cm::mit_v2_special(id(), cm::V2Special::Enter));
            v2_mit_entered_ = true;
        }
        s_.enabled = true;
        s_.disable_acked = false;
        s_.disarmed_reason.clear();
        elapsed_ = 0;
        return true;
    }

    void disarm(std::string_view reason, bool force, TxBusContext& bus) override {
        const bool emit = force || s_.enabled || stop_pending_;
        if (s_.pending && !attempts_)
            reset_queue();
        if (!stop_pending_)
            idle(reason);
        stop_pending_ = false;
        if (online_ && emit)
            emit_disable(bus);
    }

    void on_disconnect() override {
        reset_queue();
        online_ = stop_pending_ = probe_pending_ = v2_mit_entered_ = false;
        idle("断连已自动失能");
    }

    void on_reconnect() override {
        on_disconnect();
        online_ = true;
        s_.has_2a_pos = s_.disable_acked = false;
        stream_->clear();
        probe_pending_ = proto() != Proto::V2;
    }

    bool apply_command(const std::any& a, TxBusContext& bus) override {
        auto c = std::any_cast<CubeMarsCommand>(&a);
        if (!c || stop_pending_)
            return false;
        if (auto mode = std::get_if<Mode>(c)) {
            if (*mode > Mode::Brake)
                return false;
            if (s_.enabled)
                disarm("切换模式已自动失能", true, bus);
            s_.mode = *mode;
            prime();
            return true;
        }
        if (auto cfg = std::get_if<CubeMarsConfig>(c)) {
            if (s_.enabled || !valid_config(*cfg))
                return false;
            const bool proto_changed = s_.binding.config.protocol != cfg->protocol;
            s_.binding.config = *cfg;
            limits_ = s_.binding.limits();
            if (proto_changed) {
                reset_queue();
                s_.v4_params = {};
                s_.v3_frame_mask = 0;
                s_.has_2a_pos = false;
                if (online_ && cfg->protocol != Proto::V2)
                    probe_pending_ = true;
            }
            prime();
            return true;
        }
        if (!online_)
            return false;
        if (s_.enabled)
            return target(*c);
        if (s_.pending)
            return false;
        if (std::holds_alternative<CubeMarsQueryState>(*c)) {
            if (proto() == Proto::V2)
                return false;
            send(bus, cm::disable(id(), use_fd()));
            return true;
        }
        if (auto orig = std::get_if<CubeMarsSetOrigin>(c)) {
            if (proto() == Proto::V2 && s_.mode == Mode::Mit) {
                if (orig->permanent)
                    return false;
                send(bus, cm::mit_v2_special(id(), cm::V2Special::Zero));
                s_.position_deg = s_.position_rad = 0;
                s_.anchored = true;
                prime();
                return true;
            }
            push(cm::set_origin(id(), orig->permanent, use_fd()));
            return true;
        }
        if (auto v3f = std::get_if<CubeMarsSetV3Frame>(c)) {
            if (proto() != Proto::V3)
                return false;
            push(cm::v3_set_frame(id(), v3f->mask));
            return true;
        }
        if (std::holds_alternative<CubeMarsReadAllParams>(*c)) {
            if (proto() != Proto::V4)
                return false;
            for (auto& m : cm::v4_parameters())
                push(cm::v4_read_param(id(), m.addr, use_fd()));
            return true;
        }
        if (auto rp = std::get_if<CubeMarsReadParam>(c)) {
            if (proto() != Proto::V4 || !cm::v4_parameter(rp->addr))
                return false;
            push(cm::v4_read_param(id(), rp->addr, use_fd()));
            return true;
        }
        if (auto wp = std::get_if<CubeMarsWriteParam>(c)) {
            if (proto() != Proto::V4)
                return false;
            auto* meta = cm::v4_parameter(wp->addr);
            if (!meta || !meta->accepts(wp->value))
                return false;
            push(cm::v4_write_param(id(), wp->addr, wp->value, use_fd()));
            return true;
        }
        if (std::holds_alternative<CubeMarsSaveParams>(*c)) {
            if (proto() != Proto::V4)
                return false;
            push(cm::v4_save_params(id(), use_fd()));
            return true;
        }
        return false;
    }
};

class Family final : public IDeviceFamily {
public:
    std::string_view family_id() const noexcept override { return "cubemars"; }
    std::string_view display_name() const noexcept override { return "CubeMars"; }
    std::unique_ptr<IDeviceDriver> create(std::string name, const std::any& config) const override {
        if (auto b = std::any_cast<CubeMarsBindConfig>(&config))
            return std::make_unique<Driver>(std::move(name), *b);
        auto ptr = std::any_cast<std::shared_ptr<const void>>(config);
        if (!ptr)
            throw std::invalid_argument("Missing CubeMars binding");
        return std::make_unique<Driver>(std::move(name),
                                        *std::static_pointer_cast<const CubeMarsBindConfig>(ptr));
    }
    void probe_rx(const CanFrame& f, std::vector<DiscoveryCandidate>& out) const override {
        if (f.source != FrameSource::Rx || !cm::is_known_ext_frame(f))
            return;
        auto pkt = cm::packet(f);
        if (pkt != Feedback && pkt != Startup)
            return;
        if (pkt == Feedback && !cm::decode_feedback_29(f))
            return;
        if (pkt == Startup && !cm::is_startup_2c(f))
            return;
        auto id = cm::drive_id(f);
        if (!cm::valid_id(id))
            return;
        for (auto& c : out)
            if (c.family_id == family_id() && c.rx_id == rx_claim_id(id))
                return;
        auto proto = f.fd ? Proto::V4 : Proto::V3;
        auto name = std::format("CubeMars #{}", id);
        CubeMarsBindConfig cfg{id, CubeMarsModel::AK40_10, {.protocol = proto}};
        out.push_back({"cubemars", std::format("cubemars:{}", id), "绑定 " + name, name, "CubeMars",
                       rx_claim_id(id), false, std::make_shared<const CubeMarsBindConfig>(cfg)});
    }
    bool matches_candidate(const IDeviceDriver& d, const DiscoveryCandidate& c) const override {
        return d.family_id() == family_id() && c.family_id == family_id() &&
               std::ranges::contains(d.claimed_rx_ids(), c.rx_id);
    }
    bool decode_frame_summary(const CanFrame& f, std::string& out) const override {
        return summary(f, out);
    }
    std::string decode_frame_detail(const CanFrame& f) const override {
        std::string out;
        if (!summary(f, out))
            return {};
        out += std::format("\nControl/Func ID 0x{:02X} · Drive ID #{} (0x{:02X}){}", uint8_t(cm::packet(f)),
                           cm::drive_id(f), cm::drive_id(f), f.fd ? " · CAN FD" : "");
        return out;
    }
};
} // namespace

std::shared_ptr<const IDeviceFamily> make_cubemars_family() {
    return std::make_shared<Family>();
}
} // namespace canopy
