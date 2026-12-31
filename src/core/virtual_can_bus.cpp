#include "canopy/virtual_wisp_usb.h"
#include "canopy/devices/cubemars.h"
#include "canopy/devices/damiao.h"
#include "canopy/devices/lingkong.h"
#include "canopy/devices/robstride.h"
namespace canopy {
VirtualCanBus::VirtualCanBus(unsigned hz) {
    add_node(make_virtual_damiao_node(hz));
    add_node(make_virtual_dji_bus_node(hz));
    add_node(make_virtual_lingkong_bus_node());
    add_node(make_virtual_robstride_bus_node());
    add_node(make_virtual_cubemars_bus_node());
}
void VirtualCanBus::add_node(std::unique_ptr<IVirtualBusNode> node) {
    if (!node)
        throw std::invalid_argument("Missing virtual node");
    nodes_.push_back(std::move(node));
}
bool VirtualCanBus::inject_robstride_fault(uint8_t id, uint32_t fault, uint32_t warning) {
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualRobStrideBusNode*>(n.get()); d && d->inject_fault(id, fault, warning))
            return true;
    return false;
}
bool VirtualCanBus::inject_cubemars_fault(uint8_t drive_id, uint8_t error_code) {
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualCubeMarsBusNode*>(n.get()); d && d->inject_fault(drive_id, error_code))
            return true;
    return false;
}
bool VirtualCanBus::inject_lingkong_fault(uint8_t node_id, uint16_t error_mask) {
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualLingKongBusNode*>(n.get()); d && d->inject_fault(node_id, error_mask))
            return true;
    return false;
}
bool VirtualCanBus::inject_dji_fault(uint32_t rx_id, uint8_t code) {
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualDjiNode*>(n.get()); d && d->inject_fault(rx_id, code))
            return true;
    return false;
}
bool VirtualCanBus::set_dji_gm6020_mode(uint8_t id, DjiDriveMode mode) {
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualDjiNode*>(n.get()); d && d->set_gm_mode(id, mode))
            return true;
    return false;
}
uint64_t VirtualCanBus::dji_voltage_warnings() const {
    uint64_t count = 0;
    for (auto& n : nodes_)
        if (auto* d = dynamic_cast<VirtualDjiNode*>(n.get()))
            count += d->voltage_warnings();
    return count;
}
void VirtualCanBus::advance(double dt) {
    for (auto& n : nodes_)
        n->advance(dt);
}
void VirtualCanBus::disarm() {
    for (auto& n : nodes_)
        n->disarm();
}
void VirtualCanBus::set_telemetry_hz(unsigned hz) {
    for (auto& n : nodes_)
        n->set_telemetry_hz(hz);
}
void VirtualCanBus::poll_periodic(double now, const IVirtualBusNode::Emit& emit) {
    for (auto& n : nodes_)
        n->poll_periodic(now, emit);
}
void VirtualCanBus::transmit(const CanFrame& f, const IVirtualBusNode::Emit& emit) {
    ++transmissions_;
    for (auto& n : nodes_)
        n->on_tx(f, emit);
}
std::optional<CanFrame> VirtualCanBus::transmit(const CanFrame& f) {
    std::optional<CanFrame> first;
    transmit(f, [&](const auto& response) {
        if (!first)
            first = response;
    });
    return first;
}
} // namespace canopy
