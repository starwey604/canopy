#include "canopy/virtual_wisp_usb.h"
#include "canopy/devices/damiao.h"
namespace canopy {
VirtualCanBus::VirtualCanBus(unsigned hz) {
    add_node(make_virtual_damiao_node(hz));
}
void VirtualCanBus::add_node(std::unique_ptr<IVirtualBusNode> node) {
    if (!node)
        throw std::invalid_argument("Missing virtual node");
    nodes_.push_back(std::move(node));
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
