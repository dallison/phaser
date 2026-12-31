// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#include <exception>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "phaser/compiler/gen.h"
#include "phaser/idl/wire.h"

int main(int argc, char**) {
  if (argc != 1) {
    std::cerr << "protoc-gen-phaser expects a plugin request on stdin\n";
    return 1;
  }
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);
  try {
    std::string input;
    char block[65536];
    do {
      std::cin.read(block, sizeof(block));
      input.append(block, static_cast<size_t>(std::cin.gcount()));
    } while (std::cin);
    if (std::cin.bad() || !std::cin.eof()) {
      std::cerr << "protoc-gen-phaser: failed to read request\n";
      return 1;
    }
    const auto request = phaser::idl::DecodeRequest(input);
    const auto response = phaser::Generate(request);
    std::cout << phaser::idl::EncodeResponse(response) << std::flush;
    return std::cout ? 0 : 1;
  } catch (const std::exception& e) {
    std::cerr << "protoc-gen-phaser: " << e.what() << '\n';
    return 1;
  }
}
