// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#pragma once

#include <cstdlib>
#include <stdexcept>
#include <variant>

namespace phaser {
namespace internal {

// Phaser headers are compiled into -fno-exceptions targets (ASIL / DaveOS).
// Keep the throwing form when exceptions are enabled; otherwise abort.
[[noreturn]] inline void FailReadonlyMutation(const char* what) {
#if defined(__cpp_exceptions) && __cpp_exceptions
  throw std::logic_error(what);
#else
  (void)what;
  std::abort();
#endif
}

[[noreturn]] inline void FailBadVariantAccess() {
#if defined(__cpp_exceptions) && __cpp_exceptions
  throw std::bad_variant_access();
#else
  std::abort();
#endif
}

}  // namespace internal
}  // namespace phaser
