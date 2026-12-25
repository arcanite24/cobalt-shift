"""Cobalt Shift for Android (Forza Motorsport 3 Ultimate Collection v0.0.0.8).

Cross-compiles libmain.so, ShiftGlue Android runtime libraries, and adrenotools
hooks using NDK + CMake + Ninja, compiles Java + SDL3 Android sources via
aapt2/javac/d8, bundles verified Wave 5A arm64-v8a ForzaTech render & audio
shared libraries, checks 16 KiB ELF LOAD alignment, and signs the APK with
APK Signature Scheme v2 into .local/android/cobalt-shift.apk.

  cobalt_android.py doctor                    check Android SDK/NDK/JDK/CMake/Ninja
  cobalt_android.py build [--jobs N]          cross-compile and package the APK
  cobalt_android.py package                   re-package already built libraries
  cobalt_android.py install [--serial DEV]    adb install -r the APK
  cobalt_android.py push-data [--serial DEV]  push Disc 1 + Disc 2 content
  cobalt_android.py push-driver ZIP           install adrenotools driver zip
  cobalt_android.py run [-- args...]          launch CobaltShiftActivity
  cobalt_android.py stop                      force-stop Cobalt Shift
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from datetime import datetime, timezone
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import apk_sign  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
CONFIG = json.loads((ROOT / "config" / "android-toolchain.json").read_text(encoding="utf-8"))
PACKAGE = CONFIG["package"]
ACTIVITY = CONFIG["activity"]
WORK = ROOT / ".local" / "android"
DOWNLOADS = ROOT / ".local" / "downloads"
LOCAL_SDK = ROOT / ".local" / "toolchain" / "android-sdk"

NATIVE_LIBRARIES = (
    "librexruntime.so",
    "librexgpu-fh1.so",
    "libmain.so",
)
FORZATECH_LIBRARIES = (
    "libshift_forzatech_render.so",
    "libshift_forzatech_audio.so",
)
ADRENOTOOLS_HOOKS = (
    "libhook_impl.so",
    "libmain_hook.so",
    "libfile_redirect_hook.so",
    "libgsl_alloc_hook.so",
)
BUNDLED_DRIVERS = ["turnip-gen8-v37"]


class AndroidError(RuntimeError):
    pass


def _exe(name: str) -> str:
    return name + (".exe" if WINDOWS else "")


def _script(name: str) -> str:
    return name + (".bat" if WINDOWS else "")


def sdk_root() -> Path:
    candidates = [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT")]
    if WINDOWS and os.environ.get("LOCALAPPDATA"):
        candidates.append(str(Path(os.environ["LOCALAPPDATA"]) / "Android" / "Sdk"))
    home = Path.home()
    candidates += [
        str(home / "Library" / "Android" / "sdk"),
        str(home / "Android" / "Sdk"),
        str(LOCAL_SDK),
    ]
    for candidate in candidates:
        if candidate and (Path(candidate) / "platform-tools").is_dir():
            return Path(candidate)
    return LOCAL_SDK


def _pinned_tool(name: str) -> Path | None:
    try:
        entry = json.loads((ROOT / "config" / "release-toolchain.json")
                           .read_text(encoding="utf-8"))[name]
    except (OSError, KeyError, json.JSONDecodeError):
        return None
    path = ROOT / entry["install_path"] / entry["executable"]
    return path if path.is_file() else None


class Tools:
    def __init__(self) -> None:
        self.sdk = sdk_root()
        pins = CONFIG["android_sdk"]
        self.ndk = self.sdk / "ndk" / pins["ndk"]
        build_tools = self.sdk / "build-tools" / pins["build_tools"]
        self.android_jar = self.sdk / "platforms" / pins["platform"] / "android.jar"
        self.adb = self.sdk / "platform-tools" / _exe("adb")
        self.aapt2 = build_tools / _exe("aapt2")
        self.d8 = build_tools / _script("d8")
        java_home = os.environ.get("JAVA_HOME")
        javac = Path(java_home) / "bin" / _exe("javac") if java_home else None
        self.javac = javac if javac and javac.is_file() else shutil.which("javac")
        host = "windows-x86_64" if WINDOWS else f"{platform.system().lower()}-x86_64"
        prebuilt = self.ndk / "toolchains" / "llvm" / "prebuilt" / host
        self.llvm_bin = prebuilt / "bin"
        self.strip = self.llvm_bin / _exe("llvm-strip")
        self.libcxx = prebuilt / "sysroot" / "usr" / "lib" / "aarch64-linux-android" / "libc++_shared.so"
        self.cmake = _pinned_tool("cmake") or shutil.which("cmake")
        self.ninja = _pinned_tool("ninja") or shutil.which("ninja")
        self.python = _pinned_tool("python") or Path(sys.executable)

    def missing(self) -> list[str]:
        required = {
            "NDK " + CONFIG["android_sdk"]["ndk"]: self.ndk / "build" / "cmake" / "android.toolchain.cmake",
            "platform-tools (adb)": self.adb,
            "build-tools " + CONFIG["android_sdk"]["build_tools"]: self.aapt2,
            CONFIG["android_sdk"]["platform"]: self.android_jar,
            f"JDK {CONFIG['jdk_major']} or newer (javac)": self.javac,
            "CMake": self.cmake,
            "Ninja": self.ninja,
        }
        return [name for name, path in required.items() if not path or not Path(path).exists()]


def run(command: list, **kwargs) -> subprocess.CompletedProcess:
    completed = subprocess.run([str(part) for part in command], **kwargs)
    if completed.returncode:
        raise AndroidError(f"{Path(str(command[0])).name} failed ({completed.returncode})")
    return completed


def adb(tools: Tools, args: argparse.Namespace, *command, **kwargs):
    prefix = [tools.adb] + (["-s", args.serial] if args.serial else [])
    return run(prefix + list(command), **kwargs)


def adb_output(tools: Tools, args: argparse.Namespace, command: str) -> str:
    prefix = [str(tools.adb)] + (["-s", args.serial] if args.serial else [])
    return subprocess.run(prefix + ["shell", command], capture_output=True, text=True).stdout.strip()


def device_root(tools: Tools, args: argparse.Namespace) -> str:
    if getattr(args, "device_root", None):
        return args.device_root.rstrip("/")
    roots = [f"/sdcard/Android/data/{PACKAGE}/files"] + [
        f"/storage/{volume}/Android/data/{PACKAGE}/files"
        for volume in adb_output(tools, args, "ls /storage").split()
        if volume not in ("emulated", "self")
    ]
    for root in roots:
        if adb_output(tools, args, f"[ -f '{root}/game/disc/default.xex' ] && echo yes") == "yes":
            return root
    return roots[0]


def share_with_app(tools: Tools, args: argparse.Namespace, *remote: str) -> None:
    for path in remote:
        adb(tools, args, "shell", f"find '{path}' -user shell -exec chmod a+rwX {{}} +")


def build_directory() -> Path:
    return ROOT / "out" / "build" / CONFIG["configure_preset"]


def _version() -> tuple[str, int]:
    name = os.environ.get("COBALT_SHIFT_VERSION") or CONFIG.get("version", "0.1.0")
    major, minor, patch = (int(part) for part in name.split("-")[0].split(".")[:3])
    return name, major * 10000 + minor * 100 + patch


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest().upper()


def host_generator() -> Path | None:
    suffix = ".exe" if WINDOWS else ""
    kit = ROOT / ".local" / "shiftglue-kit" / "bin" / f"rexglue{suffix}"
    if kit.is_file():
        return kit
    host = "win" if WINDOWS else ("mac" if platform.system() == "Darwin" else "linux")
    arch = "amd64" if platform.machine().lower() in ("amd64", "x86_64") else "arm64"
    for rel in (
        f"thirdparty/shiftglue-sdk/out/{host}-{arch}/Release/rexglue{suffix}",
        f"thirdparty/shiftglue-sdk/out/{host}-{arch}/rexglue{suffix}",
    ):
        cand = ROOT / rel
        if cand.is_file():
            return cand
    return None


def _cached(directory: Path, name: str) -> str | None:
    try:
        for line in (directory / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith(name + ":"):
                return line.split("=", 1)[1]
    except OSError:
        pass
    return None


def configured(directory: Path) -> bool:
    return (directory / "CMakeCache.txt").is_file() and (directory / "build.ninja").is_file()


def doctor(args: argparse.Namespace) -> int:
    tools = Tools()
    missing = tools.missing()
    for line in (
        f"sdk: {tools.sdk}",
        f"ndk: {tools.ndk}",
        f"aapt2: {tools.aapt2}",
        f"d8: {tools.d8}",
        f"javac: {tools.javac}",
        f"cmake: {tools.cmake}",
        f"ninja: {tools.ninja}",
        f"host_rexglue: {host_generator()}",
    ):
        print(line)
    if missing:
        print("missing: " + ", ".join(missing), file=sys.stderr)
        return 1
    print("ready")
    return 0


def download_driver(entry: dict, label: str) -> Path:
    DOWNLOADS.mkdir(parents=True, exist_ok=True)
    url = entry["url"]
    name = url.replace("\\", "/").rsplit("/", 1)[1].replace("%2B", "+")
    target = DOWNLOADS / name
    want = entry["sha256"].upper()
    if target.is_file() and _sha256(target) == want:
        return target
    partial = target.with_name(target.name + ".partial")
    request = urllib.request.Request(url, headers={"User-Agent": "cobalt-shift-setup"})
    with urllib.request.urlopen(request, timeout=60) as response, partial.open("wb") as stream:
        while block := response.read(1 << 20):
            stream.write(block)
    partial.replace(target)
    if _sha256(target) != want:
        target.unlink()
        raise AndroidError(f"{label} from {url} failed SHA-256 verification")
    return target


def unpack_zip(archive: Path, install: Path) -> None:
    staging = install.with_name(install.name + ".staging")
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    with zipfile.ZipFile(archive) as zipped:
        zipped.extractall(staging)
    entries = list(staging.iterdir())
    source = entries[0] if len(entries) == 1 and entries[0].is_dir() else staging
    if install.exists():
        shutil.rmtree(install)
    install.parent.mkdir(parents=True, exist_ok=True)
    source.rename(install)
    if staging.exists():
        shutil.rmtree(staging)


def bundled_driver_files() -> list[tuple[Path, str]]:
    files = []
    for name in BUNDLED_DRIVERS:
        binary = WORK / "drivers" / name
        found = sorted(binary.glob("*")) if binary.is_dir() else []
        # Reuse cached Turnip driver from sibling repos offline if present.
        if not any(p.suffix == ".so" for p in found):
            for sibling in ("lavender-shift", "horizon1-recomp"):
                sib_drv = ROOT.parent / sibling / ".local" / "android" / "drivers" / name
                if sib_drv.is_dir() and any(sib_drv.glob("*.so")):
                    binary.mkdir(parents=True, exist_ok=True)
                    for item in sib_drv.iterdir():
                        if item.is_file():
                            shutil.copy2(item, binary / item.name)
                    found = sorted(binary.glob("*"))
                    break
        entry = CONFIG.get("drivers", {}).get(name)
        if not any(p.suffix == ".so" for p in found) and entry:
            try:
                archive = download_driver(entry, f"the {name} driver")
                unpack_zip(archive, binary)
                archive.unlink()
                found = sorted(binary.glob("*"))
            except Exception as error:  # noqa: BLE001
                print(f"warning: could not fetch bundled driver {name}: {error}")
        if not any(p.suffix == ".so" for p in found):
            print(f"warning: bundled driver {name} missing from {binary}; skipping")
            continue
        notice = ROOT / "android" / "drivers" / name
        for path in found + (sorted(notice.glob("*")) if notice.is_dir() else []):
            if path.is_file():
                files.append((path, f"assets/drivers/{name}/{path.name}"))
    return files


def _java_parts(tools: Tools, staging: Path, version_name: str, version_code: int) -> tuple[Path, Path]:
    (staging / "classes").mkdir(parents=True, exist_ok=True)
    (staging / "dex").mkdir(exist_ok=True)
    manifest = (ROOT / "android" / "AndroidManifest.xml").read_text(encoding="utf-8")
    manifest = manifest.replace("<manifest ", f'<manifest package="{PACKAGE}" ', 1)
    (staging / "AndroidManifest.xml").write_text(manifest, encoding="utf-8")
    unsigned = staging / "unsigned.apk"
    resources = staging / "resources.zip"
    run([tools.aapt2, "compile", "--dir", ROOT / "android" / "res", "-o", resources])
    run([
        tools.aapt2, "link", "-o", unsigned, "-I", tools.android_jar,
        "--manifest", staging / "AndroidManifest.xml", resources,
        "--min-sdk-version", str(CONFIG["min_sdk"]),
        "--target-sdk-version", str(CONFIG["target_sdk"]),
        "--version-name", version_name, "--version-code", str(version_code),
    ])
    sdl_java = (ROOT / "thirdparty" / "shiftglue-sdk" / "thirdparty" / "sdl3"
                / "android-project" / "app" / "src" / "main" / "java")
    sources = sorted(sdl_java.rglob("*.java")) + sorted((ROOT / "android" / "java").rglob("*.java"))
    run([
        tools.javac, "-source", "1.8", "-target", "1.8", "-nowarn", "-Xlint:-options",
        "-bootclasspath", tools.android_jar, "-classpath", tools.android_jar,
        "-encoding", "UTF-8", "-d", staging / "classes", *sources,
    ])
    classes = staging / "classes.jar"
    with zipfile.ZipFile(classes, "w", zipfile.ZIP_DEFLATED) as jar:
        for path in sorted((staging / "classes").rglob("*.class")):
            jar.write(path, path.relative_to(staging / "classes").as_posix())
    run([
        tools.d8, "--release", "--min-api", str(CONFIG["min_sdk"]),
        "--lib", tools.android_jar, "--output", staging / "dex", classes,
    ])
    return unsigned, staging / "dex" / "classes.dex"


def build(args: argparse.Namespace) -> int:
    tools = Tools()
    missing = tools.missing()
    if missing:
        raise AndroidError("missing " + ", ".join(missing))
    if not (ROOT / ".local" / "generated" / "default" / "sources.cmake").is_file():
        raise AndroidError("generated FM3 code missing under .local/generated/default/; build PC first")
    generator = host_generator()
    if not generator:
        raise AndroidError("host rexglue generator missing; build PC first")
    environment = dict(os.environ, ANDROID_NDK_HOME=str(tools.ndk))
    directory = build_directory()
    toolchain = (tools.ndk / "build" / "cmake" / "android.toolchain.cmake").as_posix()
    stale = configured(directory) and (
        Path(_cached(directory, "CMAKE_TOOLCHAIN_FILE") or toolchain) != Path(toolchain)
    )
    if stale:
        (directory / "CMakeCache.txt").unlink()
    if stale or not configured(directory):
        run([
            tools.cmake, "--preset", CONFIG["configure_preset"],
            f"-DREXSDK_DIR={(ROOT / 'thirdparty' / 'shiftglue-sdk').as_posix()}",
            f"-DCOBALT_SHIFT_HOST_CODEGEN={generator.as_posix()}",
            "-DREXGLUE_ENABLE_TRACY=OFF",
            f"-DCMAKE_MAKE_PROGRAM={tools.ninja}",
            f"-DPython3_EXECUTABLE={tools.python}",
            f"-DPYTHON_EXECUTABLE={tools.python}",
        ], cwd=ROOT, env=environment)
    targets = ["cobalt_shift"] + [Path(name).stem.removeprefix("lib") for name in ADRENOTOOLS_HOOKS]
    command = [tools.cmake, "--build", directory, "--target", *targets]
    if args.jobs:
        command += ["-j", str(args.jobs)]
    run(command, cwd=ROOT, env=environment)
    return package(args, tools)


def package(args: argparse.Namespace, tools: Tools | None = None) -> int:
    tools = tools or Tools()
    directory = build_directory()
    places = [directory, ROOT / "thirdparty" / "shiftglue-sdk" / "out" / "android-arm64"]
    libraries: list[Path] = []
    for name in NATIVE_LIBRARIES + ADRENOTOOLS_HOOKS:
        found = [path for place in places if place.is_dir()
                 for path in place.glob(f"**/{name}") if "CMakeFiles" not in path.parts]
        if not found:
            raise AndroidError(f"{name} is not built in {directory}")
        libraries.append(max(found, key=lambda path: path.stat().st_mtime))

    ft_places = [
        ROOT / "android" / "libs" / CONFIG["abi"],
        directory,
        ROOT.parent / "shift-engine" / "build-android-arm64" / "libs",
    ]
    for name in FORZATECH_LIBRARIES:
        matched = None
        for place in ft_places:
            if not place.is_dir():
                continue
            found = [path for path in place.glob(f"**/{name}") if "CMakeFiles" not in path.parts]
            if found:
                matched = max(found, key=lambda path: path.stat().st_mtime)
                break
        if not matched:
            raise AndroidError(f"{name} not found in android/libs/{CONFIG['abi']} or shift-engine")
        libraries.append(matched)
    libraries.append(tools.libcxx)

    staging = WORK / "package"
    if staging.exists():
        shutil.rmtree(staging)
    (staging / "lib").mkdir(parents=True)
    version_name, version_code = _version()
    unsigned, dex = _java_parts(tools, staging, version_name, version_code)

    stripped: list[Path] = []
    so_hashes: dict[str, str] = {}
    for library in libraries:
        target = staging / "lib" / library.name
        if library.name in FORZATECH_LIBRARIES:
            # Preserve exact verified prebuilt Wave 5A .so bytes & SHA256.
            shutil.copy2(library, target)
        else:
            run([tools.strip, "--strip-debug", "-o", target, library])
        stripped.append(target)
        so_hashes[library.name] = _sha256(target)

    # Verify 16 KiB ELF LOAD alignment on every packaged native library.
    readelf = tools.llvm_bin / _exe("llvm-readelf")
    for library in stripped:
        segments = subprocess.run([str(readelf), "-lW", str(library)],
                                  capture_output=True, text=True).stdout.splitlines()
        aligns = {int(line.split()[-1], 16) for line in segments if line.strip().startswith("LOAD")}
        if not aligns or min(aligns) < 0x4000:
            raise AndroidError(f"{library.name} has LOAD alignment < 16 KiB ({aligns})")

    try:
        commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT,
                                capture_output=True, text=True).stdout.strip()
    except OSError:
        commit = ""
    (staging / "cobalt_shift_build.json").write_text(json.dumps({
        "schema_version": 1,
        "version": version_name,
        "commit": commit,
        "built_utc": datetime.now(timezone.utc).isoformat(),
        "forzatech_sha256": {k: so_hashes[k] for k in FORZATECH_LIBRARIES},
    }, indent=2) + "\n", encoding="utf-8")

    with zipfile.ZipFile(unsigned, "a", compression=zipfile.ZIP_DEFLATED,
                         strict_timestamps=False) as apk:
        apk.write(dex, "classes.dex")
        apk.write(staging / "cobalt_shift_build.json", "assets/cobalt_shift_build.json")
        for library in stripped:
            apk.write(library, f"lib/{CONFIG['abi']}/{library.name}")
        for path, name in bundled_driver_files():
            apk.write(path, name)

    output = WORK / "cobalt-shift.apk"
    signing = WORK / "signing"
    key, certificate = apk_sign.signing_key(signing)
    output.write_bytes(apk_sign.sign(unsigned.read_bytes(), key, certificate))
    print(json.dumps({
        "apk": str(output),
        "bytes": output.stat().st_size,
        "version": version_name,
        "libraries": [path.name for path in stripped],
        "forzatech_sha256": {k: so_hashes[k] for k in FORZATECH_LIBRARIES},
    }, indent=2))
    return 0


def install(args: argparse.Namespace) -> int:
    tools = Tools()
    apk = WORK / "cobalt-shift.apk"
    if not apk.is_file():
        raise AndroidError("build the APK first (cobalt_android.py build)")
    adb(tools, args, "install", "-r", apk)
    return 0


def push_data(args: argparse.Namespace) -> int:
    tools = Tools()
    game = ROOT / ".local" / "game"
    if not (game / "disc" / "default.xex").is_file():
        raise AndroidError(f"Disc 1 not found at {game / 'disc'}")
    remote = device_root(tools, args)
    adb(tools, args, "shell", "mkdir", "-p", f"{remote}/game/disc", f"{remote}/user")

    folders_to_push = ["disc"]
    if (game / "content" / "0000000000000000" / "4D53084D" / "00000002").is_dir():
        folders_to_push.append("content")
    elif (game / "disc2-raw").is_dir():
        folders_to_push.append("disc2-raw")

    for folder in folders_to_push:
        src_root = game / folder
        adb(tools, args, "shell", "mkdir", "-p", f"{remote}/game/{folder}")
        subdirs = sorted(f"{remote}/game/{folder}/{p.relative_to(src_root).as_posix()}"
                         for p in src_root.rglob("*") if p.is_dir())
        for start in range(0, len(subdirs), 64):
            adb(tools, args, "shell", "mkdir -p " + " ".join(f"'{p}'" for p in subdirs[start:start + 64]))
        for entry in sorted(src_root.iterdir()):
            adb(tools, args, "push", "--sync", entry, f"{remote}/game/{folder}/")

    share_with_app(tools, args, f"{remote}/game", f"{remote}/user")
    print(f"pushed {', '.join(folders_to_push)} to {remote}/game")
    return 0


def push_driver(args: argparse.Namespace) -> int:
    tools = Tools()
    source = args.driver.resolve()
    name = args.name or source.stem.lower()
    staging = WORK / "driver-staging" / name
    if staging.exists():
        shutil.rmtree(staging)
    if source.is_dir():
        shutil.copytree(source, staging)
    else:
        with zipfile.ZipFile(source) as archive:
            archive.extractall(staging)
    if not any(staging.glob("*.so")):
        raise AndroidError(f"{source} contains no .so driver")
    root = device_root(tools, args)
    remote = f"{root}/user/drivers/{name}"
    adb(tools, args, "shell", "rm", "-rf", remote)
    adb(tools, args, "shell", "mkdir", "-p", remote)
    adb(tools, args, "push", f"{staging}{os.sep}.", remote, stdout=subprocess.DEVNULL)
    share_with_app(tools, args, f"{root}/user/drivers")
    print(f"driver {name}: run with --android_gpu_driver={name}")
    return 0


def run_game(args: argparse.Namespace) -> int:
    tools = Tools()
    extras: list[str] = []
    if args.game_arguments:
        extras += ["--esa", "args", ",".join(args.game_arguments)]
    adb(tools, args, "shell", "am", "start", "-S", "-W", "-n", f"{PACKAGE}/{ACTIVITY}", *extras,
        stdout=subprocess.DEVNULL)
    return 0


def stop(args: argparse.Namespace) -> int:
    adb(Tools(), args, "shell", "am", "force-stop", PACKAGE)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serial", help="adb device serial")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("doctor").set_defaults(handler=doctor)
    cmd = sub.add_parser("build")
    cmd.add_argument("--jobs", type=int)
    cmd.set_defaults(handler=build)
    sub.add_parser("package").set_defaults(handler=package)
    sub.add_parser("install").set_defaults(handler=install)
    cmd = sub.add_parser("push-data")
    cmd.add_argument("--device-root")
    cmd.set_defaults(handler=push_data)
    cmd = sub.add_parser("push-driver")
    cmd.add_argument("driver", type=Path)
    cmd.add_argument("--name")
    cmd.add_argument("--device-root")
    cmd.set_defaults(handler=push_driver)
    cmd = sub.add_parser("run")
    cmd.add_argument("game_arguments", nargs="*")
    cmd.set_defaults(handler=run_game)
    sub.add_parser("stop").set_defaults(handler=stop)
    args = parser.parse_args()
    try:
        return args.handler(args)
    except AndroidError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
