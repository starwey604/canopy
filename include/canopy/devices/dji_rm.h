#pragma once
#include "canopy/device_driver.h"
#include "canopy/virtual_bus_node.h"
#include <optional>
#include <variant>

namespace canopy {

enum class DjiModel { C610_M2006, C620_M3508, GM6020 };
enum class DjiDriveMode { Current, Voltage };
enum class DjiControlMode { Direct = 0, Velocity = 1, Position = 2, Mit = 3 };
enum class DjiDirectUnit : uint8_t { Native = 0, TorqueNm = 1, Volts = 2 };
// Native = Amps for Current mode, raw (-25000..25000) for GM6020 Voltage (preserves existing tests).
// TorqueNm = N·m (Current mode only). Volts = V (GM6020 Voltage mode only).

struct DjiBindConfig {
    DjiModel model{};
    uint8_t id{1};
    DjiDriveMode drive{DjiDriveMode::Current};
    uint32_t control_period_us{1000};
    std::optional<double> custom_gear_ratio{}; // nullopt => factory gear ratio
    std::optional<double> custom_kt{};         // nullopt => kt_rotor * effective_gear_ratio
};

struct DjiSpec {
    std::string_view name;
    double gear;          // factory gear ratio: 36, 3591/187, 1
    double kt;            // factory output-shaft Kt (N·m/A): 0.18, 0.30, 0.741
    double amps;          // max continuous current (A): 10, 20, 3
    int raw_current;      // raw int16 count at `amps`: 10000, 16384, 16384
    double kt_rotor;      // rotor-shaft Kt = kt / gear
    double r_phase;       // phase resistance (Ohm): 0.461, 0.194, 1.8
    double ke_rotor;      // rotor back-EMF constant (V/(rad/s)): 0.00805, 0.02032, 0.71636
    double v_bus_nominal; // nominal DC bus voltage (V): 24.0
    double rated_torque;  // rated continuous output torque (N·m): 1.0, 3.0, 1.2
    double peak_torque;
    double no_load_rad_s; // approximate no-load output speed (rad/s): 47.1, 49.1, 33.5
};

DjiSpec dji_spec(DjiModel);
TxSlotClaim dji_slot(DjiBindConfig);
uint32_t dji_rx_id(DjiBindConfig);
std::string dji_binding(DjiBindConfig);
std::string_view dji_error(DjiModel, uint8_t);

// Legacy compact tuning struct (kept intact for backward compatibility with existing tests)
struct DjiTuning {
    double pos_kp{}, vel_kp{}, vel_ki{}, vel_kd{}, soft_output_limit{};
};

struct DjiPidParams {
    double kp{};
    double ki{};
    double kd{};
    double integral_limit{};
    double output_limit{};
    double d_filter_alpha{0.0909}; // low-pass alpha in (0, 1]; RC = dt_nom * (1 - alpha) / alpha
};

struct DjiFullTuning {
    DjiPidParams pos;
    DjiPidParams vel;
    double soft_output_limit{}; // Amps (Current) or raw 0..25000 (GM6020 Voltage)
};

struct DjiMitTarget {
    double p_ref{}; // output-shaft target angle (rad)
    double v_ref{}; // output-shaft target angular velocity (rad/s)
    double kp{};    // output-shaft stiffness (N·m/rad)
    double kd{};    // output-shaft damping (N·m·s/rad)
    double t_ff{};  // output-shaft feedforward torque (N·m)
};

struct DjiMitConfig {
    double kp_max{50.0};      // UI Kp ceiling (N·m/rad)
    double kd_max{5.0};       // UI Kd ceiling (N·m·s/rad)
    double torque_limit{};    // MIT output-shaft torque clamp (N·m)
    double r_phase{1.8};      // Phase resistance (Ohm) — used by GM6020 Voltage MIT feedforward
    double ke_rotor{0.71636}; // Back-EMF constant (V/(rad/s)) — used by GM6020 Voltage MIT feedforward
    double v_bus{24.0};       // Nominal bus voltage (V) — used by GM6020 Voltage MIT feedforward
};

struct DjiMechConfig {
    double gear_ratio{};         // effective gear ratio (> 0)
    bool custom_kt_enabled{};    // false => kt_effective = spec.kt_rotor * gear_ratio
    double kt_effective{};       // effective output-shaft Kt (N·m/A)
    double pos_limit_min{-32.0}; // output-shaft soft position min (rad)
    double pos_limit_max{32.0};  // output-shaft soft position max (rad)
    bool soft_pos_limit_active{false};
    double soft_output_limit{}; // Amps (Current) or raw 0..25000 (GM6020 Voltage)
    uint32_t watchdog_ms{200};  // RX feedback timeout (ms); 0 disables host RX watchdog
    double current_limit_a{20}; // Additional Iq and shaft torque ceilings (MIT only on voltage drives).
    double torque_limit_nm{6};
};

struct DjiSetZero {};
struct DjiResetDefaults {};
struct DjiTarget {
    double value;
};

using DjiCommand = std::variant<DjiSetZero, DjiControlMode, DjiTarget, DjiTuning, DjiFullTuning, DjiMitTarget,
                                DjiMitConfig, DjiMechConfig, DjiResetDefaults, DjiDirectUnit, DjiDriveMode>;

struct DjiState {
    DjiBindConfig config;
    DjiTuning tuning; // synced view of full_tuning for backward compatibility
    DjiFullTuning full_tuning;
    DjiMitTarget mit_target;
    DjiMitConfig mit_config;
    DjiMechConfig mech;
    DjiControlMode mode{DjiControlMode::Direct};
    DjiDirectUnit direct_unit{DjiDirectUnit::Native};
    bool measured{};
    uint16_t raw_angle{};
    int16_t rpm{};
    int32_t revolutions{}; // signed multi-turn rotor revolutions = (ticks - zero) / 8192
    int64_t total_ticks{}; // signed rotor encoder ticks since zero
    uint8_t temperature{}, error{};
    double rotor_position{}; // rad (rotor shaft, relative to zero)
    double rotor_velocity{}; // rad/s (rotor shaft)
    double position{};       // rad (output shaft, relative to zero)
    double velocity{};       // rad/s (output shaft)
    double current{};        // A (measured FOC q-axis current)
    double torque{};         // N·m (measured output torque = current * mech.kt_effective)
    double target{};         // active scalar target (Direct / Velocity / Position)
    double command{};        // active raw-unit or Amp command staged to ESC (A or raw for Voltage)
    double command_amps{};   // commanded current (A) — estimated I_cmd for GM6020 Voltage MIT
    double command_volts{};  // commanded voltage (V) — valid for GM6020 Voltage mode
    double command_torque{}; // commanded output torque (N·m)
    double pos_ref{};        // effective position reference (rad)
    double vel_ref{};        // effective velocity reference (rad/s)
    int16_t raw_tx_cmd{};    // exact int16 staged onto CAN bus
    bool current_no_response{false}; // GM6020 current command ignored; latched across disarm
};
std::shared_ptr<const IDeviceFamily> make_dji_rm_family();
class VirtualDjiNode : public IVirtualBusNode {
public:
    virtual bool inject_fault(uint32_t rx_id, uint8_t error) = 0;
    virtual bool set_gm_mode(uint8_t id, DjiDriveMode) = 0;
    virtual uint64_t voltage_warnings() const = 0;
};
std::unique_ptr<VirtualDjiNode>
make_virtual_dji_bus_node(unsigned hz = 25, std::vector<DjiBindConfig> configs = {{DjiModel::C610_M2006, 1},
                                                                                  {DjiModel::C620_M3508, 2},
                                                                                  {DjiModel::GM6020, 1}});
} // namespace canopy
