import argparse
import sys

from BuildUtils import (
    BuildWineRuntimeEnvironment,
    build_dir_for,
    find_wine,
    resolve_config,
    resolve_platform,
    run,
)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Winux CTest suite")
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--release", action="store_true")
    parser.add_argument("--windows", action="store_true")
    parser.add_argument("--linux", action="store_true")
    args = parser.parse_args()

    config = resolve_config(args.debug, args.release)
    platform = resolve_platform(args.windows, args.linux)

    build_dir = build_dir_for(platform, config)
    if not build_dir.exists():
        print(f"error: build directory not found: {build_dir}", file=sys.stderr)
        return 1

    if platform == "Windows" and sys.platform != "win32":
        if not find_wine():
            print("error: --windows on non-Windows host requires 'wine' in PATH", file=sys.stderr)
            return 1
        try:
            testEnvironment = BuildWineRuntimeEnvironment()
        except RuntimeError as error:
            print(f"error: {error}", file=sys.stderr)
            return 1
    else:
        testEnvironment = None

    return run(
        ["ctest", "--test-dir", str(build_dir), "-C", config, "--output-on-failure"],
        environment=testEnvironment,
    )


if __name__ == "__main__":
    sys.exit(main())