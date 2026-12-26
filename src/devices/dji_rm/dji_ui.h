#pragma once
#include "canopy/ui/device_ui.h"

namespace canopy::ui {
DeviceDetailPanelBase* make_dji_detail_panel(CanopySession&, const DeviceInstanceSnapshot&);
}
