import argparse
import sys

from BuildUtils import (
    PRESETS_FILE,
    preset_for,
    resolve_config,
    resolve_platform,
    run,
)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Winux via CMake presets")
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--release", action="store_true")
    parser.add_argument("--windows", action="store_true")
    parser.add_argument("--linux", action="store_true")
    args = parser.parse_args()

    config = resolve_config(args.debug, args.release)
    platform = resolve_platform(args.windows, args.linux)

    if not PRESETS_FILE.exists():
        print(f"error: {PRESETS_FILE} not found", file=sys.stderr)
        return 1

    preset = preset_for(platform, config)

    rc = run(["cmake", "--preset", preset])
    if rc != 0:
        return rc
    return run(["cmake", "--build", "--preset", preset])


if __name__ == "__main__":
    sys.exit(main())