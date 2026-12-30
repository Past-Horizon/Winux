import os
import shutil
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
BUILD_ROOT = REPO_ROOT / "WinuxBuild"
PRESETS_FILE = REPO_ROOT / "CMakePresets.json"


def resolve_config(debug: bool, release: bool) -> str:
    if debug == release:
        raise SystemExit("error: specify exactly one of --debug or --release")
    return "Debug" if debug else "Release"


def resolve_platform(windows: bool, linux: bool) -> str:
    if windows == linux:
        raise SystemExit("error: specify exactly one of --windows or --linux")
    return "Windows" if windows else "Linux"


def build_dir_for(platform: str, config: str) -> Path:
    return BUILD_ROOT / platform / config


def preset_for(platform: str, config: str) -> str:
    cfg = config.lower()
    if platform == "Linux":
        return f"linux-{cfg}"
    if sys.platform == "win32":
        return f"x64-{cfg}"
    return f"mingw-x64-{cfg}"


def find_wine() -> str | None:
    return shutil.which("wine")


def BuildWineRuntimeEnvironment() -> dict[str, str]:
    compiler = shutil.which("x86_64-w64-mingw32-g++")
    if compiler is None:
        raise RuntimeError("could not find 'x86_64-w64-mingw32-g++' in PATH")

    winePathTool = shutil.which("winepath")
    if winePathTool is None:
        raise RuntimeError("could not find 'winepath' in PATH")

    runtimeDirectories = []
    for dllName in ("libgcc_s_seh-1.dll", "libstdc++-6.dll"):
        result = subprocess.run(
            [compiler, f"-print-file-name={dllName}"],
            capture_output=True,
            text=True,
        )
        if result.returncode != 0:
            raise RuntimeError(
                f"MinGW could not locate {dllName}: {result.stderr.strip()}"
            )

        dllPath = Path(result.stdout.strip())
        if not dllPath.is_file():
            raise RuntimeError(
                f"MinGW runtime DLL was not found: {result.stdout.strip() or dllName}"
            )
        if dllPath.parent not in runtimeDirectories:
            runtimeDirectories.append(dllPath.parent)

    result = subprocess.run(
        [winePathTool, "-w", *(str(directory) for directory in runtimeDirectories)],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise RuntimeError(
            f"winepath could not convert MinGW runtime paths: {result.stderr.strip()}"
        )

    wineDirectories = [directory.strip() for directory in result.stdout.splitlines()]
    if len(wineDirectories) != len(runtimeDirectories):
        raise RuntimeError("winepath returned an unexpected number of runtime paths")

    environment = os.environ.copy()
    existingWinePath = environment.get("WINEPATH")
    if existingWinePath:
        wineDirectories.append(existingWinePath)
    environment["WINEPATH"] = ";".join(wineDirectories)
    return environment


def run(cmd: list[str], environment: dict[str, str] | None = None) -> int:
    print(f"> {' '.join(cmd)}")
    return subprocess.run(cmd, cwd=REPO_ROOT, env=environment).returncode