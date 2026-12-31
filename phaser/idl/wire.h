#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace phaser::idl {

// Views refer to the original input, including raw (tag and payload). Unknown
// descriptor fields can therefore be retained without interpreting them.
class WireReader {
 public:
  explicit WireReader(std::string_view input) : input_(input) {}
  bool Next();

  int number = 0;
  int type = 0;
  uint64_t value = 0;
  std::string_view bytes;
  std::string_view raw;

 private:
  uint64_t Varint();
  void Read(int depth);
  std::string_view input_;
};

std::string RawVarint(uint64_t value);
std::string Integer(int number, uint64_t value);
std::string Bytes(int number, std::string_view bytes);

struct Request {
  std::vector<std::string> files_to_generate;
  std::string parameter;
  // Serialized FileDescriptorProtos, in dependency order.
  std::vector<std::string> proto_files;
  std::vector<std::string> source_files;
};

struct OutputFile {
  std::string name, content, insertion_point;
};

struct Response {
  std::string error;
  uint64_t supported_features = 0;
  std::vector<OutputFile> files;
};

Request DecodeRequest(std::string_view bytes);
Response DecodeResponse(std::string_view bytes);
std::string EncodeRequest(const Request& request);
std::string EncodeResponse(const Response& response);

}  // namespace phaser::idl
