#pragma once
#include "canopy/socketcan_backend.h"
#include "canopy/slcan_backend.h"
#if CANOPY_HAS_VIRTUAL_BACKEND
#include "canopy/virtual_wisp_usb.h"
#else
namespace canopy {
class VirtualWispUsbDevice;
}
#endif
#include <wisp_ext.h>
#include "canopy/devices/damiao.h"
#include <functional>
#include <compare>

namespace canopy {
struct FrameKey {
    uint32_t id;
    bool extended;
    FrameSource source;
    int8_t slot_index;
    auto operator<=>(const FrameKey&) const = default;
};
struct AggregatedFrameRow {
    FrameKey key{};
    CanFrame latest;
    uint64_t count{};
    double period_ms{};
    std::array<uint64_t, 64> byte_changed_us{}; // host steady clock, in microseconds
    std::string decoded_summary;
};
struct BusSample {
    double load_percent{}, rx_fps{}, tx_fps{};
};
struct SlotConfig {
    CanFrame frame;
    uint32_t period_us{};
};
struct SlotState {
    SlotConfig cfg;
    bool active{};
    uint32_t tx_ok{}, tx_err{};
};
struct DiscoveredDevice {
    uint32_t master_id;
    uint8_t motor_id;
};
struct MotorInstance {
    uint64_t instance_id{};
    std::string name;
    DeviceProfile profile;
    uint32_t tx_id{}, rx_id{};
    bool enabled{};
    std::string disarmed_reason;
    MotorTarget target;
    std::optional<MotorFeedback> telemetry;
};
enum class OtaPhase { Idle, Uploading, Rebooting, Verified, Aborted, Failed };
struct SessionSnapshot {
    bool connected{}, channel_started{}, has_wisp_ext{}, mcu_scheduler{}, shutdown_complete{};
    bool is_wisp_native{}, clock_synced{};
    std::string device_alias;
    double clock_rms_us{}, clock_slope_ppm{};
    AdapterDescriptor adapter;
    CanBitrateConfig config;
    capabilities_t capabilities{};
    device_info_t device_info{};
    link_diag_t diag{};
    ota_info_response_t ota_info{};
    OtaPhase ota_phase{};
    size_t ota_written{}, ota_total{};
    uint64_t estop_count{}, host_rx_drops{}, trace_size{};
    uint64_t capture_epoch{}, trace_sequence{}; // sequence restarts on clear/attach
    std::string banner;
    std::vector<AggregatedFrameRow> rows;
    std::vector<DiscoveryCandidate> discoveries;
    std::vector<DeviceInstanceSnapshot> devices;
    std::vector<DiscoveredDevice> discovered_devices;
    std::vector<MotorInstance> motors;
    std::array<SlotState, 8> slots{};
    std::array<BusSample, 60> sparkline{}; // oldest first, one sample per second
};
class CanopySession {
public:
    explicit CanopySession(std::shared_ptr<IUsbTransport> usb = {},
                           std::shared_ptr<VirtualWispUsbDevice> demo = {},
                           std::shared_ptr<ISocketCanBackend> socket = {}, size_t trace_capacity = 50000,
                           std::shared_ptr<ISlcanBackend> slcan = {},
                           DeviceRegistry registry = default_device_registry());
    ~CanopySession();
    std::vector<AdapterDescriptor> enumerate_adapters() const;
    std::shared_ptr<VirtualWispUsbDevice>
    virtual_device(const std::string& id = "virtual://wispcan-fd") const;
    bool connect(const std::string& id, CanBitrateConfig = {});
    void disconnect();
    void request_shutdown();
    SessionSnapshot snapshot() const;
    std::shared_ptr<const TelemetryStream> device_telemetry(uint64_t instance_id) const;
    const DeviceRegistry& device_registry() const noexcept;
    // Invoked on the owner thread, outside locks. Post to the UI rather than waiting for it.
    void set_notify_callback(std::function<void()>);
    std::vector<CanFrame> trace(size_t latest = 50000) const;
    // Read retained frames (after, through.trace_sequence] in the same capture epoch.
    std::vector<CanFrame> trace_since(uint64_t after, const SessionSnapshot& through) const;
    void clear_frames();
    bool send_frame(CanFrame);
    bool configure_slot(uint8_t slot, SlotConfig);
    bool control_slots(sched_action_t action, uint8_t mask);
    bool refresh_scheduler();
    uint64_t bind_device(std::string_view family_id, std::string name, std::any config);
    uint64_t bind_discovery(const DiscoveryCandidate&);
    bool unbind_device(uint64_t);
    bool set_device_enabled(uint64_t, bool);
    bool send_device_command(uint64_t, std::any);
    uint64_t bind_motor(std::string name, DeviceProfile profile, uint32_t tx_id, uint32_t rx_id);
    bool unbind_motor(uint64_t instance_id);
    bool set_motor_enabled(uint64_t, bool);
    bool set_motor_zero(uint64_t);
    bool set_motor_target(uint64_t, MotorTarget);
    bool trigger_estop();
    bool set_device_alias(const std::string& alias);
    bool identify_device(uint16_t duration_ms = 3000);
    bool sync_device_clock();
    bool start_ota(std::vector<uint8_t> image_bytes, bool permanent = false, bool auto_stop_can = false);
    bool start_ota(std::vector<uint8_t> image_bytes, bool permanent, bool auto_stop_can,
                   uint16_t expected_pid);
    bool confirm_ota();
    void abort_ota();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace canopy
