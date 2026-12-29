"""In-place locomotion and action clips for the Arena armor."""

from math import cos, pi, radians, sin, sqrt, tau

from glb import add, cross, dot, mul, norm, sub, unit


def product(a, b):
    av, aw = a[:3], a[3]
    bv, bw = b[:3], b[3]
    return (*add(add(mul(av, bw), mul(bv, aw)), cross(av, bv)), aw*bw-dot(av, bv))


def inverse(q):
    return (*mul(q[:3], -1), q[3])


def euler(x, y, z):
    a, b, c = (radians(v)*.5 for v in (x,y,z))
    return product((0, sin(b), 0, cos(b)),
                   product((0, 0, sin(c), cos(c)), (sin(a), 0, 0, cos(a))))


def align(source, destination):
    """Shortest rotation between the two leg directions."""
    a, b = unit(source), unit(destination)
    return unit((*cross(a, b), 1+dot(a, b)))


def smooth(t):
    return t*t*(3-2*t)


def track_clip(s, name, duration, count, make_frame):
    tracks = {}
    times = [duration * i / count for i in range(count+1)]
    for i in range(count+1):
        for (bone, path), value in make_frame(i/count).items():
            track = tracks.setdefault((bone, path), [])
            if path == "rotation" and track and dot(track[-1], value) < 0:
                value = mul(value, -1)
            track.append(value)
    s.clip(name, times, tracks)


def compress_legs(s, rise, target, weight_shift=0):
    """Plant each foot using a two-link leg solved against a forward knee plane."""
    rest_pelvis = s.rest["Pelvis"]
    offset = (0, rise, weight_shift)
    pelvis = add(rest_pelvis, offset)
    pose = {("Pelvis", "translation"): pelvis}
    for side in ("Left", "Right"):
        hip, knee, ankle = [s.rest[side+name] for name in ("Thigh", "Shin", "Foot")]
        goal, pitch = target(side, ankle)
        start = add(hip, offset)
        toward = sub(goal, start)
        distance = norm(toward)
        a = norm(sub(knee, hip))
        b = norm(sub(ankle, knee))
        distance = min(distance, a+b-.00005)
        axis = unit(toward)
        forward = (.08 if side == "Left" else -.08,0,1)
        knee_dir = unit(sub(forward, mul(axis, dot(forward, axis))))
        along = (a*a - b*b + distance*distance)/(2*distance)
        lift = sqrt(max(a*a-along*along, 0))
        mid = add(start, add(mul(axis, along), mul(knee_dir, lift)))
        end = add(start, mul(axis, distance))
        upper = align(sub(knee, hip), sub(mid, start))
        lower = align(sub(ankle, knee), sub(end, mid))
        pose[(side+"Thigh", "rotation")] = upper
        pose[(side+"Shin", "rotation")] = product(inverse(upper), lower)
        pose[(side+"Foot", "rotation")] = product(inverse(lower), euler(pitch,0,0))
    return pose


def gait(s, name, direction, duration, plant, span, run=False):
    x, z = direction
    length = sqrt(x*x+z*z)
    x, z = x/length, z/length
    stride_height = .210 if run else .094 + .028*abs(z)

    def frame(t):
        sway = sin(t*tau)
        rise = (-.055 if run else -.045) - (.029 if run else .016)*cos((t-plant*.5)*tau*2)
        def target(side, foot):
            phase = (t + (.5 if side == "Right" else 0)) % 1
            rest = add(foot, ((-.022 if side == "Right" else .022)*abs(x),0,0))
            if phase <= plant:
                u = phase / plant
                step = span*(1-2*u)
                pitch = -8*(1-u)**5 + (23 if run else 12)*u**6
                lift = max(.193*sin(radians(pitch)), -.100*sin(radians(pitch)))
            else:
                u = (phase-plant)/(1-plant)
                step = span*(2*smooth(u)-1)
                pitch = (23 if run else 12)*(1-u)**3 - 8*u**4
                lift = stride_height*sin(pi*u)**1.17
                lift += max(.193*sin(radians(pitch)), -.100*sin(radians(pitch)))
            return add(rest, (step*x,lift,step*z)), pitch
        lean = (16 if run else 8 if z < 0 else 4)*z + 1.6*cos(t*tau*2)
        pose = compress_legs(s, rise, target, z*(.036 if run else .017))
        pose[("Spine", "rotation")] = euler(lean, (3 if run else 2)*sway - 2*x, -2.0*x - 1.3*sway)
        pose[("Aim", "rotation")] = euler(-lean*.88, 0, 0)
        pose[("Head", "rotation")] = euler(-lean*.86, -1.6*sway + 2*x, .8*sway)
        return pose

    track_clip(s, name, duration, 36, frame)


def idle(s):
    def frame(t):
        breathing = sin(t*tau)
        pose = compress_legs(s, -.012+.004*breathing, lambda side, foot: (foot, 0))
        pose[("Spine", "rotation")] = euler(-.85*breathing, 1.1*sin(tau*t+.7), .65*breathing)
        pose[("Head", "rotation")] = euler(.75*breathing, -1.4*sin(tau*t+.7), -.35*breathing)
        return pose
    track_clip(s, "Idle", 2.8, 24, frame)


def airborne(s):
    transitions = {
        "Jump": (.29, [(0,0,3,-.03,.04,0), (.23,-.098,12,.04,.06,-7),
                       (.50,-.024,-2,.09,.13,-13), (1,.013,-5,.133,.178,-14)]),
        "Fall": (.68, [(0,.010,-5,.130,.170,-14), (.50,-.001,-2,.087,.191,-11),
                       (1,.010,-5,.130,.170,-14)]),
        "Land": (.35, [(0,-.013,-4,.022,.035,3), (.32,-.160,15,-.026,.018,1),
                       (.58,-.095,7,-.018,.010,0), (1,-.012,0,0,0,0)]),
    }
    for name, (duration, keyframes) in transitions.items():
        def frame(t):
            for left,right in zip(keyframes,keyframes[1:]):
                if t <= right[0]:
                    blend = smooth((t-left[0])/(right[0]-left[0]))
                    y, lean, z, lift, pitch = [a+(b-a)*blend for a,b in zip(left[1:],right[1:])]
                    break
            def target(side, foot):
                sign = 1 if side == "Left" else -1
                return add(foot, (sign*.04*lift, lift*(1 if sign > 0 else .60), z*sign)), pitch
            pose = compress_legs(s, y, target)
            pose[("Spine", "rotation")] = euler(lean, 0, -lift*14)
            pose[("Head", "rotation")] = euler(-lean*.48, 0, lift*8)
            return pose
        track_clip(s, name, duration, 18, frame)


def combat(s):
    actions = {
        "FirePulse": (.16, [(0,0,0,0), (.22,-6,2,-.022), (.52,-2,-1,-.009), (1,0,0,0)]),
        "FireOrb": (.35, [(0,0,0,0), (.17,-13,4,-.052), (.37,-6,2,-.023), (.71,1.3,-1.7,-.007), (1,0,0,0)]),
        "Hit": (.27, [(0,0,0,0), (.22,-11,11,-.025), (.43,-5,17,-.017), (.70,3,7,-.006), (1,0,0,0)]),
    }
    for name, (duration, keyframes) in actions.items():
        def frame(t):
            for left, right in zip(keyframes,keyframes[1:]):
                if t <= right[0]:
                    w = smooth((t-left[0])/(right[0]-left[0]))
                    x, y, recoil = [a+(b-a)*w for a,b in zip(left[1:],right[1:])]
                    break
            pose = {("Spine","rotation"): euler(x,y,y*.28),
                    ("Aim","rotation"): euler(0,0,0),
                    ("Head","rotation"): euler(-x*.60,-y*.32,-y*.33)}
            if name != "Hit":
                # Both grip chains and the weapon move together on recoil.
                for part in ("RightUpperArm", "LeftUpperArm", "Weapon"):
                    rest = sub(s.rest[part], s.rest["Aim"])
                    pose[(part,"translation")] = add(rest,(0,.27*abs(recoil),recoil))
            return pose
        track_clip(s, name, duration, 20, frame)


def death(s):
    # A hit rocks the chest, the lead knee gives way, and the back meets the ground.
    poses = [
        # time, hip rise, hip pitch, roll, spine pitch, knee curl, neck droop
        (0,      0,     0,     0,    0,    0,    0),
        (.10,   .021,  -8,    -3,  -10,    6,    7),
        (.25,  -.113, -22,   -10,  -11,   33,   17),
        (.42,  -.310, -43,   -13,   -6,   47,   24),
        (.61,  -.555, -69,   -10,    7,   34,   28),
        (.76,  -.727, -88,    -7,    4,   14,   21),
        (.85,  -.716, -85,    -7,    8,   12,   15),
        (1,    -.744, -89,    -8,    6,    9,   19),
    ]
    def frame(t):
        for left,right in zip(poses,poses[1:]):
            if t <= right[0]:
                u = smooth((t-left[0])/(right[0]-left[0]))
                y, pitch, roll, counterlean, knee, neck = [a+(b-a)*u for a,b in zip(left[1:],right[1:])]
                break
        return {
            ("Pelvis","translation"): add(s.rest["Pelvis"], (0,y,0)),
            ("Pelvis","rotation"): euler(pitch, roll*.75, roll),
            ("Spine","rotation"): euler(counterlean, roll*.40, roll*.28),
            ("Head","rotation"): euler(neck, -roll, -roll*.25),
            ("LeftThigh","rotation"): euler(knee*.68, 0, roll*.72),
            ("RightThigh","rotation"): euler(knee*.86, 0, -roll),
            ("LeftShin","rotation"): euler(-knee, 0, 0),
            ("RightShin","rotation"): euler(-knee*1.12, 0, 0),
            ("RightFoot","rotation"): euler(knee*.38, 0, 0),
            ("LeftFoot","rotation"): euler(knee*.22, 0, 0),
        }
    track_clip(s, "Death", 1.42, 42, frame)


def animations(s):
    idle(s)
    gait(s, "Walk", (0,1), .78,.53,.219)
    gait(s, "Run", (0,1), .54,.19,.320, True)
    gait(s, "Backward", (0,-1), .67,.28,.230)
    gait(s, "Left", (1,0), .64,.24,.156)
    gait(s, "Right", (-1,0), .64,.24,.156)
    gait(s, "ForwardLeft", (1,1), .66,.28,.227)
    gait(s, "ForwardRight", (-1,1), .66,.28,.227)
    gait(s, "BackwardLeft", (1,-1), .66,.28,.227)
    gait(s, "BackwardRight", (-1,-1), .66,.28,.227)
    airborne(s)
    combat(s)
    death(s)
