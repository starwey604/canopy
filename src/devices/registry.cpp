#include "canopy/devices/cubemars.h"
#include "canopy/devices/dji_rm.h"
#include "canopy/devices/damiao.h"
#include "canopy/devices/lingkong.h"
#include "canopy/devices/robstride.h"
#include <algorithm>
#include <utility>
namespace canopy {
bool TxBusContext::send_immediate(const CanFrame& f) {
    // Spill only immediate frames. Keep shared bytes together until flush,
    // including when a large e-stop exceeds one transport batch.
    if (count_ == 32 && !send_(std::span(batch_).first(std::exchange(count_, 0))))
        return false;
    batch_[count_++] = f;
    return true;
}
bool TxBusContext::stage_shared_slot(uint32_t id, uint8_t offset, std::span<const uint8_t> bytes) {
    if (id > 0x7ff || offset > 8 || bytes.size() > size_t(8 - offset))
        return false;
    for (auto& slot : shared_) {
        if (!slot.active)
            slot = {id, {}, 8, true};
        if (slot.can_id == id) {
            std::ranges::copy(bytes, slot.data.begin() + offset);
            return true;
        }
    }
    return false;
}
bool TxBusContext::flush() {
    auto n = std::exchange(count_, 0);
    for (auto& slot : shared_)
        if (slot.active) {
            auto& f = batch_[n++];
            f = {.id = slot.can_id, .dlc = slot.dlc};
            std::ranges::copy(slot.data, f.data.begin());
            slot.active = false;
        }
    bool complete = !std::exchange(incomplete_, false);
    return (!n || send_(std::span(batch_).first(n))) && complete;
}
void DeviceRegistry::register_family(std::shared_ptr<const IDeviceFamily> f) {
    if (!f || find(f->family_id()))
        throw std::invalid_argument("Invalid or duplicate device family");
    families_.push_back(std::move(f));
}
const IDeviceFamily* DeviceRegistry::find(std::string_view id) const {
    for (auto& f : families_)
        if (f->family_id() == id)
            return f.get();
    return nullptr;
}
void DeviceRegistry::probe_rx(const CanFrame& frame, std::vector<DiscoveryCandidate>& out) const {
    for (auto& f : families_)
        f->probe_rx(frame, out);
}
std::string DeviceRegistry::decode_frame_detail(const CanFrame& frame) const {
    for (auto& f : families_)
        if (auto s = f->decode_frame_detail(frame); !s.empty())
            return s;
    return {};
}
bool DeviceRegistry::decode_frame_summary(const CanFrame& frame, std::string& out) const {
    for (auto& f : families_)
        if (f->decode_frame_summary(frame, out))
            return true;
    return false;
}
const DeviceRegistry& default_device_registry() {
    static const auto registry = [] {
        DeviceRegistry r;
        r.register_family(make_dji_rm_family());
        r.register_family(make_lingkong_family());
        r.register_family(make_cubemars_family());
        r.register_family(make_robstride_family());
        r.register_family(make_cybergear_family());
        r.register_family(make_damiao_family());
        return r;
    }();
    return registry;
}
} // namespace canopy
