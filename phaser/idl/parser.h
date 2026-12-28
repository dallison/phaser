#pragma once

#include <functional>
#include <string>
#include <vector>

#include "phaser/idl/wire.h"

namespace phaser::idl {

struct Compilation {
  Request request;
  bool has_proto3_optional = false;
};

// All names are virtual import paths. Throws std::runtime_error with a source
// diagnostic on failure. No plugins are run until the entire graph is valid.
Compilation Compile(
    const std::vector<std::string>& input_names,
    const std::function<std::string(const std::string&)>& read_file);

}  // namespace phaser::idl
