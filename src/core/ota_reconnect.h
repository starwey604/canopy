#pragma once
#include "canopy/can_types.h"
#include "canopy/version.h"
#include <vector>

namespace canopy {
// USB may enumerate even when the kernel owns IF0. Keep SocketCAN as a
// second candidate if claiming gs_usb fails. Never guess from an empty serial.
inline std::vector<AdapterDescriptor> ota_candidates(const AdapterDescriptor& previous,
                                                     const std::vector<AdapterDescriptor>& present) {
    std::vector<AdapterDescriptor> candidates;
    for (const auto& d : present)
        if (d.id == previous.id)
            candidates.push_back(d);
    if (previous.vid != wisp_usb_vid || previous.serial.empty() ||
        previous.kind == BackendKind::VirtualWispCanFd)
        return candidates;
    for (auto kind : {BackendKind::UsbWispNative, BackendKind::UsbGsUsb, BackendKind::SocketCan})
        for (const auto& d : present)
            if (d.kind == kind && d.vid == previous.vid && d.serial == previous.serial &&
                d.pid == (kind == BackendKind::UsbWispNative ? wisp_native_pid : wisp_usb_pid) &&
                d.id != previous.id && d.has_wisp_ext)
                candidates.push_back(d);
    return candidates;
}
}
