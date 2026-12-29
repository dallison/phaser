# IDL compiler tests

Run the parser, diagnostic, and driver tests plus the generated C++ tests:

```sh
bazel test //phaser/idl/...
bazel test //phaser/idl/... --//phaser:descriptor_backend=google
```

`generated_test` builds Phaser code for a proto3 `Batch` importing a proto2
`Reading`. It checks wire bytes, field presence, and embedded descriptors.
`testdata:ros_generated_test` builds numbered ROS 1 messages with both C++
APIs and checks ROS metadata and exact wire bytes in both directions.

## Opt-in compiler parity checks

Run from the checkout root on a POSIX host with Python 3.8+ and an executable
temporary directory. No Python protobuf package or generated bindings are
needed. The reference compiler is only used by this script, not pulled into
normal builds or tests.

Check the host build separately, without building the reference compiler:

```sh
python3 phaser/idl/parity/check_tools.py --backend standalone
python3 phaser/idl/parity/check_tools.py --backend google
```

The check follows the input artifacts of the `TestMessage` generation action.
It excludes unrelated outputs such as the `proto_library` descriptor set and
the generated application's reflection library. Action counts are not timings.
For the protocol and generated-code comparison, run:

```sh
bazel build @com_google_protobuf//:protoc
python3 phaser/idl/parity/compare.py --self-test
python3 phaser/idl/parity/compare.py --driver /path/to/phaser-protoc \
  --plugin /path/to/google/protoc-gen-phaser \
  --plugin /path/to/standalone/protoc-gen-phaser
```

Keep the plugin binaries at distinct paths if switching Bazel configurations
reuses the same output path. Omit `--plugin` for requests only. `--self-test`
uses the reference for both drivers, including for any supplied plugins.
Override the Bazel defaults with `--protoc /path/to/protoc` and
`--include "$(bazel info output_base)/external/protobuf+/src"` if necessary.
The include root must contain `google/protobuf/compiler/plugin.proto`.

- `--case proto2 --case proto3 --case retention --case multi` selects the
  focused cases. `--help` lists all names. By default each repository schema
  runs independently, plus the fixtures and multi-target invocations.
- `--case batch --case reading --case mixed` compares the generated C++ test
  schemas individually and together, with the dependent file requested first.
- `--case TestMessage --phaser-opt=frontend=c,rust=true,python=true` exercises
  optional generators when all supplied plugins have those features enabled.
- `--keep` prints a temporary directory containing each side's raw `request.pb`,
  normalized `request.txt`, generated files and decoded embedded descriptors.
  Failures report the first differing line or subprocess error per comparison.

The capture plugin saves stdin and declares proto3 optional support. The same
reference `protoc --decode` interprets both requests using the input schemas
to resolve custom extensions. Only compiler identity is excluded; its presence,
parameters, field presence, ordering, comments and spans all matter. The plugin
matrix separately compares each driver/backend pair against the first plugin
under `protoc`. Generated files must match byte-for-byte except for embedded
descriptor arrays, compared as decoded `FileDescriptorProto`s. The three
`Invalid*` schemas are legal protobuf but must trigger specific generator errors.

Notable pinned `protoc` behavior:

- `file_to_generate` follows command-line order. Both descriptor lists are
  dependency-first, but `source_file_descriptors` contains only explicit
  targets. Both lists include source locations.
- In `proto_file`, explicit targets lose source-retained options (including
  nested fields) and the corresponding stripped option locations. Imports
  retain them. `retention` and `multi` exercise the same file in both roles.
- Proto2 omits the syntax field. `json_name` includes inferred names. Synthetic
  optional oneofs follow real oneofs; the collision in `proto3.proto` produces
  `X_count`. Message reserved ends are exclusive; enum reserved ends are inclusive.
