#!/usr/bin/env python3
"""Build one or more EspHub projects in awesome-m5stack-atom and emit dist artifacts."""

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory

REPO_ROOT = Path(__file__).resolve().parents[1]
COMMON_APP = REPO_ROOT / "common" / "app"
PARTITIONS_DIR = REPO_ROOT / "common" / "partitions"
PROJECTS_DIR = REPO_ROOT / "projects"

# ESP-IDF image header chip IDs (esp_chip_id_t)
CHIP_IDS = {
    "esp32": 0,
    "esp32s2": 2,
    "esp32c3": 5,
    "esp32s3": 9,
    "esp32c2": 12,
    "esp32c6": 13,
    "esp32h2": 16,
    "esp32p4": 18,
    "esp32c61": 20,
    "esp32c5": 23,
}

BOARDS = {
    "m5stack/atom-echo": {
        "boot_key_gpio": 39,
        "soc": "esp32",
        "flash_mb": 4,
        "flash_bus": "quad",
        "m5_board_id": 142,
    },
    "m5stack/atom-lite": {
        "boot_key_gpio": 39,
        "soc": "esp32",
        "flash_mb": 4,
        "flash_bus": "quad",
        "m5_board_id": 128,
    },
    "m5stack/atom-matrix": {
        "boot_key_gpio": 39,
        "soc": "esp32",
        "flash_mb": 4,
        "flash_bus": "quad",
        "m5_board_id": 141,
    },
    "m5stack/atom-psram": {
        "soc": "esp32",
        "flash_mb": 8,
        "flash_bus": "quad",
        "m5_board_id": 129
    },
    "m5stack/atom-voices3r": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "psram": "octal",
        "m5_board_id": 145
    },
    "m5stack/atoms3": {
        "boot_key_gpio": 41,
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "m5_board_id": 11
    },
    "m5stack/atoms3-lite": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "m5_board_id": 137
    },
    "m5stack/atoms3r": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "psram": "octal",
        "m5_board_id": 18
    },
    "m5stack/atoms3r-cam": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "psram": "octal"
    },
    "m5stack/atoms3r-ext": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "m5_board_id": 143
    },
    "m5stack/atoms3u": {
        "soc": "esp32s3",
        "flash_mb": 8,
        "flash_bus": "quad",
        "m5_board_id": 138
    }
}

ESP_IMAGE_HEADER_MAGIC = 0xE9
ESP_APP_DESC_MAGIC_WORD = 0xABCD5432
REVISION_RE = re.compile(r"^[0-9a-f]{40}$")
SDK_VERSION_RE = re.compile(r'^#define\s+EH_SDK_VERSION\s+"([^"]+)"', re.M)


def read_sdk_tag() -> str:
    tag = (REPO_ROOT / "sdk.version").read_text(encoding="utf-8").strip().splitlines()[0].strip()
    if not re.match(r"^v\d+\.\d+\.\d+", tag):
        raise SystemExit(f"Invalid sdk.version tag: {tag!r}")
    return tag


def resolve_revision(explicit: str | None) -> str | None:
    candidate = (explicit or os.environ.get("GITHUB_SHA") or "").strip().lower()
    if candidate:
        if not REVISION_RE.match(candidate):
            raise SystemExit(f"Invalid source revision (expected 40-char lowercase hex): {candidate!r}")
        return candidate
    try:
        res = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD"],
            capture_output=True, text=True, check=True,
        )
        sha = res.stdout.strip().lower()
        return sha if REVISION_RE.match(sha) else None
    except Exception:
        return None


def build_partitions(flash_mb: int, app_size_bytes: int | None, work: Path) -> tuple[Path, int]:
    source = PARTITIONS_DIR / f"{flash_mb}mb.csv"
    with source.open(encoding="utf-8") as handle:
        rows = [
            row
            for row in csv.reader(handle, skipinitialspace=True)
            if row and not row[0].startswith("#")
        ]
    app_row = next((row for row in rows if row[0] == "app"), None)
    if app_row is None:
        raise ValueError(f"Missing app partition in {source}")
    if app_size_bytes is None:
        return source, int(app_row[4], 0)

    app, data = rows[-2:]
    if app[0] != "app" or data[0] != "data":
        raise ValueError("Expected app and data as the last two partitions")
    data_start = int(app[3], 0) + app_size_bytes
    data_size = int(data[3], 0) + int(data[4], 0) - data_start
    if app_size_bytes <= 0 or app_size_bytes % 65536 or data_size < 8192:
        raise ValueError("App size must be a positive multiple of 65536 and leave space for LittleFS")
    app[4], data[3], data[4] = hex(app_size_bytes), hex(data_start), hex(data_size)
    output = work / "partitions.csv"
    with output.open("w", newline="", encoding="utf-8") as table:
        csv.writer(table, lineterminator="\n").writerows(rows)
    return output, app_size_bytes


def inspect_app_image(image: bytes, expected_soc: str, max_app_bytes: int) -> dict:
    if len(image) < 288:
        raise SystemExit(f"ESP app image too small ({len(image)} bytes)")
    if image[0] != ESP_IMAGE_HEADER_MAGIC:
        raise SystemExit(f"Invalid ESP image magic: 0x{image[0]:02x}")
    if len(image) > max_app_bytes:
        raise SystemExit(f"App image ({len(image)} bytes) exceeds app partition ({max_app_bytes} bytes)")

    expected_chip_id = CHIP_IDS[expected_soc]
    chip_id = struct.unpack_from("<H", image, 12)[0]
    if chip_id != expected_chip_id:
        raise SystemExit(f"Image chip_id {chip_id} does not match {expected_soc} ({expected_chip_id})")

    app_desc_magic = struct.unpack_from("<I", image, 32)[0]
    if app_desc_magic != ESP_APP_DESC_MAGIC_WORD:
        raise SystemExit(f"Invalid esp_app_desc_t magic: 0x{app_desc_magic:08x}")

    embedded_version = image[48:80].split(b"\0", 1)[0].decode("ascii", errors="strict")
    project_name = image[80:112].split(b"\0", 1)[0].decode("ascii", errors="strict")
    idf_ver_raw = image[144:176].split(b"\0", 1)[0].decode("ascii", errors="strict")
    idf_version = idf_ver_raw[1:] if idf_ver_raw.startswith("v") else idf_ver_raw
    elf_sha256 = image[176:208].hex()
    if elf_sha256 == "0" * 64:
        raise SystemExit("App image has empty app_elf_sha256")

    return {
        "size": len(image),
        "sha256": hashlib.sha256(image).hexdigest(),
        "elf_sha256": elf_sha256,
        "embedded_version": embedded_version,
        "project_name": project_name,
        "idf_version": idf_version,
    }


def read_compiled_sdk_version(description: dict, expected_sdk_tag: str) -> str:
    agent_dir = None
    for raw_path in description.get("build_component_paths", []):
        candidate = Path(raw_path)
        if candidate.name == "eh_agent":
            agent_dir = candidate
            break
    if agent_dir is None:
        raise SystemExit("Compiled build did not include the eh_agent component")
    header = (agent_dir / "include" / "eh_agent.h").read_text(encoding="utf-8")
    match = SDK_VERSION_RE.search(header)
    if not match:
        raise SystemExit(f"Could not read EH_SDK_VERSION from {agent_dir / 'include' / 'eh_agent.h'}")
    sdk_version = match.group(1)
    expected_version = expected_sdk_tag.lstrip("v")
    if sdk_version != expected_version:
        raise SystemExit(f"Compiled eh_agent version {sdk_version!r} != sdk.version {expected_version!r}")
    return sdk_version


def list_all_projects() -> list[str]:
    return sorted(
        entry.name
        for entry in PROJECTS_DIR.iterdir()
        if entry.is_dir() and entry.name != "common" and (entry / "project.json").is_file()
    )


def load_manifest(slug: str) -> dict:
    return json.loads((PROJECTS_DIR / slug / "project.json").read_text(encoding="utf-8"))


def build_project(
    slug: str,
    board_id: str,
    version: str,
    revision: str | None,
    app_size_bytes: int | None,
    out_root: Path,
    work: Path,
    sdk_tag: str,
) -> Path:
    board = BOARDS.get(board_id)
    if board is None:
        raise SystemExit(f"Unsupported board: {board_id}")
    project_dir = PROJECTS_DIR / slug
    manifest = load_manifest(slug)
    if board_id not in manifest.get("boards", []):
        raise SystemExit(f"Project {slug!r} does not declare support for board {board_id!r}")

    partitions, max_app_bytes = build_partitions(board["flash_mb"], app_size_bytes, work)
    app_project = work / "project"
    shutil.copytree(COMMON_APP, app_project)

    sdkconfig_defaults = app_project / "sdkconfig.defaults"
    with sdkconfig_defaults.open("a", encoding="utf-8") as defaults:
        project_defaults = project_dir / "sdkconfig.defaults"
        if project_defaults.is_file():
            defaults.write("\n" + project_defaults.read_text(encoding="utf-8") + "\n")
        if board["flash_bus"] == "octal":
            defaults.write("CONFIG_ESPTOOLPY_OCT_FLASH=y\n")
        defaults.write(f'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="{partitions}"\n')
        defaults.write(f"CONFIG_ESPTOOLPY_FLASHSIZE_{board['flash_mb']}MB=y\n")
        if board.get("psram"):
            defaults.write("CONFIG_SPIRAM=y\nCONFIG_SPIRAM_USE_MALLOC=y\n")
            if board["psram"] == "octal":
                defaults.write("CONFIG_SPIRAM_MODE_OCT=y\n")

    dependencies = project_dir / "idf_component.yml"
    if "m5_board_id" in board and not dependencies.is_file():
        dependencies = app_project / "m5.yml"
    if dependencies.is_file():
        shutil.copy(dependencies, app_project / "main" / "idf_component.yml")

    config = work / "sdkconfig"
    build_dir = work / "build"
    env = dict(
        os.environ,
        IDF_TARGET=board["soc"],
        EH_PROJECT_DIR=str(project_dir.resolve()),
    )
    options = [
        f"-DSDKCONFIG={config}",
        f"-DPROJECT_VER={version}",
        f"-DEH_SDK_TAG={sdk_tag}",
        f"-DEH_PROJECT_DIR={project_dir.resolve()}",
        f"-DEH_APP_NAME={slug}",
    ]
    if "boot_key_gpio" in board:
        options.append(f"-DEH_BOOT_KEY={board['boot_key_gpio']}")
    if "m5_board_id" in board:
        options.append(f"-DEH_M5_BOARD_ID={board['m5_board_id']}")

    subprocess.run(
        ["idf.py", "-C", str(app_project), "-B", str(build_dir), *options, "app"],
        env=env,
        check=True,
    )

    description = json.loads((build_dir / "project_description.json").read_text(encoding="utf-8"))
    image = (build_dir / description["app_bin"]).read_bytes()
    info = inspect_app_image(image, board["soc"], max_app_bytes)
    sdk_version = read_compiled_sdk_version(description, sdk_tag)

    target_dir = out_root / slug / board_id.replace("/", "_")
    target_dir.mkdir(parents=True, exist_ok=True)
    (target_dir / "app.bin").write_bytes(image)
    (target_dir / "app.sha256").write_text(f"{info['sha256']}  app.bin\n", encoding="utf-8")

    descriptor = {
        "project_slug": slug,
        "project_id": manifest.get("id"),
        "board_id": board_id,
        "soc": board["soc"],
        "version": version,
        "sdk_version": sdk_version,
        "idf_version": info["idf_version"],
        "source_revision": revision,
        "app": {
            "file": "app.bin",
            "size": info["size"],
            "sha256": info["sha256"],
            "elf_sha256": info["elf_sha256"],
        },
    }
    (target_dir / "build.json").write_text(json.dumps(descriptor, indent=2) + "\n", encoding="utf-8")
    print(
        f"Built {slug} ({board_id}) v{version}: {info['size']} bytes, "
        f"SDK {sdk_version}, IDF {info['idf_version']}, sha256 {info['sha256'][:12]}",
        flush=True,
    )
    return target_dir


def resolve_targets(args: argparse.Namespace) -> list[tuple[str, str]]:
    if args.targets:
        targets: list[tuple[str, str]] = []
        for raw in args.targets:
            if ":" not in raw:
                raise SystemExit(f"Invalid target {raw!r}; expected <project_slug>:<board_id>")
            slug, board_id = raw.split(":", 1)
            targets.append((slug, board_id))
        return targets

    if args.all:
        slugs = list_all_projects()
    elif args.project:
        slugs = [args.project]
    else:
        slugs = args.projects

    targets = []
    for slug in slugs:
        boards = load_manifest(slug).get("boards", [])
        if args.board:
            if args.board in boards:
                targets.append((slug, args.board))
            elif not args.all:
                raise SystemExit(f"Project {slug!r} does not declare support for board {args.board!r}")
        else:
            for board_id in sorted(boards):
                targets.append((slug, board_id))

    if not targets:
        raise SystemExit("No matching (project, board) targets selected to build")
    return sorted(targets, key=lambda pair: (pair[1], pair[0]))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--project", help="Single project slug to build")
    selection.add_argument("--projects", nargs="+", help="List of project slugs to build")
    selection.add_argument("--targets", nargs="+", help="Explicit <slug>:<board_id> build targets")
    selection.add_argument("--all", action="store_true", help="Build every project (optionally filtered by --board)")
    parser.add_argument("--board", help="Optional board ID filter (defaults to all boards declared by each project)")
    parser.add_argument("--version", default="0.0.0-dev", help="Release version string")
    parser.add_argument("--revision", help="40-char git commit SHA (defaults to GITHUB_SHA or git HEAD)")
    parser.add_argument(
        "--app-size-bytes",
        type=lambda value: int(value, 0),
        help="Optional app slot override in bytes (64 KiB aligned)",
    )
    parser.add_argument("--out", type=Path, default=REPO_ROOT / "dist", help="Output directory")
    parser.add_argument("--sccache", action="store_true", help="Enable sccache compiler launcher")
    args = parser.parse_args()

    sdk_tag = read_sdk_tag()
    revision = resolve_revision(args.revision)
    targets = resolve_targets(args)

    if args.sccache:
        os.environ["CMAKE_C_COMPILER_LAUNCHER"] = "sccache"
        os.environ["CMAKE_CXX_COMPILER_LAUNCHER"] = "sccache"

    with TemporaryDirectory(prefix="esphub-m5stack-atom-") as temp_root:
        root = Path(temp_root)
        if args.sccache:
            os.environ["SCCACHE_BASEDIRS"] = str(root)
        work = root / "work"
        for slug, board_id in targets:
            print(f"::group::build {slug} ({board_id})", flush=True)
            work.mkdir()
            try:
                build_project(
                    slug=slug,
                    board_id=board_id,
                    version=args.version,
                    revision=revision,
                    app_size_bytes=args.app_size_bytes,
                    out_root=args.out.resolve(),
                    work=work,
                    sdk_tag=sdk_tag,
                )
            finally:
                shutil.rmtree(work)
                print("::endgroup::", flush=True)


if __name__ == "__main__":
    main()
