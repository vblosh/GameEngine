# Arena soldier

`games/Arena/models/soldier.glb` contains the original Arena character, armor, helmet, carbine prop, and motion clips. The Python generation sources in this directory define the geometry, material colors, rig, and animation curves. The GLB uses no external models, animation packs, textures, or Unreal Tournament files.

From the engine directory, rebuild the model and run the asset checks with Python 3.10 or later.

```powershell
python -B tools/soldier/generate.py
python -B tests/soldier_test.py
```

The GLB uses meters, +Y up, and +Z forward. Its feet rest at the origin and its helmet reaches approximately 1.8 m. Locomotion clips loop in place and the two-link leg rig controls foot placement. The `Muzzle` joint follows the carbine and can serve as an attachment point. `FirePulse`, `FireOrb`, and `Hit` animate the `Spine` branch, so they can be layered over movement. `Death` ends at 1.42 seconds.
