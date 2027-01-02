"""Where everything is, in pixels of the 1280 x 800 panel. ui.blood uses the same numbers."""

W, H = 1280, 800
AMP = (16, 42, 1264, 490)
PANEL = (36, 60, 1244, 200)
GRILLE = (36, 212, 1244, 472)
VOICE = (130, 122)
AK = [(268 + k * 98, 122) for k in range(8)]
LAMP = (1072, 122)
STBY = (1172, 122)
PEDY = (506, 786)
# name: x, width, colour (linear-ish sRGB), knobs, feet, led
PED = {
    "guitar": dict(
        x=16, w=140, knobs=[(52, 622), (120, 622), (52, 704)], feet=[], led=None
    ),
    "sustain": dict(
        x=166,
        w=190,
        col="#B3211A",
        knobs=[(206, 628), (262, 628)],
        feet=[(261, 744)],
        led=(334, 520),
    ),
    "wah": dict(
        x=366, w=104, col="#17171A", knobs=[], feet=[(418, 752)], led=(452, 520)
    ),
    "drive": dict(
        x=480,
        w=226,
        col="#D08A12",
        knobs=[(530, 596), (593, 596), (656, 596), (530, 660), (593, 660), (656, 660)],
        feet=[(538, 748), (648, 748)],
        led=(684, 520),
    ),
    "delay": dict(
        x=728,
        w=160,
        col="#4A4F58",
        knobs=[(758, 584), (808, 584), (858, 584)],
        feet=[(766, 744), (850, 744)],
        led=(866, 520),
    ),
    "tremolo": dict(
        x=898,
        w=100,
        col="#2F6B50",
        knobs=[(924, 584), (972, 584)],
        feet=[(948, 744)],
        led=(980, 520),
    ),
    "chorus": dict(
        x=1008,
        w=100,
        col="#3F86B8",
        knobs=[(1034, 584), (1082, 584)],
        feet=[(1058, 744)],
        led=(1090, 520),
    ),
    "reverb": dict(
        x=1118,
        w=146,
        col="#CFC6AE",
        knobs=[(1146, 584), (1191, 584), (1236, 584)],
        feet=[(1191, 744)],
        led=(1246, 520),
    ),
}
