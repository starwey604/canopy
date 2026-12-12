#pragma once
#include "canopy/can_types.h"
#include <wisp_ext.h>
#include <algorithm>
namespace canopy {
inline bool valid_period(uint32_t us) { return us >= 500 && us <= 10000000; }
inline CanFrame slot_frame(const sched_set_request_t& c) {
    CanFrame f{.id = c.can_id,
               .extended = bool(c.flags & WISP_SLOT_IDE),
               .fd = bool(c.flags & WISP_SLOT_FDF),
               .brs = bool(c.flags & WISP_SLOT_BRS),
               .rtr = bool(c.flags & WISP_SLOT_RTR),
               .dlc = can_dlc_to_len(c.dlc),
               .source = FrameSource::McuSlot,
               .slot_index = int8_t(c.slot)};
    if (!f.rtr)
        std::copy_n(c.data.data, f.dlc, f.data.begin());
    return f;
}
inline sched_set_request_t slot_request(uint8_t slot, const CanFrame& f, uint32_t period_us) {
    sched_set_request_t c{};
    c.slot = slot;
    c.can_id = f.id;
    c.period_us = period_us;
    c.flags = WISP_SLOT_ENABLED | (f.extended ? WISP_SLOT_IDE : 0) | (f.fd ? WISP_SLOT_FDF : 0) |
              (f.brs ? WISP_SLOT_BRS : 0) | (f.rtr ? WISP_SLOT_RTR : 0);
    c.dlc = can_len_to_dlc(f.dlc);
    if (!f.rtr) {
        c.data.length = can_dlc_to_len(c.dlc);
        std::copy_n(f.data.begin(), f.dlc, c.data.data);
    }
    return c;
}
} // namespace canopy
