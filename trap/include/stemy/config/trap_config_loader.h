#pragma once

#include "stemy/core/status.h"
#include "stemy/genres/trap/trap_parameters.h"

#include <filesystem>

namespace stemy::config {

/// Load Trap parameters from JSON over TrapParameters defaults. Strict: unknown
/// keys are errors. Independent of load_hiphop_config.
[[nodiscard]] Status load_trap_config(const std::filesystem::path& path,
                                      genres::trap::TrapParameters& out);

}  // namespace stemy::config
