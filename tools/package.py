"""Create source and portable archives from this checkout and a tested Release build."""
import argparse
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ("CMakeLists.txt", ".gitignore", "README.md", "LICENSE", "THIRD_PARTY.md",
          "docs", "games", "include", "src", "tests", "thirdparty", "tools")


def archive(destination, base, entries):
    with ZipFile(destination, "w", compression=ZIP_DEFLATED, compresslevel=9) as output:
        for name in entries:
            entry = base / name
            paths = sorted(entry.rglob("*")) if entry.is_dir() else [entry]
            for path in paths:
                if path.is_dir() or "__pycache__" in path.parts or path.suffix in (".obj", ".pyc"):
                    continue
                output.write(path, Path(destination.stem) / path.relative_to(base))
    print(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "build")
    parser.add_argument("--output", type=Path, default=ROOT / "out")
    parser.add_argument("--source-only", action="store_true")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    archive(args.output / "StandaloneEngine.zip", ROOT, SOURCE)
    if not args.source_only:
        with tempfile.TemporaryDirectory(prefix="GameEngine-package-") as work:
            player = Path(work)
            subprocess.run(["cmake", "--install", args.build, "--prefix", player,
                            "--config", "Release"], check=True, stdout=subprocess.DEVNULL)
            archive(args.output / "GameEngine-Win64.zip", player, ["."])
