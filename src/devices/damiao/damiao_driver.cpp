#include "canopy/devices/damiao.h"
#include <algorithm>
#include <format>
namespace canopy {
namespace {
class DamiaoDriver final : public IDeviceDriver {
    DamiaoState s_;
    DamiaoMitCodec codec_;
    TxSlotClaim claim_;

public:
    DamiaoDriver(std::string name, const DamiaoBindConfig& c)
        : s_{std::move(name), c.profile, c.tx_id, c.rx_id, false, {}, {}, {}}, codec_(c.profile),
          claim_{c.tx_id, 0, 8} {
        if (s_.name.empty() || c.tx_id > 0x7ff || c.rx_id > 0x7ff || c.tx_id == c.rx_id)
            throw std::invalid_argument("Invalid motor binding");
    }
    std::string_view family_id() const noexcept override { return "damiao"; }
    std::string_view name() const noexcept override { return s_.name; }
    std::string_view model() const noexcept override { return s_.profile.model; }
    std::string binding_summary() const override {
        return std::format("TX 0x{:02X}  ·  RX 0x{:02X}", s_.tx_id, s_.rx_id);
    }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&claim_, 1}; }
    bool enabled() const noexcept override { return s_.enabled; }
    bool faulted() const noexcept override { return s_.telemetry && s_.telemetry->status >= 8; }
    std::string_view fault_text() const noexcept override { return faulted() ? "电机故障" : ""; }
    std::string_view disarmed_reason() const noexcept override { return s_.disarmed_reason; }
    bool matches(const DamiaoBindConfig& c) const { return c.tx_id == s_.tx_id && c.rx_id == s_.rx_id; }
    bool on_rx_frame(const CanFrame& f, std::string& summary) override {
        if (f.source != FrameSource::Rx || f.id != s_.rx_id || (f.data[0] & 15) != (s_.tx_id & 15))
            return false;
        auto t = codec_.decode_feedback(f);
        if (!t)
            return false;
        s_.telemetry = t;
        summary.clear();
        std::format_to(std::back_inserter(summary), "{} {:.6f} rad", s_.name, t->pos);
        return true;
    }
    bool set_enabled(bool enable, TxBusContext& tx) override {
        if (!tx.send_immediate(codec_.special(s_.tx_id, enable ? MotorAction::Enable : MotorAction::Disable)))
            return false;
        s_.enabled = enable;
        s_.target = {};
        s_.disarmed_reason.clear();
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& tx) override {
        bool emit = force || enabled();
        if (enabled())
            s_.disarmed_reason = reason;
        s_.enabled = false;
        s_.target = {};
        if (emit && !tx.send_immediate(codec_.special(s_.tx_id, MotorAction::Disable)))
            throw std::runtime_error("Disable batch full");
    }
    void on_disconnect() override {
        if (enabled())
            s_.disarmed_reason = "断连已自动失能";
        s_.enabled = false;
        s_.target = {};
        s_.telemetry.reset();
    }
    void on_reconnect() override {
        if (!s_.disarmed_reason.empty())
            s_.disarmed_reason = "重连已自动失能，需手动重新使能";
    }
    bool apply_command(const std::any& cmd, TxBusContext& tx) override {
        auto c = std::any_cast<DamiaoCommand>(&cmd);
        if (!c)
            return false;
        if (auto t = std::get_if<MotorTarget>(c)) {
            if (!enabled())
                return false;
            auto target = codec_.clamp(*t);
            if (!tx.send_immediate(codec_.encode_command(s_.tx_id, target)))
                return false;
            s_.target = target;
        } else {
            if (!tx.send_immediate(codec_.special(s_.tx_id, MotorAction::SetZero)))
                return false;
            s_.target = {};
        }
        return true;
    }
    std::shared_ptr<const void> snapshot() const override { return std::make_shared<const DamiaoState>(s_); }
};
class DamiaoFamily final : public IDeviceFamily {
public:
    std::string_view family_id() const noexcept override { return "damiao"; }
    std::string_view display_name() const noexcept override { return "达妙 MIT"; }
    std::unique_ptr<IDeviceDriver> create(std::string name, const std::any& config) const override {
        if (auto c = std::any_cast<DamiaoBindConfig>(&config))
            return std::make_unique<DamiaoDriver>(std::move(name), *c);
        auto c = std::any_cast<std::shared_ptr<const void>>(config);
        if (!c)
            throw std::invalid_argument("Missing binding");
        return std::make_unique<DamiaoDriver>(std::move(name),
                                              *std::static_pointer_cast<const DamiaoBindConfig>(c));
    }
    void probe_rx(const CanFrame& f, std::vector<DiscoveryCandidate>& out) const override {
        // DJI rotor bytes can accidentally satisfy MIT's weak nibble signature.
        if ((f.id >= 0x201 && f.id <= 0x20b && f.data[0] < 32) || !looks_like_damiao_feedback(f))
            return;
        auto id = f.data[0] & 15u;
        for (auto& c : out)
            if (c.family_id == family_id() && c.rx_id == f.id &&
                std::static_pointer_cast<const DamiaoBindConfig>(c.bind_config)->tx_id == id)
                return;
        out.push_back({"damiao", std::format("damiao:{}:{}", id, f.id),
                       std::format("绑定 DM4310 #{} (0x{:02X}/0x{:02X})", id, id, f.id),
                       std::format("电机 #{}", id), "DM4310", f.id, false,
                       std::make_shared<const DamiaoBindConfig>(DeviceProfile::dm4310(), id, f.id)});
    }
    bool matches_candidate(const IDeviceDriver& driver, const DiscoveryCandidate& c) const override {
        auto d = dynamic_cast<const DamiaoDriver*>(&driver);
        return d && c.family_id == family_id() &&
               d->matches(*std::static_pointer_cast<const DamiaoBindConfig>(c.bind_config));
    }
    bool decode_frame_summary(const CanFrame& f, std::string& out) const override {
        if (!looks_like_damiao_feedback(f))
            return false;
        out.clear();
        std::format_to(std::back_inserter(out), "Damiao #{}", f.data[0] & 15);
        return true;
    }
    std::string decode_frame_detail(const CanFrame& f) const override {
        static const DamiaoMitCodec codec;
        if (looks_like_damiao_feedback(f)) {
            auto t = *codec.decode_feedback(f);
            return std::format(
                "达妙 MIT · #{}   状态 0x{:X}\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\n力矩   "
                "{:+.2f} N·m\n温度   {} / {} °C",
                t.motor_id, t.status, t.pos, t.vel, t.torque, t.t_mos, t.t_rotor);
        }
        if ((f.source == FrameSource::HostTx || f.source == FrameSource::McuSlot) && f.id <= 0x7ff &&
            !f.extended && !f.fd && f.dlc == 8) {
            if (auto t = codec.decode_command(f))
                return std::format("MIT 指令解析\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\nKp {:.1f}    Kd "
                                   "{:.2f}\n力矩   {:+.2f} N·m",
                                   t->p_des, t->v_des, t->kp, t->kd, t->t_ff);
            if (f.data[7] >= 252 && f.data[7] <= 254)
                return std::string("达妙 MIT · ") + (f.data[7] == 252   ? "使能"
                                                     : f.data[7] == 253 ? "失能"
                                                                        : "设零");
        }
        return {};
    }
};
} // namespace
std::shared_ptr<const IDeviceFamily> make_damiao_family() {
    return std::make_shared<DamiaoFamily>();
}
} // namespace canopy
