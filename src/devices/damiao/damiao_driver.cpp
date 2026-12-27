#include "canopy/devices/damiao.h"
#include "canopy/lingkong_codec.h"
#include <algorithm>
#include <format>
#include <limits>
namespace canopy {
std::string damiao_binding_error(std::span<const DeviceInstanceSnapshot> devices, DamiaoAddress address,
                                 uint64_t skip) {
    auto [esc, mst] = address;
    if (!esc || esc > 0x4fe || mst > 0x7fe || esc == mst)
        return "请检查 ID 范围，ESC_ID 与 MST_ID 不能相同";
    for (auto& dev : devices) {
        if (dev.instance_id == skip)
            continue;
        for (auto slot : dev.claimed_tx_slots)
            if (address.claims(slot.can_id))
                return std::format("TX 0x{:03X} 已由 {} 占用", slot.can_id, dev.name);
        if (dev.family_id == "lingkong" && std::ranges::contains(dev.claimed_rx_ids, mst))
            return std::format("RX 0x{:03X} 已由 {} 占用", mst, dev.name);
        if (dev.family_id != "damiao")
            continue;
        auto& m = *std::static_pointer_cast<const DamiaoState>(dev.state);
        auto ambiguous = [&](DamiaoAddress a) { return a.esc && a.mst == mst && (a.esc & 15) == (esc & 15); };
        if (ambiguous({m.tx_id, m.rx_id}))
            return std::format("与 {} 的反馈 ID 和电机低四位冲突", dev.name);
        for (auto a : m.pending_addresses) {
            if (ambiguous(a) || address.claims(a.esc) || a.claims(esc))
                return std::format("与 {} 的新地址冲突", dev.name);
        }
    }
    return {};
}
namespace {
using Mode = DamiaoControlMode;
constexpr std::array<uint8_t, 11> essentials{10, 21, 22, 23, 59, 1, 20, 35, 9, 14, 36};
struct ParamOp {
    uint8_t opcode{}, rid{};
    uint32_t raw{}, esc{};
};
// One batch at a time. The head stays in place through retries; resolve the
// destination only when first sending, since preceding writes can change it.
struct DamiaoParamQueue {
    std::array<ParamOp, 64> ring{};
    size_t head{}, count{};
    unsigned attempts{};
    double elapsed{};
    bool sync{}, read_all{}, writing{};
    ParamOp& front() { return ring[head]; }
    void push(ParamOp op) { ring[(head + count++) % ring.size()] = op; }
    // Prioritize a mode change without abandoning a reply already on the wire.
    void prioritize(ParamOp op) {
        head = (head + ring.size() - 1) % ring.size();
        ++count;
        front() = op;
        if (attempts)
            std::swap(front(), ring[(head + 1) % ring.size()]);
        writing = true;
    }
    void pop() {
        head = (head + 1) % ring.size();
        --count;
        attempts = 0;
        elapsed = 0;
    }
};
class DamiaoDriver final : public IDeviceDriver {
    DamiaoState s_;
    DamiaoMitCodec codec_;
    std::array<TxSlotClaim, 4> claims_{};
    std::shared_ptr<TelemetryStream> stream_ = std::make_shared<TelemetryStream>(kDamiaoTelemetryChannels);
    DamiaoParamQueue queue_;
    bool bus_fd_{}, offline_{};
    Mode confirmed_mode_{Mode::Mit};
    double control_elapsed_{};
    std::optional<CanFrame> last_feedback_;
    void claim() {
        for (unsigned i = 0; i < 4; ++i)
            claims_[i] = {s_.tx_id + 256 * i, 0, 8};
    }
    bool fd() const { return bus_fd_ && s_.fd_mode; }
    uint32_t active_id() const { return mode_can_id(s_.tx_id, s_.mode); }
    CanFrame special(MotorAction a) const { return codec_.special(active_id(), a, fd()); }
    CanFrame control() const {
        switch (s_.mode) {
        case Mode::PosVel:
            return codec_.encode_pos_vel(active_id(), s_.pos_vel_target, fd());
        case Mode::Vel:
            return codec_.encode_vel(active_id(), s_.vel_target, fd());
        case Mode::ForcePos:
            return codec_.encode_force_pos(active_id(), s_.force_pos_target, fd());
        default:
            return codec_.encode_command(active_id(), s_.target, fd());
        }
    }
    void clamp_targets() {
        // Only MIT encodes position and velocity against PMAX and VMAX.
        constexpr double max_float = std::numeric_limits<float>::max();
        s_.target = codec_.clamp(s_.target);
        auto& pv = s_.pos_vel_target;
        pv.p_des = std::clamp(pv.p_des, -max_float, max_float);
        pv.v_des = std::clamp(std::abs(pv.v_des), 0., max_float);
        auto& fp = s_.force_pos_target;
        fp.p_des = std::clamp(fp.p_des, -max_float, max_float);
        fp.v_lim = std::clamp(fp.v_lim, 0., 100.);
        fp.i_lim_pu = std::clamp(fp.i_lim_pu, 0., 1.);
        auto& v = s_.vel_target.v_des;
        v = std::clamp(v, -max_float, max_float);
    }
    void prime(double pos) {
        s_.target.p_des = s_.pos_vel_target.p_des = s_.force_pos_target.p_des = pos;
        s_.target.v_des = s_.target.t_ff = s_.vel_target.v_des = 0;
        s_.pos_vel_target.v_des = std::max(.1, s_.pos_vel_target.v_des);
        auto& fp = s_.force_pos_target;
        fp.v_lim = std::max(.1, fp.v_lim);
        fp.i_lim_pu = std::max(.05, fp.i_lim_pu);
        clamp_targets();
    }
    double position() const { return s_.telemetry ? s_.telemetry->pos : 0; }
    void accept(const ParamOp& op, uint32_t raw) {
        bool write = op.opcode == 0x55;
        auto rid = op.rid;
        s_.params[rid] = {raw, true, false};
        switch (rid) {
        case 7:
            if (write)
                s_.rx_id = raw;
            break;
        case 8:
            if (write) {
                s_.tx_id = raw;
                claim();
            }
            break;
        case 10:
            if (write || Mode(raw) != s_.mode) {
                s_.enabled = false;
                s_.mode = Mode(raw);
                prime(position());
            }
            confirmed_mode_ = s_.mode;
            s_.mode_synced = true;
            s_.mode_uncertain = false;
            break;
        case 21:
        case 22:
        case 23: {
            auto& r = s_.profile.ranges;
            double x = std::bit_cast<float>(raw);
            codec_.set_ranges(rid == 21 ? x : r.p_max, rid == 22 ? x : r.v_max, rid == 23 ? x : r.t_max);
            r = codec_.ranges();
            s_.profile.soft_limits = codec_.soft_limits();
            if (last_feedback_)
                s_.telemetry = codec_.decode_feedback(*last_feedback_);
            clamp_targets();
            break;
        }
        case 35:
            s_.fd_mode = raw >= 5;
            break;
        }
    }
    void finish(bool ok) {
        auto& status = s_.param_op;
        auto op = queue_.front();
        ++status.completed;
        queue_.pop();
        if (!ok) {
            ++status.failed_count;
            if (op.opcode != 0xaa)
                s_.params[op.rid].failed = true;
            bool mode = op.opcode == 0x55 && op.rid == 10;
            status.last_error = mode ? "模式切换超时：未收到电机应答 (0x7FF)" : "参数应答超时 (0x7FF)";
            if (mode) {
                s_.mode_synced = false;
                s_.mode_uncertain = true;
            }
            // Never continue a write batch with uncertain addressing or mode.
            if (op.opcode != 0x33 || (queue_.sync && !queue_.writing))
                queue_.count = 0;
        }
        if (queue_.count && (queue_.sync || queue_.read_all) && op.opcode == 0x55)
            queue_.writing = false;
        status.active = queue_.count != 0;
        if (status.active)
            status.current_rid = queue_.front().rid;
        else {
            s_.pending_addresses = {};
            if (queue_.sync || queue_.read_all)
                s_.sync_state =
                    status.failed_count ? DamiaoSyncState::TimeoutFallback : DamiaoSyncState::Synced;
            if (queue_.read_all)
                s_.all_params_loaded = !status.failed_count;
        }
    }
    void tick_params(double dt, TxBusContext& tx) {
        auto& q = queue_;
        if (!q.count)
            return;
        q.elapsed += dt;
        if (q.elapsed + 1e-10 < (q.attempts ? .05 : .002))
            return;
        if (q.attempts == 3) {
            finish(false);
            return;
        }
        auto& op = q.front();
        if (!q.attempts)
            op.esc = s_.tx_id;
        auto frame = op.opcode == 0x33   ? codec_.encode_param_read(op.esc, op.rid, fd())
                     : op.opcode == 0x55 ? codec_.encode_param_write(op.esc, op.rid, op.raw, fd())
                                         : codec_.encode_param_save(op.esc, fd());
        if (!tx.send_immediate(frame))
            throw std::runtime_error("Parameter batch full");
        ++q.attempts;
        q.elapsed = 0;
    }
    bool enqueue(const DamiaoCommand& c, TxBusContext& tx) {
        auto& st = s_.param_op;
        auto sw = std::get_if<DamiaoSwitchMode>(&c);
        auto writes = std::get_if<DamiaoWriteParams>(&c);
        bool save = std::holds_alternative<DamiaoSaveFlash>(c);
        if ((writes || save) && enabled()) {
            st.last_error = "请先失能电机后再写入或保存参数";
            return false;
        }
        if (sw) {
            if (sw->mode < Mode::Mit || sw->mode > Mode::ForcePos)
                return false;
            if (sw->mode == s_.mode && s_.mode_synced)
                return true;
            if (offline_) {
                s_.mode = sw->mode;
                s_.mode_synced = false;
                prime(position());
                return true;
            }
        }
        if (st.active && (!sw || queue_.writing))
            return false;
        DamiaoParamQueue q;
        if (sw) {
            if (enabled() && !set_enabled(false, tx))
                return false;
            ParamOp change{0x55, 10, uint32_t(sw->mode)};
            if (st.active) {
                // Read batches have at most kDamiaoParamTable.size() entries.
                static_assert(kDamiaoParamTable.size() < std::tuple_size_v<decltype(q.ring)>);
                queue_.prioritize(change);
                ++st.total;
                st.current_rid = queue_.front().rid;
                return true;
            }
            q.push(change);
        } else if (writes) {
            if (writes->entries.empty() || writes->entries.size() > q.ring.size())
                return false;
            uint32_t esc = s_.tx_id, mst = s_.rx_id;
            std::array<DamiaoAddress, 2> pending{};
            std::array<bool, 0x52> seen{};
            unsigned n = 0;
            for (auto [rid, raw] : writes->entries) {
                auto p = damiao_param(rid);
                if (!p || !p->writable || !p->accepts(raw)) {
                    st.last_error = "参数只读或数值越界";
                    return false;
                }
                if (seen[rid])
                    return false;
                seen[rid] = true;
                if (rid == 7)
                    mst = raw;
                if (rid == 8)
                    esc = raw;
                if (esc == mst)
                    return false;
                if (rid == 7 || rid == 8)
                    pending[n++] = {esc, mst};
                q.push({0x55, rid, raw});
            }
            s_.pending_addresses = pending;
        } else if (save)
            q.push({0xaa, 1});
        else if (auto r = std::get_if<DamiaoReadParam>(&c)) {
            if (!damiao_param(r->rid))
                return false;
            q.push({0x33, r->rid});
        } else if (std::holds_alternative<DamiaoSyncEssentials>(c)) {
            q.sync = true;
            for (auto rid : essentials)
                q.push({0x33, rid});
        } else {
            q.read_all = std::holds_alternative<DamiaoReadAllParams>(c);
            if (!q.read_all && !std::holds_alternative<DamiaoReadDiagnostics>(c))
                return false;
            for (auto& p : kDamiaoParamTable)
                if (q.read_all || p.rid >= 0x3b)
                    q.push({0x33, p.rid});
        }
        q.writing = sw || writes || save;
        if (q.sync || q.read_all)
            s_.sync_state = DamiaoSyncState::Syncing;
        queue_ = q;
        st = {.active = true,
              .total = uint16_t(q.count),
              .current_rid = q.front().rid,
              .flash_saved_seq = st.flash_saved_seq};
        return true;
    }
    void cancel() {
        if (queue_.attempts && queue_.front().opcode == 0x55 && queue_.front().rid == 10) {
            s_.mode_uncertain = true;
            s_.mode_synced = false;
        }
        s_.pending_addresses = {};
        queue_ = {};
        s_.param_op.active = false;
        if (s_.sync_state == DamiaoSyncState::Syncing)
            s_.sync_state = DamiaoSyncState::Unsynced;
    }
    void publish(const CanFrame& f, const MotorFeedback* t) {
        TelemetrySample sample{};
        sample.timestamp_us = f.timestamp_us ? f.timestamp_us : telemetry_now_us();
        sample.mode = uint8_t(s_.mode);
        sample.flags =
            (s_.enabled ? unsigned(kTelemetryEnabled) : 0u) | (faulted() ? unsigned(kTelemetryFaulted) : 0u);
        sample.set(0, float(t->pos));
        sample.set(2, float(t->vel));
        sample.set(4, float(t->torque));
        sample.set(6, float(t->t_mos));
        sample.set(7, float(t->t_rotor));
        if (s_.enabled) {
            switch (s_.mode) {
            case DamiaoControlMode::Mit:
                sample.set(1, float(s_.target.p_des));
                sample.set(3, float(s_.target.v_des));
                sample.set(5, float(s_.target.t_ff));
                break;
            case DamiaoControlMode::PosVel:
                sample.set(1, float(s_.pos_vel_target.p_des));
                sample.set(3, float(s_.pos_vel_target.v_des)); // speed limit reference
                // ch 5 (torque_ref) left unset -> clean curve break
                break;
            case DamiaoControlMode::Vel:
                sample.set(3, float(s_.vel_target.v_des));
                // ch 1 & ch 5 left unset
                break;
            case DamiaoControlMode::ForcePos:
                sample.set(1, float(s_.force_pos_target.p_des));
                sample.set(3, float(s_.force_pos_target.v_lim));
                if (s_.has_param(0x3B) && s_.has_param(0x01) && s_.param_float(0x01) > 0.f) {
                    float t_lim =
                        float(s_.force_pos_target.i_lim_pu) * s_.param_float(0x3B) * s_.param_float(0x01);
                    sample.set(5, t_lim);
                }
                break;
            }
        }
        stream_->push(sample); // wait-free, 0 heap allocs
    }

public:
    DamiaoDriver(std::string name, const DamiaoBindConfig& c) : codec_(c.profile) {
        if (name.empty() || !c.tx_id || c.tx_id > 0x4fe || c.rx_id > 0x7fe || c.tx_id == c.rx_id)
            throw std::invalid_argument("Invalid motor binding");
        s_.name = std::move(name);
        s_.profile = c.profile;
        s_.tx_id = c.tx_id;
        s_.rx_id = c.rx_id;
        s_.control_period_us = c.control_period_us;
        s_.disarmed_reason.reserve(96);
        if (c.control_period_us) {
            s_.target.kp = 10;
            s_.target.kd = .5;
        }
        claim();
    }
    std::string_view family_id() const noexcept override { return "damiao"; }
    std::string_view model() const noexcept override { return s_.profile.model; }
    std::string_view name() const noexcept override { return s_.name; }
    std::string binding_summary() const override {
        return std::format("TX 0x{:02X} · RX 0x{:02X}", active_id(), s_.rx_id);
    }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return claims_; }
    bool enabled() const noexcept override { return s_.enabled; }
    bool faulted() const noexcept override {
        return s_.telemetry && damiao_faulted_status(s_.telemetry->status);
    }
    std::string_view fault_text() const noexcept override {
        return faulted() ? damiao_error_text(s_.telemetry->status) : "";
    }
    std::string_view disarmed_reason() const noexcept override { return s_.disarmed_reason; }
    bool matches(const DamiaoBindConfig& c) const {
        return (s_.tx_id & 15) == c.tx_id && s_.rx_id == c.rx_id;
    }
    void configure_bus(bool fd) override { bus_fd_ = fd; }
    uint32_t desired_tick_us() const noexcept override {
        if (enabled() && s_.control_period_us)
            return s_.control_period_us;
        return queue_.count ? 2000 : 0;
    }
    void tick(double dt, TxBusContext& tx) override {
        tick_params(dt, tx);
        if (!enabled() || !s_.control_period_us || faulted())
            return;
        control_elapsed_ += dt * 1e6;
        if (control_elapsed_ + 1e-6 < s_.control_period_us)
            return;
        control_elapsed_ = std::min(control_elapsed_ - s_.control_period_us, double(s_.control_period_us));
        if (!tx.send_immediate(control()))
            throw std::runtime_error("Control batch full");
    }
    bool on_rx_frame(const CanFrame& f, std::string& summary) override {
        if (f.source != FrameSource::Rx || f.extended || f.rtr || f.error)
            return false;
        if (queue_.attempts) {
            auto op = queue_.front();
            bool new_id = op.opcode == 0x55 && op.rid == 7 && f.id == op.raw;
            auto reply = codec_.decode_param_reply(f);
            if ((f.id == s_.rx_id || new_id) && reply && reply->esc_id == op.esc &&
                reply->opcode == op.opcode && reply->rid == op.rid) {
                if (op.opcode == 0xaa)
                    ++s_.param_op.flash_saved_seq;
                else {
                    if ((op.opcode == 0x55 && op.raw != reply->raw_value) ||
                        !damiao_param(op.rid)->accepts(reply->raw_value))
                        return false;
                    accept(op, reply->raw_value);
                }
                finish(true);
                summary.clear();
                if (summary.capacity() >= s_.name.size() + 16)
                    std::format_to(std::back_inserter(summary), "{} Param 0x{:02X} OK", s_.name, op.rid);
                else
                    std::format_to(std::back_inserter(summary), "Param 0x{:02X} OK", op.rid);
                return true;
            }
        }
        if (f.id != s_.rx_id || (f.data[0] & 15) != (s_.tx_id & 15))
            return false;
        auto t = codec_.decode_feedback(f);
        if (!t)
            return false;
        last_feedback_ = f;
        if (faulted() && !damiao_faulted_status(t->status) && s_.disarmed_reason == fault_text())
            s_.disarmed_reason.clear();
        s_.telemetry = t;
        if (faulted()) {
            s_.enabled = false;
            s_.disarmed_reason = fault_text();
        }
        publish(f, &*t);
        summary.clear();
        // Session rows reserve 128 bytes. Do not grow a caller's short buffer on RX.
        if (summary.capacity() >= s_.name.size() + 56)
            std::format_to(std::back_inserter(summary), "{} {:.6f} rad", s_.name, t->pos);
        else
            std::format_to(std::back_inserter(summary), "Damiao #{}", t->motor_id);
        return true;
    }
    bool set_enabled(bool enable, TxBusContext& tx) override {
        if (enable && (faulted() || s_.mode_uncertain || (queue_.count && (queue_.writing || queue_.sync))))
            return false;
        if (!tx.send_immediate(special(enable ? MotorAction::Enable : MotorAction::Disable)))
            return false;
        s_.enabled = enable;
        control_elapsed_ = 0;
        prime(position());
        s_.disarmed_reason.clear();
        return true;
    }
    void disarm(std::string_view reason, bool force, TxBusContext& tx) override {
        cancel();
        bool emit = force || enabled();
        if (enabled())
            s_.disarmed_reason = reason;
        s_.enabled = false;
        prime(position());
        if (emit && !tx.send_immediate(special(MotorAction::Disable)))
            throw std::runtime_error("Disable batch full");
    }
    void on_disconnect() override {
        cancel();
        offline_ = true;
        if (enabled())
            s_.disarmed_reason = "断连已自动失能";
        s_.enabled = false;
        last_feedback_.reset();
        s_.telemetry.reset();
        s_.sync_state = DamiaoSyncState::Unsynced;
        s_.mode_synced = s_.all_params_loaded = false;
        s_.params = {};
        prime(0);
    }
    void on_reconnect() override {
        offline_ = false;
        s_.mode = confirmed_mode_; // An offline preview never changes the wire ID.
        ++s_.connection_epoch;
        stream_->clear();
        if (!s_.disarmed_reason.empty())
            s_.disarmed_reason = "重连已自动失能，需手动重新使能";
    }
    bool apply_command(const std::any& cmd, TxBusContext& tx) override {
        auto c = std::any_cast<DamiaoCommand>(&cmd);
        if (!c)
            return false;
        if (std::holds_alternative<DamiaoClearError>(*c))
            return tx.send_immediate(special(MotorAction::ClearError));
        if (std::holds_alternative<DamiaoSetZero>(*c)) {
            if (!tx.send_immediate(special(MotorAction::SetZero)))
                return false;
            last_feedback_.reset();
            if (s_.telemetry)
                s_.telemetry->pos = 0;
            prime(0);
            return true;
        }
        if (auto l = std::get_if<DamiaoSetSoftLimits>(c)) {
            auto& r = s_.profile.ranges;
            if (!(l->p_max > 0 && l->p_max <= r.p_max && l->v_max > 0 && l->v_max <= r.v_max &&
                  l->t_max > 0 && l->t_max <= r.t_max))
                return false;
            auto& soft = s_.profile.soft_limits;
            soft = {-l->p_max, l->p_max,    -l->v_max,   l->v_max,    -l->t_max,
                    l->t_max,  soft.kp_min, soft.kp_max, soft.kd_min, soft.kd_max};
            codec_.set_soft_limits(soft);
            clamp_targets();
            return true;
        }
        auto send = [&](auto target, auto& field, Mode mode) {
            if (!enabled() || s_.mode != mode)
                return false;
            auto old = field;
            field = target;
            try {
                clamp_targets();
                if (tx.send_immediate(control()))
                    return true;
            } catch (const std::invalid_argument&) {
            }
            field = old;
            return false;
        };
        if (auto t = std::get_if<MotorTarget>(c))
            return send(*t, s_.target, Mode::Mit);
        if (auto t = std::get_if<DamiaoPosVelTarget>(c))
            return send(*t, s_.pos_vel_target, Mode::PosVel);
        if (auto t = std::get_if<DamiaoVelTarget>(c))
            return send(*t, s_.vel_target, Mode::Vel);
        if (auto t = std::get_if<DamiaoForcePosTarget>(c))
            return send(*t, s_.force_pos_target, Mode::ForcePos);
        return enqueue(*c, tx);
    }
    std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept override { return stream_; }
    std::shared_ptr<const void> snapshot() const override { return std::make_shared<const DamiaoState>(s_); }
};
class DamiaoFamily final : public IDeviceFamily {
public:
    std::string_view family_id() const noexcept override { return "damiao"; }
    std::string_view display_name() const noexcept override { return "达妙 Damiao"; }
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
        // DJI rotor bytes and LingKong opcodes can satisfy MIT's weak nibble signature.
        if ((lk::valid_frame(f) && lk::known_command(f.data[0])) ||
            f.id == 0x7ff || (f.id >= 0x201 && f.id <= 0x20b) || !looks_like_damiao_feedback(f))
            return;
        auto id = f.data[0] & 15u;
        for (auto& c : out)
            if (c.family_id == family_id() && c.rx_id == f.id &&
                std::static_pointer_cast<const DamiaoBindConfig>(c.bind_config)->tx_id == id)
                return;
        out.push_back({"damiao", std::format("damiao:{}:{}", id, f.id),
                       std::format("绑定 达妙 #{} (0x{:02X}/0x{:02X})", id, id, f.id),
                       std::format("达妙 #{}", id), "Damiao", f.id, false,
                       std::make_shared<const DamiaoBindConfig>(DeviceProfile::damiao_default(), id, f.id)});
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
        if (f.id != 0x7ff && looks_like_damiao_feedback(f)) {
            auto t = *codec.decode_feedback(f);
            return std::format(
                "达妙 MIT · #{}   状态 0x{:X}\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\n力矩   "
                "{:+.2f} N·m\n温度   {} / {} °C",
                t.motor_id, t.status, t.pos, t.vel, t.torque, t.t_mos, t.t_rotor);
        }
        if (f.id == 0x7ff) {
            if (auto p = codec.decode_param_reply(f))
                return std::format("达妙 #{} · {} · {} · 0x{:08X}", p->esc_id,
                                   p->opcode == 0xaa   ? "保存到 Flash"
                                   : p->opcode == 0x33 ? "读取"
                                                       : "写入",
                                   p->opcode == 0xaa ? "Flash" : damiao_param(p->rid)->key, p->raw_value);
            return {};
        }
        if (f.source == FrameSource::HostTx || f.source == FrameSource::McuSlot) {
            if (f.dlc == 8 &&
                std::all_of(f.data.begin(), f.data.begin() + 7, [](auto b) { return b == 255; }) &&
                f.data[7] >= 251 && f.data[7] <= 254) {
                constexpr const char* actions[] = {"清除错误", "使能", "失能", "设零"};
                return std::string("达妙 · ") + actions[f.data[7] - 251];
            }
            if (f.id >> 8 == 1) {
                if (auto t = codec.decode_pos_vel(f))
                    return std::format("位置速度 · {:.3f} rad · {:.2f} rad/s", t->p_des, t->v_des);
            } else if (f.id >> 8 == 2) {
                if (auto t = codec.decode_vel(f))
                    return std::format("速度 · {:.2f} rad/s", t->v_des);
            } else if (f.id >> 8 == 3) {
                if (auto t = codec.decode_force_pos(f))
                    return std::format("力位混控 · {:.3f} rad · {:.2f} rad/s · {:.1f}%FS", t->p_des, t->v_lim,
                                       100 * t->i_lim_pu);
            } else if (auto t = codec.decode_command(f))
                return std::format("MIT 指令解析\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\nKp {:.1f}    Kd "
                                   "{:.2f}\n力矩   {:+.2f} N·m",
                                   t->p_des, t->v_des, t->kp, t->kd, t->t_ff);
        }
        return {};
    }
};
} // namespace
std::shared_ptr<const IDeviceFamily> make_damiao_family() {
    return std::make_shared<DamiaoFamily>();
}
} // namespace canopy
