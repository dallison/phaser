#include "phaser/idl/wire.h"

#include <stdexcept>

#include "phaser/runtime/wireformat.h"

namespace phaser::idl {
namespace {

void Require(bool valid) {
  if (!valid) throw std::runtime_error("malformed protobuf wire data");
}

class Writer {
 public:
  void Put(int tag, std::string_view data) {
    Require(data.size() <= INT32_MAX);
    Check(buffer.SerializeLengthDelimited(tag, data.empty() ? "" : data.data(),
                                          data.size()));
  }
  void Put(int tag, uint64_t value) {
    Check(buffer.SerializeVarint<uint64_t, false>(tag, value));
  }
  std::string Finish() { return {buffer.data(), buffer.size()}; }

 private:
  static void Check(const absl::Status& status) {
    if (!status.ok()) throw std::runtime_error(status.ToString());
  }
  ProtoBuffer buffer;
};

}  // namespace

std::string RawVarint(uint64_t value) {
  ProtoBuffer buffer;
  Require(buffer.SerializeRawVarint<uint64_t, false>(value).ok());
  return {buffer.data(), buffer.size()};
}

std::string Integer(int number, uint64_t value) {
  Writer w;
  w.Put(number, value);
  return w.Finish();
}

std::string Bytes(int number, std::string_view bytes) {
  Writer w;
  w.Put(number, bytes);
  return w.Finish();
}

uint64_t WireReader::Varint() {
  uint64_t result = 0;
  for (unsigned shift = 0;; shift += 7) {
    Require(!input_.empty());
    const auto next = static_cast<uint8_t>(input_.front());
    input_.remove_prefix(1);
    Require(shift < 63 || next <= 1);
    result |= uint64_t(next & 127) << shift;
    if (!(next & 128)) return result;
  }
}

void WireReader::Read(int depth) {
  const auto start = input_;
  const auto tag = Varint();
  Require(tag >= 8 && tag <= UINT32_MAX && depth < 100);
  number = static_cast<int>(tag >> 3);
  type = static_cast<int>(tag & 7);
  value = 0;
  bytes = {};
  switch (type) {
    case 0:
      value = Varint();
      break;
    case 1:
    case 5: {
      const size_t size = type == 1 ? 8 : 4;
      Require(size <= input_.size());
      for (size_t i = 0; i < size; ++i) {
        value |= uint64_t(static_cast<uint8_t>(input_[i])) << (8 * i);
      }
      input_.remove_prefix(size);
      break;
    }
    case 2: {
      const auto size = Varint();
      Require(size <= input_.size());
      bytes = input_.substr(0, static_cast<size_t>(size));
      input_.remove_prefix(bytes.size());
      break;
    }
    case 3: {
      const int group = number;
      const auto body = input_;
      do {
        Read(depth + 1);
      } while (type != 4);
      Require(number == group);
      type = 3;
      bytes = body.substr(0, body.size() - input_.size() - raw.size());
      break;
    }
    case 4:
      Require(depth != 0);
      break;
    default:
      throw std::runtime_error("invalid protobuf wire type");
  }
  raw = start.substr(0, start.size() - input_.size());
}

bool WireReader::Next() {
  if (input_.empty()) return false;
  Read(0);
  return true;
}

std::string EncodeRequest(const Request& request) {
  Writer w;
  for (const auto& name : request.files_to_generate) w.Put(1, name);
  if (!request.parameter.empty()) w.Put(2, request.parameter);
  w.Put(3, Integer(1, 1) + Integer(2, 0) + Integer(3, 0) + Bytes(4, "-phaser"));
  for (const auto& file : request.proto_files) w.Put(15, file);
  for (const auto& file : request.source_files) w.Put(17, file);
  return w.Finish();
}

Request DecodeRequest(std::string_view bytes) {
  Request request;
  WireReader r(bytes);
  while (r.Next()) {
    if (r.type != 2) continue;
    switch (r.number) {
      case 1:
        request.files_to_generate.emplace_back(r.bytes);
        break;
      case 2:
        request.parameter = r.bytes;
        break;
      case 15:
        request.proto_files.emplace_back(r.bytes);
        break;
      case 17:
        request.source_files.emplace_back(r.bytes);
        break;
    }
  }
  return request;
}

std::string EncodeResponse(const Response& response) {
  Writer w;
  if (!response.error.empty()) w.Put(1, response.error);
  w.Put(2, response.supported_features);
  for (const auto& file : response.files) {
    Writer out;
    if (!file.name.empty()) out.Put(1, file.name);
    if (!file.insertion_point.empty()) out.Put(2, file.insertion_point);
    out.Put(15, file.content);
    w.Put(15, out.Finish());
  }
  return w.Finish();
}

Response DecodeResponse(std::string_view bytes) {
  Response response;
  WireReader r(bytes);
  while (r.Next()) {
    if (r.number == 1 && r.type == 2) response.error = r.bytes;
    if (r.number == 2 && r.type == 0) response.supported_features = r.value;
    if (r.number != 15 || r.type != 2) continue;
    auto& out = response.files.emplace_back();
    WireReader f(r.bytes);
    while (f.Next()) {
      if (f.type != 2) continue;
      if (f.number == 1) out.name = f.bytes;
      if (f.number == 2) out.insertion_point = f.bytes;
      if (f.number == 15) out.content = f.bytes;
    }
  }
  return response;
}

}  // namespace phaser::idl
