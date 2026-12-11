// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#pragma once

// Build-time switches for optional Phaser generators. The C++ message API is
// always generated. Everything else is off unless the corresponding macro is
// defined to a non-zero value when building protoc-gen-phaser (see
// //phaser:features.bzl).
//
//   PHASER_ENABLE_C        C frontend (.phaser.c.h) and related bindings
//   PHASER_ENABLE_RUST     Rust crate generation (requires C)
//   PHASER_ENABLE_PYTHON   Python pybind11 registration generation
//   PHASER_ENABLE_ARROW    Arrow columnar codegen plugin
//   PHASER_ENABLE_AVRO     Avro codegen plugin
//   PHASER_ENABLE_PARQUET  Parquet codegen plugin
//
// phaser_library also gates emission per target (arrow=, python=, …). A
// feature must be compiled into the generator and requested by the library.

#if !defined(PHASER_ENABLE_C)
#define PHASER_ENABLE_C 0
#endif
#if !defined(PHASER_ENABLE_RUST)
#define PHASER_ENABLE_RUST 0
#endif
#if !defined(PHASER_ENABLE_PYTHON)
#define PHASER_ENABLE_PYTHON 0
#endif
#if !defined(PHASER_ENABLE_ARROW)
#define PHASER_ENABLE_ARROW 0
#endif
#if !defined(PHASER_ENABLE_AVRO)
#define PHASER_ENABLE_AVRO 0
#endif
#if !defined(PHASER_ENABLE_PARQUET)
#define PHASER_ENABLE_PARQUET 0
#endif
