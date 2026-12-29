"""Original Arena combat armor, helmet and prop geometry."""

from math import cos, sin, tau

from glb import add, mul, sub, unit


def rig(s):
    s.bone("Root", None, (0, 0, 0))
    s.bone("Pelvis", "Root", (0, .955, 0))
    s.bone("Spine", "Pelvis", (0, 1.075, 0))
    s.bone("Neck", "Spine", (0, 1.478, -.015))
    s.bone("Head", "Neck", (0, 1.578, -.013))
    s.bone("Aim", "Spine", (0, 1.429, -.012))
    s.bone("RightUpperArm", "Aim", (-.229, 1.429, -.012))
    s.bone("RightForearm", "RightUpperArm", (-.298, 1.188, .038))
    s.bone("RightHand", "RightForearm", (-.115, 1.306, .178))
    s.bone("LeftUpperArm", "Aim", (.229, 1.429, -.012))
    s.bone("LeftForearm", "LeftUpperArm", (.125, 1.205, .123))
    s.bone("LeftHand", "LeftForearm", (-.084, 1.294, .346))
    s.bone("Weapon", "Aim", (-.112, 1.371, -.048))
    s.bone("Muzzle", "Weapon", (-.112, 1.371, .545))
    for side, sign in (("Right", -1), ("Left", 1)):
        z = -.035 if sign < 0 else .024
        s.bone(side+"Thigh", "Pelvis", (sign*.113, .935, 0))
        s.bone(side+"Shin", side+"Thigh", (sign*.127, .517, .034 + z/2))
        s.bone(side+"Foot", side+"Shin", (sign*.149, .111, z))


def palette(s):
    s.material("Graphite ballistic textile", (.09, .106, .126))
    s.material("Seams and seals", (.039, .048, .063))
    s.material("Ceramic alloy", (.74, .75, .76), .32, .42)
    s.material("Structural armor", (.36, .39, .42), .35, .50)
    s.material("Brushed leading edges", (.88, .89, .90), .46, .38)
    s.material("Fasteners", (.24, .26, .28), .47, .40)
    s.material("Visor glass", (.075, .246, .285), .35, .21)
    s.material("Visor coating", (.235, .485, .525), .36, .18)
    s.material("Visor reflection", (.73, .90, .92), .28, .23)
    s.material("Indicators", (.22, .76, .77), .08, .27)
    s.material("Prop housing", (.15, .175, .196), .38, .44)


FABRIC = "Graphite ballistic textile"
SEAL = "Seams and seals"
PLATE = "Ceramic alloy"
FRAME = "Structural armor"
EDGE = "Brushed leading edges"
BOLT = "Fasteners"
LIGHT = "Indicators"
BODY = "Prop housing"


def pin(s, bone, x, y, z, radius=.007):
    s.tube(bone, BOLT, (x, y, z), (x, y, z+.007), radius, 8)
    s.tube(bone, EDGE, (x, y, z+.007), (x, y, z+.009), radius*.57, 6)


def torso(s):
    s.loft("Pelvis", FABRIC, (0,.850,-.016), (0,1.122,-.012),
           [(0,.106,.066), (.20,.174,.095), (.49,.183,.105), (.72,.148,.098), (1,.151,.087)], 24)
    s.loft("Spine", FABRIC, (0,1.028,-.010), (0,1.503,-.017),
           [(0,.146,.095), (.23,.162,.102), (.47,.196,.112), (.74,.226,.122),
            (.89,.197,.101), (.98,.094,.069), (1,.077,.064)], 24)
    s.loft("Pelvis", FRAME, (0,.966,-.008), (0,1.053,-.008),
           [(0,.159,.095), (.11,.176,.109), (.80,.177,.110), (1,.163,.102)], 18)
    s.box("Pelvis", SEAL, (0,1.001,.109), (.124,.073,.035), .012)
    s.box("Pelvis", PLATE, (0,1.001,.128), (.090,.048,.018), .010)
    s.box("Pelvis", BOLT, (0,1.001,.140), (.047,.013,.008), .003)
    for sign in (-1, 1):
        for i in range(3):
            x = sign*(.080 + .028*i)
            s.box("Pelvis", FABRIC, (x, .997, .103 - .014*i), (.022,.073,.017), .004)
        s.box("Pelvis", FRAME, (sign*.129,.963,-.066), (.092,.125,.082), .010)
        s.box("Pelvis", SEAL, (sign*.132,.999,-.097), (.073,.033,.027), .007)

    outline = [(-.189,1.286),(-.102,1.236),(.102,1.236),(.189,1.286),
               (.218,1.389),(.165,1.450),(.074,1.472),(-.074,1.472),(-.165,1.450),(-.218,1.389)]
    s.plate("Spine", SEAL, outline, .066, .118, .014)
    for sign in (-1, 1):
        outline = [(sign*x,y) for x,y in [(0.017,1.303),(.091,1.270),(.161,1.295),(.200,1.365),
                                                  (.192,1.401),(.147,1.439),(.041,1.441),(.018,1.420)]]
        if sign < 0:
            outline.reverse()
        s.plate("Spine", FRAME, outline, .092, .137, .013)
        inset = [(sign*.112+(x-sign*.112)*.86, 1.36+(y-1.36)*.83) for x,y in outline]
        s.plate("Spine", PLATE, inset, .120, .151, .014)
        pin(s, "Spine", sign*.159, 1.392, .152)
        pin(s, "Spine", sign*.098, 1.308, .151, .005)
        s.box("Spine", FRAME, (sign*.134,1.356,.152), (.051,.014,.006), .002)
        s.box("Spine", LIGHT, (sign*.134,1.356,.157), (.032,.005,.003), .001)

    for index, (y, width) in enumerate([(1.248,.242), (1.192,.229), (1.137,.212), (1.087,.205)]):
        depth = .135-index*.007
        outline = [(-width/2,y-.016),(-width*.31,y-.029),(width*.31,y-.029),
                   (width/2,y-.016),(width*.48,y+.021),(-width*.48,y+.021)]
        s.plate("Spine", SEAL, outline, .046, depth, .005)
        s.box("Spine", FRAME, (0,y+.004,depth), (width*.72,.024,.016), .008)

    for sign in (-1,1):
        s.loft("Spine", FRAME, (sign*.145,1.122,-.019), (sign*.176,1.298,-.012),
               [(0,.024,.078), (.13,.044,.090), (.82,.050,.100), (1,.024,.085)], 12)
        for offset in range(3):
            s.tube("Spine", SEAL, (sign*(.152+.009*offset),1.144+.035*offset,-.101),
                   (sign*(.152+.009*offset),1.144+.035*offset,.073), .006, 8)

    # The segmented back shell keeps the same silhouette from behind.
    s.box("Spine", SEAL, (0,1.295,-.115), (.287,.323,.078), .022)
    s.box("Spine", FRAME, (0,1.298,-.157), (.198,.278,.043), .022)
    s.box("Spine", PLATE, (0,1.354,-.177), (.137,.133,.029), .013)
    for i in range(5):
        s.box("Spine", BODY, (0,1.207+i*.015,-.177), (.093,.007,.012), .002)
    for sign in (-1,1):
        s.box("Spine", PLATE, (sign*.117,1.318,-.146), (.065,.244,.056), .018)
        s.box("Spine", EDGE, (sign*.117,1.383,-.173), (.034,.040,.012), .006)
        s.box("Spine", LIGHT, (sign*.117,1.222,-.175), (.027,.012,.008), .002)
        s.tube("Spine", FABRIC, (sign*.104,1.149,-.139), (sign*.077,1.099,-.105), .016, 10)


def helmet(s):
    s.loft("Neck", SEAL, (0,1.450,-.014),(0,1.605,-.018),
           [(0,.091,.069), (.25,.092,.073), (.40,.063,.056), (1,.067,.061)], 20)
    for i in range(4):
        y = 1.503 + .013*i
        s.loft("Neck", FABRIC, (0,y,-.015),(0,y+.009,-.015),
               [(0,.070,.062), (1,.070,.062)], 16)
    s.loft("Head", FRAME, (0,1.545,.007),(0,1.804,-.019),
           [(0,.060,.062), (.10,.087,.089), (.27,.107,.116), (.49,.119,.122),
            (.65,.118,.115), (.80,.102,.100), (.94,.066,.071), (1,.020,.023)], 32)
    s.loft("Head", PLATE, (0,1.666,-.011),(0,1.807,-.022),
           [(0,.111,.112), (.13,.119,.116), (.35,.116,.111),
            (.60,.102,.094), (.85,.073,.069), (.96,.044,.045), (1,.020,.025)], 32)
    # Continuous beveled face shield, with a second interior coating behind the brow.
    def shield(material, top, bottom, width, offset, style):
        points, normals = [], []
        count = 19
        for row, y in enumerate((bottom, top)):
            for i in range(count):
                u = i/9-1
                edge = abs(u)
                x = width*u*(1.0 if row else .93)
                py = y + (.024 if row == 0 else .004)*edge**2 + style*(cos(u*1.7)-1)
                z = .137 + offset - .058*edge**2
                points.append((x, py, z))
                normals.append(unit((1.0*u, -.15 if row == 0 else .18, 1.0)))
        s.mesh("Head", material, points,
               [(i,i+1,i+1+count,i+count) for i in range(count-1)], normals)

    shield(SEAL, 1.717, 1.628, .114, .009, .004)
    shield("Visor glass", 1.709, 1.640, .109, .012, .003)
    shield("Visor coating", 1.708, 1.668, .108, .014, .003)
    shield("Visor reflection", 1.706, 1.694, .106, .016, .003)
    chin = [(-.068,1.552),(.068,1.552),(.088,1.587),(.080,1.621),
            (.053,1.633),(-.053,1.633),(-.080,1.621),(-.088,1.587)]
    s.plate("Head", SEAL, chin, .069, .124, .012)
    s.plate("Head", PLATE, [(-.049,1.561),(.049,1.561),(.068,1.598),
                                          (.052,1.611),(-.052,1.611),(-.068,1.598)], .104,.139,.009)
    for x in (-.033,-.016,0,.016,.033):
        s.box("Head", SEAL, (x,1.583,.141), (.008,.021,.005), .001)
    for sign in (-1,1):
        x = sign*.103
        s.tube("Head", SEAL, (x,1.656,-.019), (sign*.126,1.656,-.019), .048, 20)
        s.tube("Head", FRAME, (sign*.126,1.656,-.019), (sign*.136,1.656,-.019), .036, 16)
        s.tube("Head", PLATE, (sign*.136,1.656,-.019), (sign*.141,1.656,-.019), .027, 12)
        s.box("Head", EDGE,  (sign*.141,1.658,-.018), (.007,.013,.027), .003)
        s.box("Head", LIGHT, (sign*.145,1.658,-.020), (.004,.005,.014), .001)
        s.tube("Head", PLATE, (sign*.079,1.569,.077), (sign*.110,1.631,.058), .020, 10)


def limbs(s):
    for side, sign in (("Right", -1), ("Left", 1)):
        upper = side+"UpperArm"
        lower = side+"Forearm"
        hand = side+"Hand"
        shoulder, elbow, palm = (s.rest[name] for name in (upper, lower, hand))
        s.oval(upper, FABRIC, add(shoulder, (0,-.021,0)), (.144,.131,.147))
        s.loft(upper, FABRIC, shoulder, elbow,
               [(0,.068,.079), (.22,.083,.086), (.61,.063,.062), (1,.051,.056)])
        shoulder_center = add(shoulder, (sign*.048,-.036,-.007))
        s.loft(upper, SEAL, add(shoulder_center, (0,-.074,0)), add(shoulder_center, (0,.081,0)),
               [(0,.058,.068), (.19,.075,.096), (.63,.075,.106), (1,.052,.079)], 12)
        s.loft(upper, PLATE, add(shoulder_center, (sign*.010,-.061,0)), add(shoulder_center, (0,.078,0)),
               [(0,.056,.075), (.24,.079,.094), (.65,.079,.105), (.88,.063,.087), (1,.041,.067)],
               12, smooth=False)
        s.box(upper, EDGE, add(shoulder_center, (sign*.081,-.008,0)), (.012,.030,.111), .005)
        s.oval(lower, SEAL, elbow, (.126,.120,.123))
        s.loft(lower, FABRIC, elbow, palm,
               [(0,.054,.054), (.23,.066,.069), (.47,.061,.061), (.83,.050,.045), (1,.040,.041)])
        offset = (sign*.014, -.013, .013)
        fore_start = add(add(elbow, mul(sub(palm, elbow), .18)), offset)
        fore_end = add(add(elbow, mul(sub(palm, elbow), .83)), offset)
        s.loft(lower, FRAME, fore_start, fore_end,
               [(0,.057,.063), (.18,.062,.074), (.81,.054,.062), (1,.049,.051)], 12, smooth=False)
        fore_center = add(mul(add(fore_start, fore_end), .5), (0, .015, .041))
        direction = unit(sub(fore_end, fore_start))
        s.box(lower, PLATE, fore_center, (.090,.121,.043), .011, direction)
        s.box(lower, EDGE, add(fore_center, (0,.012,.020)), (.065,.069,.014), .005, direction)
        s.oval(hand, FABRIC, palm, (.098,.099,.108))
        if sign < 0:
            s.box(hand, FRAME, add(palm, (-.030,-.002,0)), (.031,.063,.068), .007)
            for i in range(4):
                y = palm[1] + .024 - .016*i
                s.tube(hand, SEAL, (-.130,y,.215), (-.083,y+.005,.202), .011, 8)
            s.tube(hand, FABRIC, (-.134,1.332,.184), (-.090,1.342,.153), .014, 10)
        else:
            s.box(hand, FRAME, add(palm, (.026,-.009,.002)), (.030,.062,.080), .008)
            for i in range(4):
                z = palm[2] + .031 - .017*i
                s.tube(hand, SEAL, (-.101,1.280,z), (-.147,1.303,z), .011, 8)
            s.tube(hand, FABRIC, (-.077,1.300,.319), (-.074,1.335,.302), .013, 10)

        thigh = side+"Thigh"
        shin = side+"Shin"
        foot = side+"Foot"
        hip, knee, ankle = (s.rest[name] for name in (thigh, shin, foot))
        s.loft(thigh, FABRIC, knee, hip,
               [(0,.062,.064), (.22,.074,.074), (.55,.093,.092), (.84,.110,.106), (1,.098,.092)], 18)
        s.loft(thigh, FRAME, add(knee, (0,.065,.016)), add(hip, (0,-.034,.019)),
               [(0,.057,.043), (.18,.080,.066), (.72,.101,.089), (1,.072,.054)], 14)
        x = hip[0]
        knee_z = knee[2]
        thigh_outline = [(x-.046,.590),(x+.043,.590),(x+.065,.679),(x+.080,.820),
                         (x+.047,.882),(x-.048,.875),(x-.079,.817),(x-.068,.687)]
        s.plate(thigh, PLATE, thigh_outline, .048+knee_z*.35, .102+knee_z*.35, .014)
        s.box(thigh, FRAME, (x,.792,.109+knee_z*.35), (.104,.059,.013), .005)
        for i in range(3):
            s.box(thigh, SEAL, (x,.778+.013*i,.117+knee_z*.35), (.071,.004,.004), .001)
        pin(s, thigh, x, .641, .106+knee_z*.35, .007)
        def knee_weights(point):
            upper_weight = min(1.0, max(0.0, (point[1]-knee[1]+.040)/.080))
            return [(thigh, upper_weight), (shin, 1-upper_weight)]

        s.oval(knee_weights, SEAL, knee, (.146,.142,.133))
        s.tube(shin, FRAME, add(knee,(-.072,0,0)), add(knee,(.072,0,0)), .045, 16)
        sx = knee[0]
        knee_outline = [(sx-.047,.456),(sx+.047,.456),(sx+.067,.517),(sx+.047,.561),
                        (sx-.047,.561),(sx-.067,.517)]
        s.plate(shin, FRAME, knee_outline, knee_z+.033,knee_z+.097,.011)
        s.plate(shin, PLATE, [(sx-.041,.473),(sx+.041,.473),(sx+.058,.517),(sx+.035,.549),
                                (sx-.035,.549),(sx-.058,.517)], knee_z+.085,knee_z+.109,.009)
        s.loft(shin, FABRIC, ankle, knee,
               [(0,.057,.050), (.14,.062,.058), (.56,.075,.080), (.81,.072,.072), (1,.054,.055)], 18)
        s.loft(shin, FRAME, add(ankle,(0,.037,.020)), add(knee,(0,-.075,.026)),
               [(0,.059,.050), (.20,.069,.068), (.8,.078,.073), (1,.063,.061)], 12)
        z = (ankle[2]+knee_z)/2
        s.plate(shin, PLATE, [(sx-.051,.155),(sx+.051,.155),(sx+.062,.233),(sx+.058,.393),
                                (sx+.031,.441),(sx-.031,.441),(sx-.058,.393),(sx-.062,.233)], .049+z,.100+z,.012)
        s.box(shin, EDGE, (sx,.297,.102+z), (.029,.177,.013), .005)
        s.box(shin, BOLT, (sx,.362,.112+z), (.014,.044,.008), .004)
        for i in range(3):
            s.box(shin, FRAME, (sx,.19+.012*i,.104+z), (.064,.006,.007), .002)

        fx, _, fz = ankle
        sole = (fx,.020,fz+.047)
        s.box(foot, SEAL, sole, (.157,.040,.293), .009)
        for i in range(6):
            s.box(foot, BODY, (fx,.010,fz-.059+.046*i), (.160,.019,.016), .003)
        s.loft(foot, FABRIC, (fx,.035,fz+.025), (fx,.165,fz+.025),
               [(0,.077,.149), (.22,.071,.133), (.54,.066,.081), (1,.057,.056)], 16)
        s.box(foot, FRAME, (fx,.060,fz+.132), (.145,.062,.129), .018)
        s.box(foot, PLATE, (fx,.085,fz+.119), (.128,.043,.115), .012)
        s.box(foot, EDGE, (fx,.078,fz+.172), (.092,.021,.021), .005)
        s.box(foot, BOLT, (fx,.084,fz-.080), (.107,.075,.033), .010)


def carbine(s):
    weapon = "Weapon"
    x = -.112
    s.box(weapon, BODY, (x,1.362,.154), (.080,.094,.328), .016)
    s.box(weapon, PLATE, (x,1.384,.179), (.084,.055,.263), .012)
    s.box(weapon, FRAME, (x,1.353,.353), (.076,.078,.187), .010)
    s.box(weapon, SEAL, (x,1.358,.404), (.069,.065,.112), .011)
    s.box(weapon, BODY, (x,1.362,-.013), (.056,.051,.192), .007)
    s.box(weapon, FRAME, (x,1.365,-.108), (.080,.098,.042), .010)
    s.box(weapon, SEAL, (x,1.365,-.132), (.088,.104,.022), .007)
    s.box(weapon, SEAL, (x,1.301,.182), (.042,.091,.036), .007, (0,.94,-.342))
    s.box(weapon, BODY, (x,1.291,.262), (.045,.092,.066), .009, (0,.976,-.218))
    s.box(weapon, EDGE, (x,1.250,.273), (.046,.014,.058), .004)
    s.box(weapon, SEAL, (x,1.303,.340), (.047,.034,.108), .010)
    for sign in (-1,1):
        for i in range(5):
            s.box(weapon, SEAL, (x+sign*.043,1.385,.229+.032*i), (.009,.017,.021), .002)
        s.box(weapon, LIGHT, (x+sign*.043,1.367,.139), (.007,.010,.079), .003)
    s.box(weapon, BODY, (x,1.417,.181), (.031,.015,.284), .003)
    for i in range(8):
        s.box(weapon, BOLT, (x,1.425,.051+.033*i), (.036,.007,.013), .002)
    s.box(weapon, SEAL, (x,1.445,.121), (.048,.044,.071), .009)
    s.tube(weapon, FRAME, (x,1.447,.146),(x,1.447,.177), .021, 12)
    s.tube(weapon, "Visor glass", (x,1.447,.176),(x,1.447,.179), .013, 12)
    s.tube(weapon, BODY, (x,1.371,.430),(x,1.371,.528), .021, 20)
    s.tube(weapon, FRAME, (x,1.371,.498),(x,1.371,.543), .029, 16)
    s.tube(weapon, SEAL, (x,1.371,.539),(x,1.371,.545), .020, 16)
    s.tube(weapon, LIGHT, (x,1.371,.543),(x,1.371,.546), .008, 12)
