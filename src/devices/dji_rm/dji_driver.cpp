#include "wire.h"
#include <one/PID/PidController.hpp>
#include <format>
#include <algorithm>
#include <cmath>
namespace canopy {
using enum DjiModel;
DjiSpec dji_spec(DjiModel m) {
    switch (m) {
    case C610_M2006:
        return {"C610/M2006", 36, .18, 10, 10000};
    case C620_M3508:
        return {"C620/M3508", 3591. / 187, .30, 20, 16384};
    case GM6020:
        return {"GM6020", 1, .741, 3, 16384};
    }
    throw std::invalid_argument("Unknown DJI model");
}
uint32_t dji_rx_id(DjiBindConfig c) {
    return (c.model == GM6020 ? 0x204u : 0x200u) + c.id;
}
TxSlotClaim dji_slot(DjiBindConfig c) {
    if (c.id < 1 || c.id > (c.model == GM6020 ? 7 : 8) ||
        (c.drive != DjiDriveMode::Current && !dji::voltage(c)))
        throw std::invalid_argument("Invalid DJI ESC binding");
    uint32_t id = c.model != GM6020 ? (c.id <= 4 ? 0x200 : 0x1ff)
                                    : (dji::voltage(c) ? 0x1ff : 0x1fe) + (c.id <= 4 ? 0 : 0x100);
    return {id, uint8_t((c.id - 1) % 4 * 2), 2};
}
std::string dji_binding(DjiBindConfig c) {
    auto s = dji_slot(c);
    return std::format("ID #{} · TX 0x{:03X}[{}] · RX 0x{:03X}", c.id, s.can_id, s.offset / 2, dji_rx_id(c));
}
std::string_view dji_error(DjiModel m, uint8_t e) {
    if (!e || m == GM6020)
        return "无异常";
    switch (e) {
    case 1:
        if (m == C620_M3508)
            return "存储芯片异常";
        break;
    case 2:
        return "供电电压过高";
    case 3:
        return "三相线未接入";
    case 4:
        return "位置传感器数据丢失";
    case 5:
        if (m == C620_M3508)
            return "温度过高(≥180°C)";
        break;
    case 6:
        if (m == C610_M2006)
            return "电机堵转";
        break;
    case 7:
        return m == C610_M2006 ? "电机校准失败" : "校准失败";
    case 8:
        if (m == C620_M3508)
            return "电机过热(≥125°C)";
        break;
    }
    return "未知电机故障";
}
namespace {
using namespace one::pid;
using Controller = PidController<Positional, double, WithIntegralLimit, WithOutputLimit,
                                 WithDerivativeOnMeasurement, WithDerivativeFilter>;
DjiTuning defaults(DjiBindConfig c) {
    if (dji::voltage(c))
        return {6, 1500, 6500, 3, 8000};
    if (c.model == GM6020)
        return {6, .16, .7, .00025, 1.5};
    // For the geared virtual plants Ki/Kp = damping/inertia = 1.25 /s.
    // This avoids integrating through the initial velocity transient.
    if (c.model == C610_M2006)
        return {6, .5, .625, .0005, 3};
    return {6, .4, .5, .0003, 4};
}
class DjiDriver final : public IDeviceDriver {
    std::string name_, reason_;
    DjiState s_;
    DjiSpec spec_;
    TxSlotClaim slot_;
    Controller vel_pid_{{.DerivativeFilterRC = .01}}, pos_pid_{{.MaxOutput = 12, .DerivativeFilterRC = .01}};
    int64_t ticks_{}, zero_{};
    bool enabled_{}, pid_primed_{}, pending_stop_{};
    std::array<uint8_t, 2> last_{};
    void reset() {
        vel_pid_.reset();
        pos_pid_.reset();
        pid_primed_ = false;
    }
    void tune(DjiTuning t) {
        s_.tuning = t;
        pos_pid_.Kp = t.pos_kp;
        vel_pid_.Kp = t.vel_kp;
        vel_pid_.Ki = t.vel_ki;
        vel_pid_.MaxOutputVal = t.soft_output_limit;
        vel_pid_.IntegralLimitVal = t.soft_output_limit * .6;
    }
    void stage(TxBusContext& tx, int raw) {
        last_ = dji::bytes(raw);
        tx.stage_required_slot(slot_.can_id, slot_.offset, last_);
    }

public:
    DjiDriver(std::string name, DjiBindConfig c)
        : name_(std::move(name)), s_{c, defaults(c)}, spec_(dji_spec(c.model)), slot_(dji_slot(c)) {
        if (name_.empty() || c.control_period_us < 500 || c.control_period_us > 10000)
            throw std::invalid_argument("Invalid DJI binding");
        reason_.reserve(64);
        tune(s_.tuning);
    }
    std::string_view family_id() const noexcept override { return "dji_rm"; }
    std::string_view model() const noexcept override { return spec_.name; }
    std::string_view name() const noexcept override { return name_; }
    std::string binding_summary() const override { return dji_binding(s_.config); }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&slot_, 1}; }
    bool enabled() const noexcept override { return enabled_; }
    bool faulted() const noexcept override { return s_.error != 0; }
    std::string_view fault_text() const noexcept override {
        return faulted() ? dji_error(s_.config.model, s_.error) : "";
    }
    std::string_view disarmed_reason() const noexcept override { return reason_; }
    uint32_t desired_tick_us() const noexcept override { return enabled_ ? s_.config.control_period_us : 0; }
    uint32_t rx_id() const { return dji_rx_id(s_.config); }
    bool on_rx_frame(const CanFrame& f, std::string& summary) override {
        if (f.id != rx_id() || !dji::feedback(f))
            return false;
        int raw = dji::word(f, 0);
        ticks_ += s_.measured ? ((raw - s_.raw_angle + 12288) % 8192) - 4096 : raw;
        s_.measured = true;
        s_.raw_angle = raw;
        s_.rpm = dji::word(f, 2);
        s_.position = (ticks_ - zero_) * dji::turn / (8192 * spec_.gear);
        s_.velocity = s_.rpm * dji::turn / (60 * spec_.gear);
        s_.current = dji::word(f, 4) * spec_.amps / spec_.raw_current;
        s_.torque = s_.current * spec_.kt;
        s_.temperature = s_.config.model == C610_M2006 ? 0 : f.data[6];
        s_.error = s_.config.model == GM6020 ? 0 : f.data[7];
        pending_stop_ |= enabled_ && faulted();
        // Session rows reserve their display buffer once. Standalone callers
        // can still decode without allocating by supplying an empty string.
        if (summary.capacity() >= 128) {
            summary.clear();
            std::format_to(std::back_inserter(summary), "{} · {:.3f} rad · {} rpm · {:.2f} A", model(),
                           s_.position, s_.rpm, s_.current);
        } else {
            summary = model();
        }
        return true;
    }
    void tick(double dt, TxBusContext& tx) override {
        if (!enabled_)
            return;
        if (pending_stop_) {
            disarm("硬件故障已失能", true, tx);
            return;
        }
        double out = s_.target;
        if (s_.mode != DjiControlMode::Direct) {
            out = 0;
            if (s_.measured) {
                // reset() clears prev_measure; seed it with a real sample before differentiating.
                vel_pid_.Kd = pid_primed_ ? s_.tuning.vel_kd : 0;
                double ref = s_.mode == DjiControlMode::Position
                                 ? pos_pid_.compute<false>(s_.target, s_.position, dt)
                                 : s_.target;
                out = vel_pid_.compute<false>(ref, s_.velocity, dt);
                pid_primed_ = true;
            }
        }
        s_.command = std::clamp(out, -s_.tuning.soft_output_limit, s_.tuning.soft_output_limit);
        stage(tx, std::lround(s_.command * (dji::voltage(s_.config) ? 1 : spec_.raw_current / spec_.amps)));
    }
    void restage_shared(TxBusContext& tx) const override {
        if (enabled_ && !pending_stop_ && tx.has_shared_frame(slot_.can_id))
            tx.stage_shared_slot(slot_.can_id, slot_.offset, last_);
    }
    bool set_enabled(bool e, TxBusContext& tx) override {
        if (!e) {
            disarm("", true, tx);
            return true;
        }
        if (faulted() || pending_stop_)
            return false;
        if (!enabled_) {
            reset();
            reason_.clear();
            enabled_ = true;
            s_.target = s_.mode == DjiControlMode::Position ? s_.position : 0;
        }
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& tx) override {
        if (force || enabled_)
            stage(tx, 0);
        if (enabled_)
            reason_ = reason;
        enabled_ = pending_stop_ = false;
        s_.target = s_.command = 0;
        reset();
    }
    void on_disconnect() override {
        enabled_ = pending_stop_ = false;
        reset();
        s_.measured = false;
        s_.error = 0;
        s_.target = s_.command = 0;
        ticks_ = zero_ = 0;
        last_ = {};
    }
    bool apply_command(const std::any& cmd, TxBusContext&) override {
        auto c = std::any_cast<DjiCommand>(&cmd);
        if (!c)
            return false;
        if (auto t = std::get_if<DjiTuning>(c)) {
            for (auto v : {t->pos_kp, t->vel_kp, t->vel_ki, t->vel_kd, t->soft_output_limit})
                if (!std::isfinite(v) || v < 0)
                    return false;
            if (t->soft_output_limit > (dji::voltage(s_.config) ? 25000. : spec_.amps))
                return false;
            tune(*t);
        } else if (auto mode = std::get_if<DjiControlMode>(c)) {
            s_.mode = *mode;
            s_.target = *mode == DjiControlMode::Position ? s_.position : 0;
            reset();
        } else if (auto t = std::get_if<DjiTarget>(c)) {
            if (!enabled_ || !std::isfinite(t->value))
                return false;
            s_.target = t->value;
        } else {
            if (!s_.measured)
                return false;
            zero_ = ticks_;
            s_.position = 0;
            if (s_.mode == DjiControlMode::Position)
                s_.target = 0;
            reset();
        }
        return true;
    }
    std::shared_ptr<const void> snapshot() const override { return std::make_shared<const DjiState>(s_); }
};
class DjiFamily final : public IDeviceFamily {
public:
    std::string_view family_id() const noexcept override { return "dji_rm"; }
    std::string_view display_name() const noexcept override { return "DJI RoboMaster"; }
    std::unique_ptr<IDeviceDriver> create(std::string n, const std::any& config) const override {
        auto c = std::any_cast<DjiBindConfig>(&config);
        if (!c)
            c = static_cast<const DjiBindConfig*>(std::any_cast<const std::shared_ptr<const void>&>(config).get());
        if (!c)
            throw std::invalid_argument("Missing DJI binding");
        return std::make_unique<DjiDriver>(std::move(n), *c);
    }
    void probe_rx(const CanFrame& f, std::vector<DiscoveryCandidate>& out) const override {
        if (!dji::feedback(f))
            return;
        auto add = [&](DjiModel m, unsigned base) {
            for (auto& c : out)
                if (c.family_id == family_id() && c.rx_id == f.id && c.model == dji_spec(m).name)
                    return;
            DjiBindConfig c{m, uint8_t(f.id - base)};
            auto n = std::format("{} #{}", dji_spec(m).name, c.id);
            out.push_back({"dji_rm", std::format("dji:{}:{}", f.id, int(m)),
                           std::format("{} (0x{:03X})", n, f.id), n, std::string(dji_spec(m).name), f.id,
                           f.id >= 0x205 && f.id <= 0x208, std::make_shared<const DjiBindConfig>(c)});
        };
        if (f.id >= 0x205)
            add(GM6020, 0x204);
        if (f.id <= 0x208)
            add(f.data[6] ? C620_M3508 : C610_M2006, 0x200);
    }
    bool matches_candidate(const IDeviceDriver& driver, const DiscoveryCandidate& c) const override {
        auto d = dynamic_cast<const DjiDriver*>(&driver);
        return d && c.family_id == family_id() && d->rx_id() == c.rx_id;
    }
    bool decode_frame_summary(const CanFrame& f, std::string& out) const override {
        if (!dji::classic(f))
            return false;
        if (dji::feedback(f)) {
            out.clear();
            std::format_to(std::back_inserter(out), "DJI · angle {} · {} rpm · Iraw {} · T {} · err {}",
                           dji::word(f, 0), dji::word(f, 2), dji::word(f, 4), f.data[6], f.data[7]);
            return true;
        }
        switch (f.id) {
        case 0x200:
        case 0x1ff:
        case 0x1fe:
        case 0x2ff:
        case 0x2fe:
            break;
        default:
            return false;
        }
        out.clear();
        std::format_to(std::back_inserter(out), "DJI · slots [ {}, {}, {}, {} ]", dji::word(f, 0),
                       dji::word(f, 2), dji::word(f, 4), dji::word(f, 6));
        return true;
    }
    std::string decode_frame_detail(const CanFrame& f) const override {
        if (dji::feedback(f)) {
            auto s =
                std::format("DJI RoboMaster · RX 0x{:03X}\n转子角度  {} / 8192 ({:.2f}°)\n转子转速  {} rpm",
                            f.id, dji::word(f, 0), dji::word(f, 0) * 360. / 8192, dji::word(f, 2));
            auto describe = [&](DjiModel model, uint32_t base) {
                auto spec = dji_spec(model);
                s += std::format("\n{} #{} · {:.3f} A", spec.name, f.id - base,
                                 dji::word(f, 4) * spec.amps / spec.raw_current);
                if (model != C610_M2006)
                    s += std::format(" · {} °C", f.data[6]);
                if (model != GM6020)
                    s += std::format(" · {} ({})", dji_error(model, f.data[7]), f.data[7]);
            };
            if (f.id >= 0x205)
                describe(GM6020, 0x204);
            if (f.id <= 0x208)
                describe(f.data[6] ? C620_M3508 : C610_M2006, 0x200);
            return s;
        }
        std::string s;
        if (decode_frame_summary(f, s)) {
            s += std::format("\nTX 0x{:03X} · 4 × int16 BE", f.id);
            for (unsigned i = 0; i < 4; ++i)
                s += std::format("\n[{}]  DATA[{}..{}]   {:+d}", i, 2 * i, 2 * i + 1, dji::word(f, 2 * i));
        }
        return s;
    }
};
} // namespace
std::shared_ptr<const IDeviceFamily> make_dji_rm_family() {
    return std::make_shared<DjiFamily>();
}
} // namespace canopy
