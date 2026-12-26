#include "wire.h"
#include <algorithm>
#include <cmath>
namespace canopy {
namespace {
struct Motor {
    DjiBindConfig config;
    DjiSpec spec;
    TxSlotClaim slot;
    dji::Mechanics mech{dji::mechanics(config, spec)};
    int command{};
    uint8_t fault{};
    double age{}, angle{}, speed{}, current{}, temperature{26};
    void advance(double dt) {
        age += dt;
        bool driven = age < .150 && !fault;
        double amps = 0;
        if (driven) {
            if (dji::voltage(config)) {
                double volts = std::clamp(double(command) / dji::voltage_raw, -1., 1.) * spec.v_bus_nominal;
                double emf = spec.ke_rotor * speed * mech.gear;
                amps = std::clamp((volts - emf) / spec.r_phase, -spec.amps, spec.amps);
            } else
                amps = std::clamp(double(command) / spec.raw_current, -1., 1.) * spec.amps;
        }
        current += dt / (.003 + dt) * (amps - current);
        // Output-referred inertia and damping; encoder and tachometer are on the rotor.
        bool gm = config.model == DjiModel::GM6020;
        double inertia = gm ? .008 : .012, damping = gm ? .0008 : .015;
        speed += dt * (mech.kt * current - damping * speed) / inertia;
        angle = std::remainder(angle + dt * speed * mech.gear, dji::turn);
        temperature += dt * (.04 * current * current - .04 * (temperature - 26));
    }
    CanFrame feedback() const {
        CanFrame f{.id = dji_rx_id(config), .dlc = 8};
        auto put = [&](int offset, int n) { std::ranges::copy(dji::bytes(n), f.data.begin() + offset); };
        put(0, std::lround(angle / dji::turn * 8192) & 8191);
        put(2, std::clamp(std::lround(speed * mech.gear * 60 / dji::turn), -32768L, 32767L));
        put(4, std::lround(current / spec.amps * spec.raw_current));
        f.data[6] = config.model == DjiModel::C610_M2006 ? 0 : uint8_t(std::clamp(temperature, 0., 255.));
        f.data[7] = fault;
        return f;
    }
};
class Node final : public VirtualDjiNode {
    std::vector<Motor> motors_;
    unsigned hz_;
    double due_{};
    uint64_t warnings_{};

public:
    Node(unsigned hz, const std::vector<DjiBindConfig>& configs) : hz_(hz) {
        for (auto c : configs)
            motors_.push_back({c, dji_spec(c.model), dji_slot(c)});
    }
    void advance(double dt) override {
        while (dt > 0) {
            auto step = std::min(.001, dt);
            for (auto& m : motors_)
                m.advance(step);
            dt -= step;
        }
    }
    void on_tx(const CanFrame& f, const Emit&) override {
        if (!dji::classic(f))
            return;
        for (auto& m : motors_) {
            int raw = dji::word(f, m.slot.offset);
            if (f.id == m.slot.can_id) {
                m.command = raw;
                m.age = 0;
            } else if (m.config.model == DjiModel::GM6020 && !dji::voltage(m.config) && raw &&
                       f.id == m.slot.can_id + 1)
                ++warnings_;
        }
    }
    void poll_periodic(double now, const Emit& emit) override {
        if (!hz_ || now < due_)
            return;
        for (auto& m : motors_)
            emit(m.feedback());
        double period = 1. / hz_;
        due_ = now + period - (due_ ? std::fmod(now - due_, period) : 0);
    }
    void set_telemetry_hz(unsigned hz) override {
        hz_ = hz;
        due_ = 0;
    }
    void disarm() override {
        for (auto& m : motors_) {
            m.age = .150;
            m.command = 0;
        }
    }
    bool inject_fault(uint32_t rx, uint8_t code) override {
        for (auto& m : motors_)
            if (dji_rx_id(m.config) == rx && m.config.model != DjiModel::GM6020) {
                m.fault = code;
                return true;
            }
        return false;
    }
    bool set_gm_mode(uint8_t id, DjiDriveMode mode) override {
        for (auto& m : motors_)
            if (m.config.model == DjiModel::GM6020 && m.config.id == id) {
                m.config.drive = mode;
                m.slot = dji_slot(m.config);
                m.command = 0;
                m.age = .150;
                return true;
            }
        return false;
    }
    uint64_t voltage_warnings() const override { return warnings_; }
};
} // namespace
std::unique_ptr<VirtualDjiNode> make_virtual_dji_bus_node(unsigned hz, std::vector<DjiBindConfig> configs) {
    return std::make_unique<Node>(hz, configs);
}
} // namespace canopy
