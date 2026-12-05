"""Generate the Primer 20K carrier enclosure. All dimensions are millimetres.

Origin is the front-left corner of the PCB in plan; +Y points away from USB.
Z=0 is the outside of the back cover. The parts are modeled assembled, then
translated onto Z=0 individually for export. Requires CadQuery 2.8.
"""
from pathlib import Path

import cadquery as cq

HERE = Path(__file__).resolve().parent
X0, X1 = -7, 111
Y0, Y1 = -12, 95
WALL = 2.5
FLOOR = 2.5
PCB_Z = 7
SEAM = 19.5
FACE = 27
PANEL_X, PANEL_Y = -2.75, 16
PANEL_W, PANEL_H = 105.5, 67.2
SEAT = 22
POCKET_GAP = 0.75
BOARD_HOLES = [(x, y) for x in (3.5, 102.5) for y in (3.5, 70.5)]
CASE_HOLES = [(x, y) for x in (0, 105) for y in (-5.8, 88.8)]
# SW1 (Reset) is accessible with the bezel removed. The 7.2 mm feet
# still cover SW2-SW4 after shifting their axes 0.75 mm toward USB.
KEYS = [(x + 0.75, 5) for x in (66, 74, 82)]
KEY_REST = PCB_Z + 3.5  # Top of the KMR2 actuator in the PCBA STEP.


def box(x0, y0, z0, x1, y1, z1, radius=0):
    obj = cq.Workplane("XY").box(x1-x0, y1-y0, z1-z0, centered=False)
    if radius:
        obj = obj.edges("|Z").fillet(radius)
    return obj.translate((x0, y0, z0))


def post(x, y, z0, z1, diameter):
    return cq.Workplane("XY", origin=(x, y, z0)).circle(diameter/2).extrude(z1-z0)


def nut_pocket(x, y, roof, width):
    # Circumscribed polygon uses the supplied diameter across flats.
    return (cq.Workplane("XY", origin=(x, y, -1))
            .polygon(6, width, circumscribed=True).extrude(roof+1))


def perimeter(z0, z1):
    return box(X0, Y0, z0, X1, Y1, z1, 6).cut(
        box(X0+WALL, Y0+WALL, z0-1, X1-WALL, Y1-WALL, z1+1, 6-WALL))


def tray():
    body = box(X0, Y0, 0, X1, Y1, FLOOR, 6).union(perimeter(FLOOR, SEAM))
    for x, y in BOARD_HOLES:
        body = body.union(post(x, y, FLOOR, PCB_Z, 7))
        body = body.cut(post(x, y, -1, PCB_Z+1, 2.6)).cut(nut_pocket(x, y, 2.65, 4.5))
    for x, y in CASE_HOLES:
        body = body.union(post(x, y, FLOOR, SEAM, 9.8))
        body = body.cut(post(x, y, -1, SEAM+1, 3.6)).cut(nut_pocket(x, y, 4.8, 6.0))
    # A cable overmold can pass through the front wall up to the receptacle.
    return body.cut(box(81.5, Y0-1, 4.6, 100.5, 0, 16.6))


def bezel():
    lid = perimeter(SEAM, FACE).union(box(X0, Y0, FACE-WALL, X1, Y1, FACE, 6))
    for x, y in CASE_HOLES:
        lid = lid.union(post(x, y, SEAM, FACE, 9.8)).cut(post(x, y, SEAM-1, FACE+1, 3.6))

    # A recessed shelf supports the LCD's metal back on adhesive strips.
    left, bottom = PANEL_X-POCKET_GAP, PANEL_Y-POCKET_GAP
    right, top = PANEL_X+PANEL_W+POCKET_GAP, PANEL_Y+PANEL_H+POCKET_GAP
    lid = lid.union(box(left-WALL, bottom-WALL, SEAM, right+WALL, top+WALL, FACE))
    lid = lid.cut(box(left, bottom, SEAT, right, top, FACE+1))
    # Through-window leaves a 5 mm seat inside the nominal glass outline.
    lid = lid.cut(box(PANEL_X+5, PANEL_Y+5, SEAM-1,
                      PANEL_X+PANEL_W-5, PANEL_Y+PANEL_H-5, FACE+1, 2))
    # The flex is wider at the panel than at J2. Feed the complete tail
    # down this opening, then bring the contact end back into J2 from -Y.
    lid = lid.cut(box(12, bottom-3, SEAM-1, 67, PANEL_Y+7, FACE-WALL))
    # Clearance for the protective film pull tab on the panel drawing.
    lid = lid.cut(box(right-1, top-10, SEAT, X1-2, top, FACE+1))

    guide = box(61.6, -0.2, 13.6, 88, 9.8, FACE, 2)
    # Leave the upper and lower bearings intact around the Random stem.
    # The broad shoulder of the flex passes the open side between them.
    guide = guide.cut(box(60, -1, 15, 64.6, 11, FACE-WALL))
    lid = lid.union(guide)
    for x, y in KEYS:
        lid = lid.cut(post(x, y, 13, FACE+1, 5.8))
    return lid


def button():
    # Mushroom foot retains the button in the lid and bears on the switch.
    foot = post(0, 0, 0, 2.1, 7.2)
    stem = post(0, 0, 2.1, FACE+1.4-KEY_REST, 4.6)
    return foot.union(stem).edges(">Z").fillet(0.5)


def export():
    for name, solid in (("tray", tray()), ("bezel", bezel()), ("button", button())):
        shape = solid.val()
        shape = shape.translate((0, 0, -shape.BoundingBox().zmin))
        assert shape.isValid() and len(shape.Solids()) == 1, name
        cq.exporters.export(shape, str(HERE/f"{name}.stl"),
                            tolerance=0.035, angularTolerance=0.12)


if __name__ == "__main__":
    export()
