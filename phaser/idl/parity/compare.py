#!/usr/bin/env python3
"""Opt-in protoc request and Phaser generator differential tests (see README.md)."""

import argparse
import contextlib
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
# The execroot/external symlinks depend on the *last* Bazel invocation. Use
# output_base/external so a subsequent standalone build won't hide protobuf.
OUTPUT_BASE = (ROOT / f"bazel-{ROOT.name}").resolve().parents[1]
PLUGIN_PROTO = "google/protobuf/compiler/plugin.proto"
REJECTIONS = {
    "InvalidArraySize": "array_size is only valid on repeated fields",
    "InvalidRosIntrinsic": "does not support a repeated Header",
    "InvalidRosIntrinsicOneof": "cannot be in a oneof",
}
TEST_ERRORS = (ValueError, OSError, subprocess.TimeoutExpired)


def cases():
    # Run independently: repository schemas need not share a symbol table.
    paths = [
        ROOT / "phaser/options.proto",
        *sorted((ROOT / "phaser/testdata").glob("*.proto")),
        *sorted((HERE.parent / "testdata").glob("*.proto")),
        *sorted(HERE.glob("*.proto")),
    ]
    for path in paths:
        yield path.stem, [str(path.relative_to(ROOT))]
    # Request the dependent before its dependency. Target order and descriptor
    # order differ, and the import now also needs retention stripping.
    yield "multi", ["phaser/idl/parity/retention.proto", "phaser/idl/parity/annotations.proto"]
    yield "mixed", ["phaser/idl/testdata/batch.proto", "phaser/idl/testdata/reading.proto"]


def invoke(command, *, data=None, env=None, rejection=None):
    result = subprocess.run(command, cwd=ROOT, input=data, capture_output=True,
                            env=env, timeout=60)
    errors = result.stderr.decode(errors="replace")
    if rejection:
        if result.returncode <= 0 or rejection not in errors:
            raise ValueError(f"expected rejection containing {rejection!r}, got "
                             f"exit {result.returncode}: {errors}")
    elif result.returncode:
        raise ValueError(f"{command[0]} exited {result.returncode}: {errors}")
    return result.stdout


def compare(expected, actual, label):
    if expected == actual:
        return
    # A descriptor.proto import alone can produce tens of thousands of lines.
    pairs = itertools.zip_longest(expected.splitlines(True), actual.splitlines(True))
    for line, (left, right) in enumerate(pairs, 1):
        if left != right:
            raise ValueError(f"{label}:{line}\n  reference: {left!r}\n  candidate: {right!r}")


class Case:
    def __init__(self, args, directory, name, inputs):
        self.args = args
        self.directory = directory
        self.name = name
        self.inputs = inputs
        self.includes = ["-I.", f"-I{args.include}"]
        self.capture_plugin = directory.parent / "capture"

    def decode(self, message, data):
        # Load the input schemas too, so protoc interprets their custom options
        # (including message-valued extensions) instead of printing opaque bytes.
        return invoke([self.args.protoc, *self.includes, f"--decode=google.protobuf.{message}",
                       PLUGIN_PROTO, *self.inputs], data=data)

    def capture(self, driver, label):
        output = self.directory / label
        output.mkdir(parents=True)
        raw = output / "request.pb"
        invoke([driver, *self.includes, f"--plugin=protoc-gen-capture={self.capture_plugin}",
                f"--capture_out=first=yes:{output}", "--capture_opt=second", "--capture_opt=last=3",
                *self.inputs], env=dict(os.environ, PARITY_REQUEST=str(raw)))
        text = self.decode("compiler.CodeGeneratorRequest", raw.read_bytes())
        # Ignore identity, not the absence of version metadata. Everything else
        # (including field presence, repeated field order and source spans) stays.
        text, count = re.subn(rb"(?ms)^compiler_version \{\n.*?^\}\n", b"", text)
        (output / "request.txt").write_bytes(text)
        if count != 1:
            raise ValueError(f"{label}: missing compiler version")
        if label == "reference":
            self.check_reference(text)
        return text

    def check_reference(self, text):
        # Keep --self-test meaningful: make sure the oracle and decoder expose
        # the data the differential tests rely on, especially custom extensions.
        if (b'parameter: "first=yes,second,last=3"' not in text
                or b"  source_code_info {" not in text
                or text.count(b"\nsource_file_descriptors {") != len(self.inputs)):
            raise ValueError("incomplete reference request")
        if self.name in ("retention", "multi"):
            runtime, source = text.split(b"\nsource_file_descriptors {", 1)
            dependency = b'[parity.source_tag]: "dependency"'
            if (dependency not in (runtime if self.name == "retention" else source)
                    or (self.name == "multi" and dependency in runtime)
                    or b'[parity.annotation]' not in runtime):
                raise ValueError("reference did not decode custom options as expected")
            for marker in (b'[parity.source_tag]: "target"', b'note: "source only"'):
                if marker in runtime or marker not in source:
                    raise ValueError(f"unexpected source retention for {marker!r}")

    def generate(self, driver, plugin, label):
        output = self.directory / label
        output.mkdir(parents=True)
        options = ["add_namespace=parity"]
        if self.name in REJECTIONS or self.name in (
                "RosCompile", "RosHeader", "RosIntrinsics", "RosMetadata"):
            options.append("frontend=ros")
        if self.name == "RosMetadata":
            options.append("ros_metadata=true")
        options.extend(self.args.phaser_opt)
        rejection = REJECTIONS.get(self.name)
        invoke([driver, *self.includes, f"--plugin=protoc-gen-phaser={plugin}",
                f"--phaser_out={','.join(options)}:{output}", *self.inputs], rejection=rejection)
        if rejection:
            return {}

        files = {}
        for path in sorted(output.rglob("*")):
            if not path.is_file():
                continue
            name = str(path.relative_to(output))
            data = path.read_bytes()
            if name.endswith(".phaser.cc"):
                # Compare C++ byte-for-byte except for the descriptor payloads,
                # whose wire field ordering/packing need not be identical.
                def descriptor(match):
                    key = name + ":" + match[1].decode()
                    payload = bytes(int(value, 16) for value in match[2].split(b",") if value.strip())
                    files[key] = self.decode("FileDescriptorProto", payload)
                    if self.args.keep:
                        decoded = output.with_name(output.name + "-decoded") / (key + ".txt")
                        decoded.parent.mkdir(parents=True, exist_ok=True)
                        decoded.write_bytes(files[key])
                    return match[1] + b"[] = {<decoded>};"

                data, count = re.subn(rb"(kPhaserProtobufFileDescriptor\d+)\[\] = \{([^}]*)\};",
                                      descriptor, data)
                if not count and path.stem not in ("options.phaser", "ServiceOnly.phaser"):
                    raise ValueError(f"{label}: missing embedded descriptor in {name}")
            files[name] = data
        for extension in (".phaser.cc", ".phaser.h"):
            if sum(name.endswith(extension) for name in files) != len(self.inputs):
                raise ValueError(f"{label}: expected a {extension} per input")
        return files

    def run(self):
        # Source-info mismatches should not prevent testing either backend.
        errors = []
        try:
            reference = self.capture(self.args.protoc, "reference")
            candidate = self.capture(self.args.driver, "candidate")
            compare(reference, candidate, "request.txt")
        except TEST_ERRORS as exc:
            errors.append(f"request: {exc}")

        expected = None
        for i, plugin in enumerate(self.args.plugin):
            for role, driver in (("reference", self.args.protoc), ("candidate", self.args.driver)):
                label = f"{role}/plugin-{i}"
                try:
                    actual = self.generate(driver, plugin, label)
                    if expected is None:
                        expected = actual
                        continue
                    if expected.keys() != actual.keys():
                        raise ValueError(f"differing files: {expected.keys() ^ actual.keys()}")
                    for name in expected:
                        compare(expected[name], actual[name], name)
                except TEST_ERRORS as exc:
                    errors.append(f"{label}: {exc}")
        return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--protoc", type=Path, default=ROOT / "bazel-bin/external/protobuf+/protoc")
    parser.add_argument("--include", type=Path, default=OUTPUT_BASE / "external/protobuf+/src",
                        help="include root containing google/protobuf/compiler/plugin.proto")
    drivers = parser.add_mutually_exclusive_group(required=True)
    drivers.add_argument("--driver", type=Path, help="path to phaser-protoc")
    drivers.add_argument("--self-test", action="store_true", help="use protoc as both drivers")
    parser.add_argument("--plugin", type=Path, action="append", default=[],
                        help="path to protoc-gen-phaser; repeat for each backend")
    parser.add_argument("--phaser-opt", action="append", default=[], help="extra generator options")
    parser.add_argument("--case", choices=[name for name, _ in cases()], action="append")
    parser.add_argument("--keep", action="store_true", help="retain raw requests, text and outputs")
    args = parser.parse_args()
    if args.self_test:
        args.driver = args.protoc
    if not (args.include / PLUGIN_PROTO).is_file():
        parser.error(f"missing {args.include / PLUGIN_PROTO}; set --include")
    for path in [args.protoc, args.driver, *args.plugin]:
        if not path.is_file() or not os.access(path, os.X_OK):
            parser.error(f"not an executable file: {path}")
    args.protoc = args.protoc.absolute()
    args.driver = args.driver.absolute()
    args.plugin = [path.absolute() for path in args.plugin]
    args.include = args.include.absolute()

    failures = 0
    with contextlib.ExitStack() as stack:
        if args.keep:
            work = Path(tempfile.mkdtemp(prefix="phaser-parity-"))
            print(f"Artifacts: {work}", flush=True)
        else:
            work = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        # POSIX plugin: save stdin and return FEATURE_PROTO3_OPTIONAL.
        capture = work / "capture"
        capture.write_text("#!/bin/sh\ncat >\"$PARITY_REQUEST\" || exit 1\nprintf '\\020\\001'\n")
        capture.chmod(0o700)
        for name, inputs in cases():
            if args.case and name not in args.case:
                continue
            errors = Case(args, work / name, name, inputs).run()
            if errors:
                for error in errors:
                    print(f"FAIL {name}: {error}", file=sys.stderr)
                failures += 1
            else:
                print(f"PASS {name}", flush=True)
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main())
