"""Seeed adaptation around the locked pioarduino build graph."""
import importlib.util
import json
import os
import sys
from os.path import join
from SCons.Script import COMMAND_LINE_TARGETS, Import

Import("env")
from families import resolve_board_family
from families.upstream import upstream_dir

board = env.BoardConfig()
family = resolve_board_family(board, board.id)
host = family.host_dir()
env["ENV"]["SEEED_PLATFORM_DIR"] = host
sys.path.insert(0, join(host, "builder", "tools"))
import uf2_targets

uf2_config = board.get("upload.uf2")
uf2_upload = env.subst("$UPLOAD_PROTOCOL") == "uf2"
default_partitions = join(host, uf2_config["partition_table"])
board.manifest["build"].setdefault("partitions", default_partitions)
if uf2_upload:
    command = uf2_targets.upload_command(
        env, board, host, join("$BUILD_DIR", "${PROGNAME}.uf2")
    )
    env.Replace(UPLOAD_PROTOCOL="custom", UPLOADCMD=command)
    if any(t in COMMAND_LINE_TARGETS for t in
           ("erase", "erase_upload", "uploadfs", "uploadfsota", "download_fs")):
        raise ValueError("UF2 supports application upload only")

env.SConscript(join(upstream_dir(family), "builder", "main.py"), exports="env")
# The upload commands have been assembled. Restore the extra images for
# upstream's factory binary, which is generated later during the build.
if "UF2_FACTORY_IMAGES" in env:
    env.Replace(FLASH_EXTRA_IMAGES=env["UF2_FACTORY_IMAGES"])
env["INTEGRATION_EXTRA_DATA"].update(flash_images=[], uf2_app_only=True)

if uf2_upload or "uf2" in COMMAND_LINE_TARGETS:
    binary = env.File(join("$BUILD_DIR", "${PROGNAME}.bin"))
    partitions = env.File(join("$BUILD_DIR", "partitions.bin"))

    def check_application(source, target, env):
        if os.path.getsize(str(binary)) > int(board.get("upload.maximum_size")):
            raise ValueError("Application exceeds the TinyUF2 slot size")
        framework = env.PioPlatform().get_package_dir("framework-espidf")
        spec = importlib.util.spec_from_file_location(
            "seeed_partition_check", join(framework, "components", "partition_table", "gen_esp32part.py"))
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with open(default_partitions, encoding="utf-8") as stream:
            expected = module.PartitionTable.from_csv(stream.read()).to_binary()
        with open(str(partitions), "rb") as stream:
            actual = stream.read()
        if actual != expected:
            raise ValueError("UF2 requires the partition layout of the installed TinyUF2 base")
        with open(env.subst("$BUILD_DIR/config/sdkconfig.json"), encoding="utf-8") as stream:
            config = json.load(stream)
        if int(str(config["PARTITION_TABLE_OFFSET"]), 0) != 0x8000:
            raise ValueError("UF2 requires the installed partition table at 0x8000")
        if config.get("SECURE_BOOT") or config.get("SECURE_FLASH_ENC_ENABLED"):
            raise ValueError("This TinyUF2 path requires an unencrypted application without secure boot")

    image = uf2_targets.add_image(env, board, binary, host)
    env.Depends(image, partitions)
    env.AddPreAction(image, check_application)
    env.Depends(env.Alias("buildprog"), image)
    if uf2_upload:
        env.Depends(env.Alias("upload"), image)
