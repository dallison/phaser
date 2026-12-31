#!/usr/bin/env python3
"""Check the actions needed by Phaser generation, not all proto_library outputs."""

import argparse
import collections
import json
import subprocess


def dependencies(graph):
    # aquery deps() also returns actions for unused outputs, notably upstream
    # proto_library descriptor sets. Follow only the generation action's inputs.
    sets = {item["id"]: item for item in graph["depSetOfFiles"]}
    producers = {out: action for action in graph["actions"]
                 for out in action.get("outputIds", [])}
    targets = {item["id"]: item["label"] for item in graph["targets"]}
    roots = [a for a in graph["actions"] if a["mnemonic"] == "Phaser"]
    if len(roots) != 1:
        raise ValueError("expected exactly one Phaser generation action")
    pending = [roots[0]]
    seen_sets = set()
    seen_actions = set()
    while pending:
        action = pending.pop()
        if id(action) in seen_actions:
            continue
        seen_actions.add(id(action))
        yield action["mnemonic"], targets[action["targetId"]]
        inputs = list(action.get("inputDepSetIds", []))
        while inputs:
            key = inputs.pop()
            if key not in seen_sets:
                seen_sets.add(key)
                inputs.extend(sets[key].get("transitiveDepSetIds", []))
                pending.extend(producers[a] for a in sets[key].get("directArtifactIds", [])
                               if a in producers)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=["standalone", "google"], required=True)
    args = parser.parse_args()
    graph = json.loads(subprocess.check_output([
        "bazel", "aquery", "deps(//phaser/testdata:test_message_phaser_phaser)",
        "--output=jsonproto", "--noinclude_commandline", "--noshow_progress",
        "--//phaser:descriptor_backend=" + args.backend,
    ]))
    actions = list(dependencies(graph))
    print(args.backend, len(actions), "actions", collections.Counter(m for m, _ in actions))
    binaries = {label.split("//")[-1] for m, label in actions if m == "CppLink"}
    if binaries != {"phaser/idl:phaser-protoc", "phaser/compiler:phaser"}:
        raise SystemExit(f"unexpected host tools: {binaries}")
    protobuf = {label for m, label in actions if m == "CppCompile" and
                ("@protobuf+" in label or "@com_google_protobuf" in label)}
    if bool(protobuf) != (args.backend == "google"):
        raise SystemExit(f"unexpected protobuf compilation targets: {protobuf}")
    for mnemonic, label in actions:
        if (mnemonic in ("GenProtoDescriptorSet", "GenProto") or
                label.endswith((":protoc", ":protoc_lib")) or
                (label in protobuf and "/compiler" in label)):
            raise SystemExit(f"unexpected compiler dependency: {mnemonic} {label}")


if __name__ == "__main__":
    main()
