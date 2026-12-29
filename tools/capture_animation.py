"""Reproduce the animation contact sheet from real D3D11 frames. Requires Pillow."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
COLORS = [[1, .65, .28], [.66, .63, 1], [1, .40, .52]]
# Label, base pose, simulation ticks, facing, elevation, optional spine action.
POSES = [
    ("Idle", "Idle", 22, 145, 0, None),
    ("Run", "Run", 6, 105, 0, None),
    ("Strafe", "Left", 8, 177, 0, None),
    ("Backpedal", "Backward", 14, 122, 0, None),
    ("Jump", "Jump", 9, 127, .23, None),
    ("Fall", "Fall", 9, 210, .27, None),
    ("Land", "Land", 5, 151, 0, None),
    ("Hit", "Idle", 5, 136, 0, "Hit"),
    ("Run + pulse", "Run", 4, 97, 0, "FirePulse"),
    ("Run + orb", "Run", 5, 111, 0, "FireOrb"),
    ("Death", "Death", 27, 115, 0, None),
    ("Final pose", "Death", 96, 93, 0, None),
]


def pose(player, folder, spec, color):
    label, clip, ticks, yaw, elevation, overlay = spec
    scene = {
        "background": [.048, .084, .135],
        "camera": {"position": [-3.35, 0, 1.24], "pitch": -4, "fov": 40},
        "lights": [
            {"position": [-1.4, 1, 2.7], "radius": 4, "color": [1, .96, .93], "intensity": .94},
            {"position": [.8, -1.5, 2.2], "radius": 3, "color": [.44, .75, 1], "intensity": 1.65},
        ],
        "entities": [
            {"size": [6, 9, .1], "position": [0, 0, -.05], "color": [.13, .20, .27]},
            {"mesh": "soldier.glb", "name": "bot", "solid": False, "color": color,
             "position": [0, 0, elevation], "rotation": [0, yaw, 0],
             "animation": {"clip": clip, "loop": False}},
        ],
    }
    (folder / "scene.json").write_text(json.dumps(scene))
    script = ("function OnStart() Animation.overlay(World.find('bot'), '" + overlay +
              "', {root='Spine', fade=0.03}) end") if overlay else ""
    (folder / "main.lua").write_text(script)
    bmp = folder / "frame.bmp"
    subprocess.run([player, "--game", folder, "--frames", str(ticks), "--capture", bmp],
                   check=True, timeout=30, stdout=subprocess.DEVNULL)
    with Image.open(bmp) as source:
        return source.convert("RGB").resize((320, 320), Image.Resampling.LANCZOS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", type=Path, default=ROOT / "dist/GameEngine.exe")
    parser.add_argument("--out", type=Path, default=ROOT / "out/animation.png")
    args = parser.parse_args()
    sheet = Image.new("RGB", (4 * 324 + 12, 3 * 360 + 12), "#07121D")
    lettering = ImageDraw.Draw(sheet)
    font = ImageFont.truetype("segoeuib.ttf", 18)
    with tempfile.TemporaryDirectory(prefix="Rig captures ") as temp:
        folder = Path(temp)
        shutil.copyfile(ROOT / "games/Arena/models/soldier.glb", folder / "soldier.glb")
        (folder / "game.json").write_text(json.dumps(dict(name="Pose", width=640, height=640,
                                                         scene="scene.json", script="main.lua")))
        for i, spec in enumerate(POSES):
            x, y = 8 + i % 4 * 324, 8 + i // 4 * 360
            sheet.paste(pose(args.player.resolve(), folder, spec, COLORS[i % 3]), (x, y))
            lettering.text((x + 8, y + 324), spec[0], fill="#D6F3FF", font=font)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(args.out)


if __name__ == "__main__":
    main()
