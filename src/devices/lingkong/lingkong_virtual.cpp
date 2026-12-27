#include "canopy/devices/lingkong.h"
#include <algorithm>
#include <bit>

namespace canopy {
namespace {
using Protocol = LingKongProtocol;
using lk::put16;
using lk::put32;

struct Motor {
    uint8_t factory_id, id;
    Protocol protocol;
    double gear;
    bool on{}, released{}, extended{}, different_ack{};
    uint16_t errors{};
    std::array<lk::Param, 256> ram{}, flash{};
    std::array<lk::Runtime, 39> runtime{};
    // Motor-side degrees and degrees/s. Physical angle survives changes of origin.
    double angle{}, origin{}, speed{}, output{}, target{}, limit{};
    uint32_t saved_zero{}, single{};
    uint8_t mode{};
    explicit Motor(uint8_t n)
        : factory_id(n), id(n), protocol(n == 3 ? Protocol::V236 : Protocol::V240), gear(n == 2 ? 10 : 1) {
        defaults();
        flash = ram;
        boot();
    }
    bool legacy() const { return protocol == Protocol::V236; }
    bool brake() const { return !legacy() && ram[0x50].raw == 2; }
    void defaults() {
        ram = {};
        for (auto& m : lk::parameters(protocol)) {
            ram[m.id] = {m.id, uint32_t(std::max(0., m.min)), {}, m.type};
        }
        if (legacy()) {
            ram[10].raw = factory_id;
            ram[11].raw = 2;
            ram[13].raw = 4;
            ram[0xe0].raw = 850;
            ram[0xe2].raw = 360000;
            ram[0xe4].raw = INT32_MAX;
            for (int i : {0xa0, 0xa4, 0xa8})
                ram[i].pid = {100, 5, 0};
        } else {
            ram[0].raw = factory_id;
            ram[1].raw = 2;
            ram[6].raw = 4;
            ram[0x37].raw = 90;
            ram[0x38].raw = 85;
            ram[0x39].raw = 1800;
            ram[0x3a].raw = 5400;
            ram[0x50].raw = factory_id == 2 ? 2 : 1;
            for (int i : {0x73, 0x78, 0x7d}) {
                ram[i].raw = 100;
                ram[i + 1].raw = 5;
            }
            ram[0x8c].raw = 2000;
            ram[0x8e].raw = 600000;
            ram[0x90].raw = 1000000;
            ram[0xa0].raw = ram[0xa2].raw = std::bit_cast<uint32_t>(.01f);
            ram[0xa4].raw = std::bit_cast<uint32_t>(33.f / 4096);
            ram[0xab].raw = 28;
            ram[0xbe].raw = gear;
            ram[0xbf].raw = 1;
            ram[0xc0].raw = factory_id == 2 ? 2 : 1;
            ram[0xc7].raw = ram[0xc9].raw = 1000;
            ram[0xc8].raw = ram[0xca].raw = 1;
        }
    }
    void stop() {
        mode = 0;
        output = speed = target = limit = 0;
    }
    void boot() {
        stop();
        on = released = false;
        errors = 0;
        ram = flash;
        id = ram[legacy() ? 10 : 0].raw;
        if (!id)
            id = factory_id;
        extended = !legacy() && ram[8].raw;
        different_ack = !legacy() && ram[2].raw;
        origin = saved_zero * 360. * gear / 65536;
        for (auto sel : lk::selectors) {
            auto& r = runtime[sel];
            r = {sel};
            if (sel <= 12) {
                int base = 0x73 + 5 * (sel - 10);
                r.pid = legacy() ? ram[0xa0 + 4 * (sel - 10)].pid
                                 : lk::Pid{uint16_t(ram[base].raw), uint16_t(ram[base + 1].raw), 0};
            } else {
                constexpr unsigned old[]{0xe0, 0xe2, 0xe4, 0xea, 0xec};
                auto v = ram[legacy() ? old[(sel - 30) / 2] : 0x8c + sel - 30].value();
                if (sel == 34 && !legacy())
                    v *= 100;
                r.limit = int32_t(std::clamp(v, double(INT32_MIN), double(INT32_MAX)));
            }
        }
    }
    double position() const { return angle - origin; }
    uint16_t count(double degrees) const { return uint16_t(std::llround(degrees * 65536 / (360 * gear))); }
    void step(double dt) {
        if (!on || !mode || errors || (brake() && !released))
            return;
        double cap = std::abs(double(runtime[32].limit)) * .01;
        double max_out = legacy() ? 850 : 2048;
        double desired;
        if (mode <= 0xa1)
            desired = target * cap / max_out;
        else if (mode == 0xa2)
            desired = target;
        else {
            if (limit > 0)
                cap = std::min(cap, limit);
            double range = std::abs(double(runtime[34].limit)) * .01;
            desired = (std::clamp(target, -range, range) - position()) * 10;
        }
        desired = std::clamp(desired, -cap, cap);
        double drive = mode == 0xa2 && limit ? limit : std::abs(double(runtime[30].limit));
        double effort =
            mode <= 0xa1 ? target : std::clamp((desired - speed) * 2 + desired * .1, -drive, drive);
        output += (effort - output) * (-std::expm1(-dt / .008));
        double change = (desired - speed) * (-std::expm1(-dt / .035));
        double accel = mode <= 0xa1 ? max_out : drive;
        speed += std::clamp(change, -accel * dt * 80, accel * dt * 80);
        angle += speed * dt;
    }
    void move(const CanFrame& f) {
        auto op = f.data[0];
        auto raw = int32_t(lk::u32(f, 4));
        limit = 0;
        if (op <= 0xa1) {
            int cap = legacy() ? 850 : 2048;
            target = std::clamp(int(int16_t(lk::u16(f, 4))), -cap, cap);
        } else if (op == 0xa2) {
            target = raw * .01;
            limit = std::abs(int(int16_t(lk::u16(f, 2))));
        } else {
            if (!(op & 1))
                limit = lk::u16(f, 2);
            if (op <= 0xa4)
                target = raw * .01;
            else if (op <= 0xa6) {
                // Repeated single-turn targets do not request another revolution.
                auto next = lk::u32(f, 4);
                if ((mode != 0xa5 && mode != 0xa6) || single != next) {
                    single = next;
                    double span = 360 * gear;
                    double delta = std::fmod(next * .01 - std::round(position() * 100) * .01, span);
                    if (f.data[1] && delta > 0)
                        delta -= span;
                    if (!f.data[1] && delta < 0)
                        delta += span;
                    target = position() + delta;
                }
            } else
                target = position() + raw * .01;
        }
        mode = op;
    }
    uint32_t product(uint16_t key) const {
        if (key == 0xe000)
            return factory_id;
        if (key == 0xe041)
            return 300;
        if (key >= 0xe040)
            return 240;
        if (key >= 0xe030)
            return 0x12003400u + (key - 0xe030) * 256 + factory_id;
        std::string_view name = key >= 0xe020 ? (factory_id == 1 ? "MF9015-18bit-CAN" : "MG4010E-i10B")
                                              : (factory_id == 1 ? "DF70C7-V2.40" : "DG40C7-V2.40");
        uint32_t raw = 0;
        for (size_t i = 0; i < 4; ++i) {
            auto k = 4 * (key & 15) + i;
            if (k < name.size())
                raw |= uint32_t(name[k]) << (8 * i);
        }
        return raw;
    }
    bool parameter(const CanFrame& f, CanFrame& r) {
        auto op = f.data[0];
        if (op == 0x44) {
            auto save = lk::request(op, protocol);
            if (!std::equal(f.data.begin(), f.data.begin() + 8, save.data.begin()))
                return false;
            flash = ram;
            r = save;
            if (legacy())
                r.data[2] = 1;
            return true;
        }
        auto v = lk::decode_param(f, protocol);
        auto m = lk::parameter(protocol, v.id);
        auto fail = [&](lk::Status status) {
            r.data[1] = uint8_t(status) << 4;
            put16(r, 2, v.id);
            return !legacy();
        };
        if (v.status != lk::Status::Ok)
            return fail(lk::Status::Format);
        if (!m)
            return fail(lk::Status::NotFound);
        if (v.type != m->type)
            return fail(lk::Status::TypeMismatch);
        if (op == 0x42) {
            if (!m->writable)
                return fail(lk::Status::ReadOnly);
            if (!v.in_range(*m, legacy()))
                return fail(lk::Status::OutOfRange);
            ram[v.id] = v;
        }
        if (v.id >= 0xe000)
            v.raw = product(v.id);
        else
            v = ram[v.id];
        r = lk::param(protocol, v, true);
        r.data[0] = op;
        return true;
    }
    bool handle(const CanFrame& f, CanFrame& r) {
        auto& d = f.data;
        auto op = d[0];
        r = {.dlc = 8, .data = {op}};
        if (op == 0x40 || op == 0x42 || op == 0x44)
            return parameter(f, r);
        if (op == 0xc0 || op == 0xc1) {
            if (!std::ranges::contains(lk::selectors, d[1]))
                return false;
            auto& v = runtime[d[1]];
            if (op == 0xc1)
                v = lk::decode_runtime(f);
            r = lk::runtime(v, true);
            r.data[0] = op;
            return true;
        }
        if (op >= 0xa0 && op <= 0xa8) {
            if (!on || errors || (op == 0xa0 && !legacy()) || (op == 0xa1 && legacy()))
                return false;
            move(f);
        } else {
            auto expected = lk::request(op, protocol, d[1]);
            if (!std::equal(d.begin(), d.begin() + 8, expected.data.begin()))
                return false;
        }
        auto& b = r.data;
        if (lk::state2_command(op)) {
            b[1] = 28;
            put16(r, 2, std::lround(output));
            put16(r, 4, std::lround(speed));
            put16(r, 6, count(position()));
            return true;
        }
        switch (op) {
        case 0x80:
            on = false;
            released = false;
            stop();
            break;
        case 0x81:
            stop();
            break;
        case 0x88:
            if (!errors)
                on = true;
            break;
        case 0x8c:
            if (!brake() || (d[1] > 1 && d[1] != 0x10))
                return false;
            if (d[1] != 0x10) {
                released = d[1];
                if (!released)
                    stop();
            }
            b[1] = released;
            break;
        case 0x9b:
            errors = 0;
            [[fallthrough]];
        case 0x9a:
            b[1] = 28;
            put16(r, 2, 2400);
            put16(r, 4, std::lround(output * .25));
            b[6] = legacy() ? (on ? 0 : 0x10) : errors ? 0x10 | (errors >> 8) : on ? 0x30 : 0x20;
            b[7] = uint8_t(errors);
            break;
        case 0x9d: {
            if (legacy())
                return false;
            b[1] = 28;
            int ia = std::lround(output);
            put16(r, 2, ia);
            put16(r, 4, -ia / 2);
            put16(r, 6, -ia + ia / 2);
            break;
        }
        case 0x90:
            if (legacy()) {
                put16(r, 2, count(position()));
                put16(r, 4, count(angle));
                put16(r, 6, saved_zero);
            } else {
                if (d[1] > 1)
                    return false;
                b[1] = d[1];
                put32(r, 4, count(d[1] ? angle : position()));
            }
            break;
        case 0x92: {
            uint64_t value = std::llround(position() * 100);
            for (int i = 1; i < 8; ++i)
                b[i] = uint8_t(value >> (8 * (i - 1)));
            break;
        }
        case 0x94: {
            auto span = std::llround(36000 * gear);
            put32(r, 4, (std::llround(position() * 100) % span + span) % span);
            break;
        }
        case 0x93:
        case 0x95:
            stop();
            origin = angle;
            break;
        case 0x19:
            stop();
            saved_zero = count(angle);
            put32(r, 4, saved_zero);
            if (!legacy())
                ram[0xcc].raw = flash[0xcc].raw = saved_zero;
            break;
        case 0x18:
        case 0x1b:
            stop();
            if (legacy()) {
                if (op == 0x1b)
                    return false;
                put32(r, 1, 0x12345);
                put16(r, 5, 1000);
                b[7] = 1;
            } else {
                if (op == 0x18) {
                    put16(r, 2, 1234);
                    ram[0xc6].raw = flash[0xc6].raw = 1234;
                }
                auto flag = op == 0x18 ? 0xc8 : 0xca;
                ram[flag].raw = flash[flag].raw = 1;
                put16(r, 4, 1000);
                b[6] = 1;
            }
            break;
        case 0x20:
            if (factory_id != 2)
                return false;
            ram[0xd9].raw = flash[0xd9].raw = count(angle);
            ram[0xda].raw = flash[0xda].raw = 1;
            put16(r, 4, count(angle));
            b[6] = 1;
            break;
        case 0x48:
        case 0x4a: {
            if (legacy())
                return false;
            auto previous = ram;
            defaults();
            for (auto& m : lk::parameters(protocol))
                if ((m.id >= 0xc4) != (op == 0x4a))
                    ram[m.id] = previous[m.id];
            if (op == 0x4a)
                saved_zero = 0;
            flash = ram;
            break;
        }
        case 7:
            boot();
            return false;
        default:
            return false;
        }
        return true;
    }
};
class Node final : public VirtualLingKongBusNode {
    std::array<Motor, 3> motors_{Motor(1), Motor(2), Motor(3)};

public:
    bool inject_fault(uint8_t id, uint16_t mask) override {
        for (auto& m : motors_)
            if (m.id == id) {
                m.errors = mask & (m.legacy() ? 0xff : 0xfff);
                if (m.errors) {
                    m.stop();
                    m.on = false;
                }
                return true;
            }
        return false;
    }
    void advance(double dt) override {
        while (dt > 0) {
            auto step = std::min(dt, .005);
            for (auto& m : motors_)
                m.step(step);
            dt -= step;
        }
    }
    void disarm() override {
        for (auto& m : motors_) {
            m.stop();
            m.on = m.released = false;
        }
    }
    void poll_periodic(double, const Emit&) override {}
    void on_tx(const CanFrame& f, const Emit& emit) override {
        if (!lk::valid_frame(f))
            return;
        for (auto& m : motors_) {
            if (f.id != 0x140u + m.id || f.extended != m.extended)
                continue;
            CanFrame r;
            if (!m.handle(f, r))
                continue;
            r.id = f.id + (m.different_ack ? 0x40 : 0);
            r.extended = f.extended;
            emit(r);
        }
    }
};
} // namespace
std::unique_ptr<VirtualLingKongBusNode> make_virtual_lingkong_bus_node() {
    return std::make_unique<Node>();
}
} // namespace canopy
