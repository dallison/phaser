#include "phaser/idl/lexer.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace phaser::idl {
namespace {

bool Digit(char c) { return c >= '0' && c <= '9'; }

bool IdentifierStart(char c) {
  return c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

int HexValue(char c) {
  if (Digit(c)) return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool HorizontalSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

void AppendUtf8(uint32_t value, std::string& out) {
  if (value < 0x80) {
    out += static_cast<char>(value);
    return;
  }
  if (value < 0x800) {
    out += static_cast<char>(0xc0 | (value >> 6));
  } else {
    if (value < 0x10000) {
      out += static_cast<char>(0xe0 | (value >> 12));
    } else {
      out += static_cast<char>(0xf0 | (value >> 18));
      out += static_cast<char>(0x80 | ((value >> 12) & 0x3f));
    }
    out += static_cast<char>(0x80 | ((value >> 6) & 0x3f));
  }
  out += static_cast<char>(0x80 | (value & 0x3f));
}

class Lexer {
 public:
  Lexer(const std::string& filename, std::string_view input)
      : filename_(filename), input_(input) {}

  std::vector<Token> Run() {
    if (input_.substr(0, 3) == "\xef\xbb\xbf") {
      input_.remove_prefix(3);
      column_ = 3;
    }
    std::vector<Token> tokens;
    do {
      Token token{};
      Comments(tokens.empty() ? nullptr : &tokens.back(), token);
      token.line = line_;
      token.column = column_;
      ReadToken(token);
      token.end_line = line_;
      token.end_column = column_;
      tokens.push_back(std::move(token));
    } while (tokens.back().kind != Kind::End);
    return tokens;
  }

 private:
  [[noreturn]] void Error(const char* reason) const {
    throw std::runtime_error(filename_ + ":" + std::to_string(line_ + 1) + ":" +
                             std::to_string(column_ + 1) + ": " + reason);
  }

  char Peek(std::size_t offset = 0) const {
    return offset < input_.size() ? input_[offset] : '\0';
  }

  char Take() {
    char c = input_.front();
    input_.remove_prefix(1);
    if (c == '\n') {
      ++line_;
      column_ = 0;
    } else if (c == '\t') {
      column_ += 8 - column_ % 8;
    } else {
      ++column_;
    }
    return c;
  }

  void Space() {
    while (HorizontalSpace(Peek()) || Peek() == '\n') Take();
  }

  bool AtComment() const {
    return Peek() == '/' && (Peek(1) == '/' || Peek(1) == '*');
  }

  void BlockComment(std::string& text) {
    Take();
    Take();
    while (Peek() != '*' || Peek(1) != '/') {
      if (!Peek()) Error("unterminated block comment");
      if (Peek() == '/' && Peek(1) == '*') Error("nested block comment");
      text += Take();
      if (text.back() == '\n') {
        // Strip indentation and a single decorative star on continuation lines.
        while (HorizontalSpace(Peek())) Take();
        if (Peek() == '*' && Peek(1) != '/') Take();
      }
    }
    Take();
    Take();
  }

  void Comments(Token* previous, Token& next) {
    Space();
    while (AtComment()) {
      bool inline_comment = previous && line_ == previous->end_line;
      bool near_previous = previous && line_ <= previous->end_line + 1;
      int last_line = line_;
      std::string text;
      if (Peek(1) == '*') {
        BlockComment(text);
        last_line = line_;
        Space();
      } else {
        // A same-line trailing comment stands alone. Other consecutive //
        // lines form one group, including their original line endings.
        do {
          last_line = line_;
          Take();
          Take();
          while (Peek() && Peek() != '\n') text += Take();
          if (Peek() == '\n') text += Take();
          Space();
        } while (!inline_comment && line_ == last_line + 1 && Peek() == '/' &&
                 Peek(1) == '/');
      }

      // Only the last group can lead the following declaration. If a single
      // block comment is inline with both tokens, it belongs to neither.
      bool between = inline_comment && last_line == line_ && !AtComment() &&
                     !input_.empty();
      bool can_lead = !AtComment() && line_ <= last_line + 1 &&
                      !input_.empty() && Peek() != '}' && Peek() != ']' &&
                      Peek() != ')';
      if (!between && !inline_comment && can_lead) {
        next.leading = std::move(text);
      } else if (!between && near_previous) {
        previous->trailing = std::move(text);
      } else {
        next.detached.push_back(std::move(text));
      }
      previous = nullptr;  // Only the first group can trail the previous token.
    }
  }

  void Number() {
    if (Peek() == '0' && (Peek(1) == 'x' || Peek(1) == 'X')) {
      Take();
      Take();
      if (HexValue(Peek()) < 0) Error("expected hexadecimal digits after 0x");
      while (HexValue(Peek()) >= 0) Take();
    } else if (Peek() == '0' && Digit(Peek(1))) {
      while (Peek() >= '0' && Peek() <= '7') Take();
      if (Digit(Peek())) Error("invalid digit in octal literal");
    } else {
      while (Digit(Peek())) Take();
      if (Peek() == '.') {
        Take();
        while (Digit(Peek())) Take();
      }
      if (Peek() == 'e' || Peek() == 'E') {
        Take();
        if (Peek() == '+' || Peek() == '-') Take();
        if (!Digit(Peek())) Error("expected exponent digits");
        while (Digit(Peek())) Take();
      }
    }
    if (Peek() == '.') Error("unexpected decimal point in number");
    if (IdentifierStart(Peek())) Error("expected space after number");
  }

  uint32_t HexDigits(int count) {
    uint32_t value = 0;
    for (int i = 0; i < count; ++i) {
      int digit = HexValue(Peek());
      if (digit < 0) Error("expected hexadecimal digit in escape sequence");
      value = value * 16 + static_cast<uint32_t>(digit);
      Take();
    }
    return value;
  }

  void Escape(std::string& text) {
    constexpr std::string_view names = "abfnrtv\\'\"?";
    constexpr std::string_view values = "\a\b\f\n\r\t\v\\'\"?";
    auto pos = names.find(Peek());
    if (pos != std::string_view::npos) {
      text += values[pos];
      Take();
    } else if (Peek() >= '0' && Peek() <= '7') {
      int value = 0;
      for (int i = 0; i < 3 && Peek() >= '0' && Peek() <= '7'; ++i) {
        value = value * 8 + (Take() - '0');
      }
      text += static_cast<char>(value);
    } else if (Peek() == 'x' || Peek() == 'X') {
      Take();
      text += static_cast<char>(HexDigits(HexValue(Peek(1)) >= 0 ? 2 : 1));
    } else if (Peek() == 'u' || Peek() == 'U') {
      uint32_t value = HexDigits(Take() == 'u' ? 4 : 8);
      if (value > 0x10ffff) Error("Unicode escape out of range");
      // A pair of adjacent UTF-16 escapes encodes one supplementary character.
      if (value >= 0xd800 && value <= 0xdbff && Peek() == '\\' &&
          Peek(1) == 'u' && HexValue(Peek(2)) == 0xd &&
          HexValue(Peek(3)) >= 0xc) {
        Take();
        Take();
        value = 0x10000 + (value - 0xd800) * 1024 + (HexDigits(4) - 0xdc00);
      }
      AppendUtf8(value, text);
    } else {
      Error("invalid escape sequence in string literal");
    }
  }

  void String(std::string& text) {
    char quote = Take();
    while (Peek() != quote) {
      if (!Peek() || Peek() == '\n') Error("unterminated string literal");
      if (Peek() == '\\') {
        Take();
        Escape(text);
      } else {
        text += Take();
      }
    }
    Take();
  }

  void ReadToken(Token& token) {
    std::string_view start = input_;
    if (input_.empty()) {
      token.kind = Kind::End;
      return;
    }
    if (IdentifierStart(Peek())) {
      token.kind = Kind::Identifier;
      while (IdentifierStart(Peek()) || Digit(Peek())) Take();
      if (Peek() == '.' && Digit(Peek(1))) {
        Error("expected space after identifier");
      }
    } else if (Digit(Peek()) || (Peek() == '.' && Digit(Peek(1)))) {
      token.kind = Kind::Number;
      Number();
    } else if (Peek() == '\'' || Peek() == '"') {
      token.kind = Kind::String;
      String(token.text);
      return;
    } else {
      if (Peek() < ' ' || static_cast<unsigned char>(Peek()) >= 127) {
        Error("invalid character outside string or comment");
      }
      token.kind = Kind::Symbol;
      Take();
    }
    token.text = start.substr(0, start.size() - input_.size());
  }

  const std::string& filename_;
  std::string_view input_;
  int line_ = 0;
  int column_ = 0;
};

}  // namespace

std::vector<Token> Lex(const std::string& filename, std::string_view input) {
  return Lexer(filename, input).Run();
}

}  // namespace phaser::idl
