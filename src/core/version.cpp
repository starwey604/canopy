#include "canopy/version.h"

#include <wirelink/version.h>

namespace canopy {

std::string_view wirelink_version() noexcept {
    return WIRELINK_VERSION_STRING;
}

} // namespace canopy
