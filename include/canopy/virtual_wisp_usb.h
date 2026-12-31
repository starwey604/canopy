#pragma once
#include "canopy/usb_transport.h"
#include "canopy/test_gate.h"
#include "canopy/devices/dji_rm.h"
#include <optional>

namespace canopy {
enum class VirtualProfile { WispCanFd, GenericGsUsb };
// Single-owner bus, advanced by the virtual adapter's clock.
class VirtualCanBus {
public:
    void advance(double seconds);
    std::optional<CanFrame> transmit(const CanFrame&);
    CanFrame feedback(uint8_t motor_id) const;
    explicit VirtualCanBus(unsigned telemetry_hz = 25);
    void add_node(std::unique_ptr<IVirtualBusNode>);
    void transmit(const CanFrame&, const IVirtualBusNode::Emit&);
    void poll_periodic(double now_s, const IVirtualBusNode::Emit&);
    bool inject_lingkong_fault(uint8_t node_id, uint16_t error_mask);
    bool inject_robstride_fault(uint8_t motor_id, uint32_t fault_mask, uint32_t warning_mask = 0);
    bool inject_cubemars_fault(uint8_t drive_id, uint8_t error_code);
    bool inject_dji_fault(uint32_t rx_id, uint8_t error_code);
    bool set_dji_gm6020_mode(uint8_t id, DjiDriveMode mode);
    uint64_t dji_voltage_warnings() const;
    void set_telemetry_hz(unsigned);
    void disarm();
    uint64_t transmissions() const { return transmissions_; }

private:
    std::vector<std::unique_ptr<IVirtualBusNode>> nodes_;
    uint64_t transmissions_{};
};
class VirtualWispUsbDevice {
public:
    explicit VirtualWispUsbDevice(VirtualProfile profile = VirtualProfile::WispCanFd,
                                  unsigned telemetry_hz = 25);
    ~VirtualWispUsbDevice();
    VirtualWispUsbDevice(const VirtualWispUsbDevice&) = delete;
    VirtualWispUsbDevice& operator=(const VirtualWispUsbDevice&) = delete;
    AdapterDescriptor descriptor() const;
    std::shared_ptr<IUsbDeviceHandle> open();
    bool present() const;
    bool identifying() const;
    TestGate& gate();
    uint64_t bus_tx_count() const;
    bool inject_dji_fault(uint32_t rx_id, uint8_t error_code);
    bool set_dji_gm6020_mode(uint8_t id, DjiDriveMode mode);
    uint64_t dji_voltage_warnings() const;
    void set_telemetry_hz(unsigned);
    void add_node(std::unique_ptr<IVirtualBusNode>);
    void inject_bus_off(bool);
    void inject_error_counters(uint8_t tec, uint8_t rec);
    void inject_rx_overruns(uint32_t delta);
    void inject_rx_drop_every(uint32_t n);
    void simulate_usb_disconnect();
    void simulate_usb_reconnect();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
class VirtualUsbTransport final : public IUsbTransport {
public:
    VirtualUsbTransport();
    explicit VirtualUsbTransport(std::shared_ptr<VirtualWispUsbDevice>);
    std::vector<AdapterDescriptor> enumerate() override;
    std::shared_ptr<IUsbDeviceHandle> open(const std::string&) override;
    std::shared_ptr<VirtualWispUsbDevice> device(const std::string& id = "virtual://wispcan-fd") const;

private:
    std::vector<std::shared_ptr<VirtualWispUsbDevice>> devices_;
};
} // namespace canopy
