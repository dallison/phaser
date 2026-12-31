// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#pragma once

#include <string>
#include <vector>

#include "absl/container/flat_hash_set.h"
#include "phaser/compiler/descriptors.h"

namespace phaser {
namespace codegen {

bool ReachesThroughSingularFields(
    const schema::Descriptor* desc, const schema::Descriptor* target,
    absl::flat_hash_set<const schema::Descriptor*>* visited);

bool ClearReleasesNothing(const schema::Descriptor* desc);
bool HasOnlyPlainScalars(const schema::Descriptor* desc);

bool IsFixedWireType(const schema::FieldDescriptor* field);

std::string RosDataType(const schema::Descriptor* message);
std::string RosFieldType(const schema::FieldDescriptor* field);
std::string RosFieldName(const schema::FieldDescriptor* field);
bool IsRosBuiltinType(const std::string& type);
bool IsRosConstantOnlyMessageField(const schema::FieldDescriptor* field);
std::vector<std::string> RosConstantDeclarations(
    const schema::Descriptor* message);
std::string RosSourceDefinition(const schema::Descriptor* message);
std::string RosFullDefinition(const schema::Descriptor* message);

std::string ROSPrimitiveCppType(const schema::FieldDescriptor* field);
std::string ProtobufPrimitiveCppType(const schema::FieldDescriptor* field);
size_t ROSCppTypeSize(const std::string& type);
std::string ROSBulkPrimitiveType(const schema::FieldDescriptor* field);

}  // namespace codegen
}  // namespace phaser
