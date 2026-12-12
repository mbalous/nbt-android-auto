// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
#ifndef NBT_PATHS_HPP
#define NBT_PATHS_HPP

#include <stdio.h>
#include <unistd.h>

namespace nbt {

// Keep the vendored core's existing marker lookup locations.
inline bool flagSet(const char* name) {
    char path[160];
    snprintf(path, sizeof(path), "/var/opt/aa/%s", name);
    if (access(path, F_OK) == 0) return true;
    snprintf(path, sizeof(path), "/opt/aa/%s", name);
    return access(path, F_OK) == 0;
}

} // namespace nbt

#endif // NBT_PATHS_HPP
