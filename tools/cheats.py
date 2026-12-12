"""bhb press arguments for the game's built-in codes (title-screen D-pad rotations).

Codes as published (GameFAQs' Bio-Hazard Battle cheats page):
  Level select:  on the title screen, hold C and turn the D-pad one full circle clockwise
                 from Up; then Start.
  Credits:       on the title screen, hold C throughout: a full clockwise circle from Up, a full
                 counter-clockwise circle from Down, then a full clockwise circle from Down.
  Same ship:     highlight "2 Player" on the main menu, hold Right and press Start; release
                 Start once the ship select shows.
"""

CW_FROM_UP = ["up", "up+right", "right", "down+right", "down", "down+left", "left", "up+left", "up"]
CW_FROM_DOWN = ["down", "down+left", "left", "up+left", "up", "up+right", "right", "down+right", "down"]
CCW_FROM_DOWN = list(reversed(CW_FROM_DOWN))


def rotation(steps, first, hold=4, port=""):
    """Each step held `hold` frames, back to back, from frame `first`. Returns (args, next frame)."""
    args = []
    f = first
    for step in steps:
        for button in step.split("+"):
            args += ["--press" + port, "%s@%d-%d" % (button, f, f + hold - 1)]
        f += hold
    return args, f


def level_select(title=380, hold=4):
    """C held over one clockwise circle from Up, then Start. Returns (args, frame after Start)."""
    turn, end = rotation(CW_FROM_UP, title + 10, hold)
    start = end + 30
    return (["--press", "c@%d-%d" % (title, end + 5)] + turn
            + ["--press", "start@%d-%d" % (start, start + 4)]), start + 5


def credits(title=380, hold=4):
    a, f = rotation(CW_FROM_UP, title + 10, hold)
    b, f = rotation(CCW_FROM_DOWN, f, hold)
    c, f = rotation(CW_FROM_DOWN, f, hold)
    return ["--press", "c@%d-%d" % (title, f + 5)] + a + b + c, f + 5
