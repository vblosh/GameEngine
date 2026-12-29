"""Build the Arena soldier GLB from the checked-in source."""

from argparse import ArgumentParser
from pathlib import Path

from armor import carbine, helmet, limbs, palette, rig, torso
from glb import Soldier
from motion import animations


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=Path(__file__).resolve().parents[2] / "games/Arena/models/soldier.glb")
    args = parser.parse_args()
    soldier = Soldier()
    rig(soldier)
    palette(soldier)
    torso(soldier)
    helmet(soldier)
    limbs(soldier)
    carbine(soldier)
    animations(soldier)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    soldier.write(args.output)
    print(f"Wrote {args.output} ({args.output.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
