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
        return {"C610/M2006", 36, .18, 10, 10000, .005, .461, .00805, 24, 1, 1.8, 47.1};
    case C620_M3508:
        return {"C620/M3508", 3591. / 187, .30, 20, 16384, .30 / (3591. / 187), .194, .02032, 24, 3, 6, 49.1};
    case GM6020:
        return {"GM6020", 1, .741, 3, 16384, .741, 1.8, .71636, 24, 1.2, 2.223, 33.5};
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
    // Keep Kd off on the unloaded GM6020 to avoid amplifying 1 rpm feedback steps.
    if (dji::voltage(c))
        return {6, 300, 450, 0, dji::voltage_raw};
    double amps = dji_spec(c.model).amps;
    if (c.model == GM6020)
        return {4, .10, .15, 0, amps};
    // For the geared virtual plants Ki/Kp = damping/inertia = 1.25 /s.
    // This avoids integrating through the initial velocity transient.
    if (c.model == C610_M2006)
        return {6, .5, .625, .0005, amps};
    return {6, .4, .5, .0003, amps};
}
constexpr TelemetryChannelMeta channels[] = {
    {"pos", "位置", "rad", TelemetryGroup::Position, 0x47CBB7FF},
    {"pos_ref", "位置目标", "rad", TelemetryGroup::Position, 0x47CBB7CC, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x60A5FAFF},
    {"vel_ref", "速度目标", "rad/s", TelemetryGroup::Velocity, 0x60A5FACC, true, false},
    {"torque", "力矩", "N·m", TelemetryGroup::Torque, 0xF59E0BFF},
    {"torque_ref", "力矩目标", "N·m", TelemetryGroup::Torque, 0xF59E0BCC, true, false},
    {"current", "电流", "A", TelemetryGroup::Current, 0xA78BFAFF, false, false},
    {"temp", "温度", "°C", TelemetryGroup::Temperature, 0xFB7185FF, false, false},
    {"current_ref", "电流目标", "A", TelemetryGroup::Current, 0xA78BFACC, true, false},
    {"voltage_cmd", "电压指令", "V", TelemetryGroup::Other, 0x34D399CC, true, false},
};

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}
bool valid(const DjiPidParams& p) {
    return nonnegative(p.kp) && nonnegative(p.ki) && nonnegative(p.kd) && nonnegative(p.integral_limit) &&
           nonnegative(p.output_limit) && p.d_filter_alpha >= .005 && p.d_filter_alpha <= 1;
}
class DjiDriver final : public IDeviceDriver {
    using enum DjiControlMode;
    std::string name_, reason_;
    DjiState s_;
    DjiSpec spec_;
    TxSlotClaim slot_;
    uint32_t rx_id_;
    std::shared_ptr<TelemetryStream> telemetry_{std::make_shared<TelemetryStream>(channels)};
    Controller vel_pid_{{}}, pos_pid_{{}};
    double rx_age_s_{};
    double no_response_s_{0.0};
    bool enabled_{}, pid_primed_{}, pending_stop_{}, awaiting_position_{};
    std::array<uint8_t, 2> last_{};

    bool voltage() const { return dji::voltage(s_.config); }
    bool responding() const { return std::abs(s_.current) >= .08 || std::abs(s_.velocity) >= .2; }
    void clear_no_response() {
        no_response_s_ = 0;
        s_.current_no_response = false;
    }
    double max_output() const { return voltage() ? dji::voltage_raw : spec_.amps; }
    double position_ref(double p) const {
        auto& m = s_.mech;
        return m.soft_pos_limit_active ? std::clamp(p, m.pos_limit_min, m.pos_limit_max) : p;
    }
    void reset() {
        vel_pid_.reset();
        pos_pid_.reset();
        pid_primed_ = false;
    }
    void prime() {
        reset();
        awaiting_position_ = !s_.measured && (s_.mode == Position || s_.mode == Mit);
        s_.pos_ref = position_ref(s_.position);
        s_.vel_ref = 0;
        s_.target = s_.mode == Position ? s_.pos_ref : 0;
        if (s_.mode == Mit) {
            s_.mit_target.p_ref = s_.pos_ref;
            s_.mit_target.v_ref = s_.mit_target.t_ff = 0;
        }
    }
    void configure(Controller& pid, const DjiPidParams& p) {
        pid.Kp = p.kp;
        pid.Ki = p.ki;
        pid.MaxOutputVal = p.output_limit;
        pid.IntegralLimitVal = p.integral_limit;
        pid.D_RC = s_.config.control_period_us * 1e-6 * (1 - p.d_filter_alpha) / p.d_filter_alpha;
    }
    bool tune(DjiFullTuning t) {
        // Accept an edit from either the safety panel or the velocity loop, never two different limits.
        if (t.vel.output_limit != t.soft_output_limit) {
            if (t.vel.output_limit == s_.mech.soft_output_limit)
                t.vel.output_limit = t.soft_output_limit;
            else if (t.soft_output_limit == s_.mech.soft_output_limit)
                t.soft_output_limit = t.vel.output_limit;
            else
                return false;
        }
        if (!valid(t.pos) || !valid(t.vel) || t.soft_output_limit > max_output())
            return false;
        s_.full_tuning = t;
        s_.mech.soft_output_limit = t.soft_output_limit;
        s_.tuning = {t.pos.kp, t.vel.kp, t.vel.ki, t.vel.kd, t.soft_output_limit};
        configure(pos_pid_, t.pos);
        configure(vel_pid_, t.vel);
        reset();
        return true;
    }
    void default_pid() {
        auto t = defaults(s_.config);
        tune({{t.pos_kp, 0, 0, 2, spec_.no_load_rad_s},
              {t.vel_kp, t.vel_ki, t.vel_kd, .6 * t.soft_output_limit, t.soft_output_limit},
              t.soft_output_limit});
    }
    void measure() {
        s_.revolutions = s_.total_ticks / 8192;
        s_.rotor_position = s_.total_ticks * dji::turn / 8192;
        s_.rotor_velocity = s_.rpm * dji::turn / 60;
        s_.position = s_.rotor_position / s_.mech.gear_ratio;
        s_.velocity = s_.rotor_velocity / s_.mech.gear_ratio;
        s_.torque = s_.current * s_.mech.kt_effective;
    }
    bool mechanical(DjiMechConfig m) {
        if (!m.custom_kt_enabled)
            m.kt_effective = dji::automatic_kt(spec_, m.gear_ratio);
        if (!(m.gear_ratio > 0 && std::isfinite(m.gear_ratio) && m.kt_effective > 0 &&
              std::isfinite(m.kt_effective) && std::isfinite(m.pos_limit_min) &&
              std::isfinite(m.pos_limit_max) && m.pos_limit_min < m.pos_limit_max &&
              nonnegative(m.current_limit_a) && m.current_limit_a <= spec_.amps &&
              nonnegative(m.torque_limit_nm) && nonnegative(m.soft_output_limit) &&
              m.soft_output_limit <= max_output()))
            return false;
        bool rebase = m.gear_ratio != s_.mech.gear_ratio || m.kt_effective != s_.mech.kt_effective;
        auto t = s_.full_tuning;
        t.vel.output_limit = t.soft_output_limit = m.soft_output_limit;
        tune(t);
        s_.mech = m;
        s_.config.custom_gear_ratio = m.gear_ratio == spec_.gear ? std::nullopt : std::optional(m.gear_ratio);
        s_.config.custom_kt = m.custom_kt_enabled ? std::optional(m.kt_effective) : std::nullopt;
        measure();
        if (rebase)
            prime();
        if (s_.mode == Position)
            s_.target = position_ref(s_.target);
        s_.mit_target.p_ref = position_ref(s_.mit_target.p_ref);
        return true;
    }
    void stage(TxBusContext& tx, int raw) {
        s_.raw_tx_cmd = raw;
        last_ = dji::bytes(raw);
        tx.stage_required_slot(slot_.can_id, slot_.offset, last_);
    }
    void stop_output(TxBusContext& tx) {
        s_.command = s_.command_torque = s_.command_amps = s_.command_volts = 0;
        stage(tx, 0);
    }
    double control(double dt) {
        auto& cfg = s_.mit_config;
        double kt = s_.mech.kt_effective;
        if (s_.mode == Direct) {
            if (s_.direct_unit == DjiDirectUnit::TorqueNm)
                return s_.target / kt;
            if (s_.direct_unit == DjiDirectUnit::Volts)
                return s_.target / cfg.v_bus * dji::voltage_raw;
            return s_.target;
        }
        if (s_.mode == Mit) {
            auto& t = s_.mit_target;
            s_.pos_ref = position_ref(t.p_ref);
            s_.vel_ref = t.v_ref;
            double tau = t.kp * (s_.pos_ref - s_.position) + t.kd * (s_.vel_ref - s_.velocity) + t.t_ff;
            double limit = std::min(cfg.torque_limit, dji::amp_limit(s_) * kt);
            double amps = std::clamp(tau, -limit, limit) / kt;
            if (!voltage())
                return amps;
            double volts = amps * cfg.r_phase + cfg.ke_rotor * s_.rotor_velocity;
            return volts / cfg.v_bus * dji::voltage_raw;
        }
        // OnePID resets prev_measure to zero. Seed both derivatives from actual feedback.
        pos_pid_.Kd = pid_primed_ ? s_.full_tuning.pos.kd : 0;
        vel_pid_.Kd = pid_primed_ ? s_.full_tuning.vel.kd : 0;
        if (s_.mode == Position) {
            s_.pos_ref = position_ref(s_.target);
            s_.vel_ref = pos_pid_.compute<false>(s_.pos_ref, s_.position, dt);
        } else
            s_.vel_ref = s_.target;
        pid_primed_ = true;
        return vel_pid_.compute<false>(s_.vel_ref, s_.velocity, dt);
    }
    void push_telemetry(uint64_t timestamp) {
        TelemetrySample sample;
        sample.timestamp_us = timestamp ? timestamp : telemetry_now_us();
        sample.flags = (enabled_ ? kTelemetryEnabled : 0) | (faulted() ? kTelemetryFaulted : 0);
        sample.mode = uint8_t(s_.mode);
        sample.set(0, s_.position);
        sample.set(2, s_.velocity);
        sample.set(4, s_.torque);
        sample.set(6, s_.current);
        if (s_.config.model != C610_M2006)
            sample.set(7, s_.temperature);
        if (enabled_) {
            if (s_.mode == Position || s_.mode == Mit)
                sample.set(1, s_.pos_ref);
            if (s_.mode != Direct)
                sample.set(3, s_.vel_ref);
            sample.set(5, s_.command_torque);
            sample.set(8, s_.command_amps);
            if (voltage())
                sample.set(9, s_.command_volts);
        }
        telemetry_->push(sample);
    }

public:
    DjiDriver(std::string name, DjiBindConfig c)
        : name_(std::move(name)), spec_(dji_spec(c.model)), slot_(dji_slot(c)), rx_id_(dji_rx_id(c)) {
        if (name_.empty() || c.control_period_us < 500 || c.control_period_us > 10000)
            throw std::invalid_argument("Invalid DJI binding");
        reason_.reserve(64);
        s_.config = c;
        auto [gear, kt] = dji::mechanics(c, spec_);
        s_.mech.gear_ratio = gear;
        s_.mech.kt_effective = kt;
        s_.mech.custom_kt_enabled = c.custom_kt.has_value();
        s_.mech.current_limit_a = spec_.amps;
        s_.mech.torque_limit_nm = spec_.amps * kt;
        default_pid();
        if (c.model == C610_M2006) {
            s_.mit_target = {0, 0, 1.5, .10, 0};
            s_.mit_config = {30, 3};
        } else if (c.model == C620_M3508) {
            s_.mit_target = {0, 0, 3, .20, 0};
            s_.mit_config = {60, 5};
        } else {
            s_.mit_target = {0, 0, 2, .15, 0};
            s_.mit_config = {40, 4};
        }
        s_.mit_config.torque_limit = s_.mech.torque_limit_nm;
        s_.mit_config.r_phase = spec_.r_phase;
        s_.mit_config.ke_rotor = spec_.ke_rotor;
        s_.mit_config.v_bus = spec_.v_bus_nominal;
    }
    std::span<const uint32_t> claimed_rx_ids() const noexcept override { return {&rx_id_, 1}; }
    std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept override { return telemetry_; }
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
    uint32_t rx_id() const { return rx_id_; }
    bool on_rx_frame(const CanFrame& f, std::string& summary) override {
        if (f.id != rx_id() || !dji::feedback(f))
            return false;
        int raw = dji::word(f, 0);
        rx_age_s_ = 0;
        s_.total_ticks += s_.measured ? ((raw - s_.raw_angle + 12288) % 8192) - 4096 : raw;
        s_.measured = true;
        s_.raw_angle = raw;
        s_.rpm = dji::word(f, 2);
        s_.current = dji::word(f, 4) * spec_.amps / spec_.raw_current;
        measure();
        // Feedback can resume even after disarm, when tick() no longer runs.
        if ((no_response_s_ || s_.current_no_response) && responding())
            clear_no_response();
        // If armed before the first encoder sample, hold its position unless an explicit target arrived.
        if (awaiting_position_)
            prime();
        s_.temperature = s_.config.model == C610_M2006 ? 0 : f.data[6];
        s_.error = s_.config.model == GM6020 ? 0 : f.data[7];
        pending_stop_ |= enabled_ && faulted();
        if (!enabled_ && !faulted())
            pending_stop_ = false;
        push_telemetry(f.timestamp_us);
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
        if (pending_stop_)
            return disarm("硬件故障已失能", true, tx);
        rx_age_s_ += dt;
        if (s_.measured && s_.mech.watchdog_ms && rx_age_s_ * 1000 >= s_.mech.watchdog_ms)
            return disarm("反馈超时已失能", true, tx);
        if (!s_.measured && s_.mode != Direct)
            return stop_output(tx);
        auto out = control(dt);
        if (!std::isfinite(out))
            return disarm("控制输出异常已失能", true, tx);
        if (voltage()) {
            auto& cfg = s_.mit_config;
            auto limit = s_.mech.soft_output_limit;
            auto raw = std::lround(std::clamp(out, -limit, limit));
            s_.command = raw;
            s_.command_volts = double(raw) / dji::voltage_raw * cfg.v_bus;
            s_.command_amps = std::clamp((s_.command_volts - cfg.ke_rotor * s_.rotor_velocity) / cfg.r_phase,
                                         -spec_.amps, spec_.amps);
            stage(tx, raw);
        } else {
            auto limit = dji::amp_limit(s_);
            s_.command = s_.command_amps = std::clamp(out, -limit, limit);
            if (s_.config.model == GM6020 && s_.measured) {
                if (responding()) {
                    clear_no_response();
                } else if (std::abs(s_.command_amps) >= .3 && std::abs(s_.current) < .05 &&
                           std::abs(s_.velocity) < .15) {
                    no_response_s_ += dt;
                    if (no_response_s_ >= .5)
                        s_.current_no_response = true;
                } else {
                    no_response_s_ = 0;
                }
            }
            stage(tx, std::lround(s_.command * spec_.raw_current / spec_.amps));
        }
        s_.command_torque = s_.command_amps * s_.mech.kt_effective;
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
        clear_no_response();
        if (!enabled_) {
            prime();
            reason_.clear();
            enabled_ = true;
            rx_age_s_ = 0;
        }
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& tx) override {
        if (force || enabled_)
            stop_output(tx);
        if (enabled_)
            reason_ = reason;
        enabled_ = pending_stop_ = false;
        prime();
    }
    void on_disconnect() override {
        clear_no_response();
        enabled_ = pending_stop_ = false;
        s_.measured = false;
        s_.error = 0;
        s_.total_ticks = s_.raw_tx_cmd = s_.rpm = 0;
        s_.current = s_.command = s_.command_amps = s_.command_volts = s_.command_torque = 0;
        last_ = {};
        measure();
        prime();
    }
    bool apply_command(const std::any& cmd, TxBusContext& tx) override {
        auto c = std::any_cast<DjiCommand>(&cmd);
        if (!c)
            return false;
        if (auto drive = std::get_if<DjiDriveMode>(c)) {
            if (s_.config.model != GM6020 ||
                (*drive != DjiDriveMode::Current && *drive != DjiDriveMode::Voltage))
                return false;
            if (*drive == s_.config.drive)
                return true;
            if (enabled_)
                disarm("", true, tx); // Stage zero using the old slot.
            s_.config.drive = *drive;
            slot_ = dji_slot(s_.config);
            s_.direct_unit = DjiDirectUnit::Native;
            clear_no_response();
            default_pid();
            prime();
            return true;
        }
        if (auto t = std::get_if<DjiTuning>(c)) {
            auto full = s_.full_tuning;
            full.pos.kp = t->pos_kp;
            full.vel = {t->vel_kp,
                        t->vel_ki,
                        t->vel_kd,
                        .6 * t->soft_output_limit,
                        t->soft_output_limit,
                        full.vel.d_filter_alpha};
            full.soft_output_limit = t->soft_output_limit;
            return tune(full);
        } else if (auto t = std::get_if<DjiFullTuning>(c)) {
            return tune(*t);
        } else if (std::holds_alternative<DjiResetDefaults>(*c)) {
            default_pid();
        } else if (auto m = std::get_if<DjiMechConfig>(c)) {
            return mechanical(*m);
        } else if (auto cfg = std::get_if<DjiMitConfig>(c)) {
            if (!nonnegative(cfg->kp_max) || !nonnegative(cfg->kd_max) || !nonnegative(cfg->torque_limit) ||
                !nonnegative(cfg->ke_rotor) || !std::isfinite(cfg->r_phase) || cfg->r_phase <= 0 ||
                !std::isfinite(cfg->v_bus) || cfg->v_bus <= 0)
                return false;
            s_.mit_config = *cfg;
            s_.mit_target.kp = std::min(s_.mit_target.kp, cfg->kp_max);
            s_.mit_target.kd = std::min(s_.mit_target.kd, cfg->kd_max);
        } else if (auto mode = std::get_if<DjiControlMode>(c)) {
            if (*mode < Direct || *mode > Mit)
                return false;
            s_.mode = *mode;
            prime();
            if (enabled_ && *mode == Direct)
                stop_output(tx);
        } else if (auto unit = std::get_if<DjiDirectUnit>(c)) {
            if (*unit != DjiDirectUnit::Native &&
                *unit != (voltage() ? DjiDirectUnit::Volts : DjiDirectUnit::TorqueNm))
                return false;
            // Change display units without reinterpreting the previous target as a new command.
            if (s_.mode == Direct && *unit != s_.direct_unit) {
                double factor = voltage() ? s_.mit_config.v_bus / dji::voltage_raw : s_.mech.kt_effective;
                s_.target = *unit == DjiDirectUnit::Native ? s_.target / factor : s_.target * factor;
            }
            s_.direct_unit = *unit;
        } else if (auto t = std::get_if<DjiTarget>(c)) {
            if (!enabled_ || !std::isfinite(t->value))
                return false;
            awaiting_position_ = false;
            if (s_.mode == Mit)
                s_.mit_target.p_ref = position_ref(t->value);
            else
                s_.target = s_.mode == Position ? position_ref(t->value) : t->value;
        } else if (auto t = std::get_if<DjiMitTarget>(c)) {
            if (!enabled_ || s_.mode != Mit || !std::isfinite(t->p_ref) || !std::isfinite(t->v_ref) ||
                !std::isfinite(t->t_ff) || !nonnegative(t->kp) || !nonnegative(t->kd) ||
                t->kp > s_.mit_config.kp_max || t->kd > s_.mit_config.kd_max)
                return false;
            awaiting_position_ = false;
            s_.mit_target = *t;
            s_.mit_target.p_ref = position_ref(t->p_ref);
        } else {
            if (!s_.measured)
                return false;
            s_.total_ticks = 0;
            measure();
            if (s_.mode == Position)
                s_.target = 0;
            if (s_.mode == Mit)
                s_.mit_target.p_ref = 0;
            s_.pos_ref = 0;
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
            c = static_cast<const DjiBindConfig*>(
                std::any_cast<const std::shared_ptr<const void>&>(config).get());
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
