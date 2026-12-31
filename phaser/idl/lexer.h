#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace phaser::idl {

enum class Kind { Identifier, Number, String, Symbol, End };

struct Token {
  Kind kind;
  // String literals are decoded individually. All other spellings are raw.
  std::string text;
  // Zero-based, half-open source range, with eight-column tab stops.
  int line, column, end_line, end_column;
  std::string leading, trailing;
  std::vector<std::string> detached;
};

// Includes a final End token. Throws std::runtime_error on a lexical error.
std::vector<Token> Lex(const std::string& filename, std::string_view input);

}  // namespace phaser::idl
