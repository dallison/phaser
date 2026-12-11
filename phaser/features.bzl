"""Build settings that compile optional Phaser generators into protoc-gen-phaser.

C++ message generation is always available. Other languages and columnar
plugins are included only when the matching flag is True (the default for
in-tree builds so tests can opt in per phaser_library). Pass
--//phaser:enable_arrow=false (and the other flags) for a C++-only generator.
"""

load("@bazel_skylib//rules:common_settings.bzl", "bool_flag")

def phaser_generator_feature_flags():
    """Declare the public enable_* flags. Call once from //phaser:BUILD."""
    bool_flag(
        name = "enable_c",
        build_setting_default = True,
    )
    bool_flag(
        name = "enable_rust",
        build_setting_default = True,
    )
    bool_flag(
        name = "enable_python",
        build_setting_default = True,
    )
    bool_flag(
        name = "enable_arrow",
        build_setting_default = True,
    )
    bool_flag(
        name = "enable_avro",
        build_setting_default = True,
    )
    bool_flag(
        name = "enable_parquet",
        build_setting_default = True,
    )

# Map flag label -> PHASER_ENABLE_* macro name.
PHASER_GENERATOR_FEATURE_MACROS = {
    "//phaser:enable_c": "PHASER_ENABLE_C",
    "//phaser:enable_rust": "PHASER_ENABLE_RUST",
    "//phaser:enable_python": "PHASER_ENABLE_PYTHON",
    "//phaser:enable_arrow": "PHASER_ENABLE_ARROW",
    "//phaser:enable_avro": "PHASER_ENABLE_AVRO",
    "//phaser:enable_parquet": "PHASER_ENABLE_PARQUET",
}

def phaser_generator_feature_defines():
    """copts that set PHASER_ENABLE_* from the matching bool flags."""
    return select({
        "//phaser:enable_c_setting": ["-DPHASER_ENABLE_C=1"],
        "//conditions:default": ["-DPHASER_ENABLE_C=0"],
    }) + select({
        "//phaser:enable_rust_setting": ["-DPHASER_ENABLE_RUST=1"],
        "//conditions:default": ["-DPHASER_ENABLE_RUST=0"],
    }) + select({
        "//phaser:enable_python_setting": ["-DPHASER_ENABLE_PYTHON=1"],
        "//conditions:default": ["-DPHASER_ENABLE_PYTHON=0"],
    }) + select({
        "//phaser:enable_arrow_setting": ["-DPHASER_ENABLE_ARROW=1"],
        "//conditions:default": ["-DPHASER_ENABLE_ARROW=0"],
    }) + select({
        "//phaser:enable_avro_setting": ["-DPHASER_ENABLE_AVRO=1"],
        "//conditions:default": ["-DPHASER_ENABLE_AVRO=0"],
    }) + select({
        "//phaser:enable_parquet_setting": ["-DPHASER_ENABLE_PARQUET=1"],
        "//conditions:default": ["-DPHASER_ENABLE_PARQUET=0"],
    })
