"""Check a candidate fold for the Adafruit #1591 flex, dimensions in mm.

The drawing specifies the length and tip dimensions. The broad shoulder
is bounded from the drawing rather than modeled as a production flex.
Pass a KiCad assembly STEP exported with --user-origin 50x114mm for the
optional component clearance check. Requires CadQuery 2.8.
"""
import math
import sys

import cadquery as cq

import case

LENGTH = 45.9
SHOULDER_END = 22.5
TIP_Y, TIP_Z = 8.5, 9.7  # Assumed seated contact center line at J2
START_Z = case.SEAT + 0.4
ANGLE = math.radians(18)
ENTRY_RADIUS = 14.0
HALF_THICKNESS = 0.15  # Bound even the 0.3 mm thick contact stiffener.


def centerline(length=LENGTH):
    """Two tangent arcs and two straights meeting J2 from the USB edge."""
    first_arc = ENTRY_RADIUS * ANGLE
    y = case.PANEL_Y - ENTRY_RADIUS * math.sin(ANGLE)
    z = START_Z - ENTRY_RADIUS * (1-math.cos(ANGLE))

    def dimensions(straight):
        bend_y = y - straight * math.cos(ANGLE)
        bend_z = z - straight * math.sin(ANGLE)
        radius = (bend_z-TIP_Z) / (1+math.cos(ANGLE))
        last = TIP_Y - (bend_y + radius*math.sin(ANGLE))
        total = first_arc + straight + radius*(math.pi-ANGLE) + last
        return total, radius, last

    low, high = 0.0, length
    for _ in range(50):
        mid = (low+high)/2
        if dimensions(mid)[0] < length:
            low = mid
        else:
            high = mid
    straight = (low+high)/2
    total, radius, last = dimensions(straight)
    bend_start = first_arc + straight
    bend_end = length - last
    assert abs(total-length) < 1e-6 and bend_start > SHOULDER_END and last > 5

    def point(s):
        if s < first_arc:
            a = s / ENTRY_RADIUS
            return (case.PANEL_Y-ENTRY_RADIUS*math.sin(a),
                    START_Z-ENTRY_RADIUS*(1-math.cos(a)), a)
        if s < bend_start:
            return (y-(s-first_arc)*math.cos(ANGLE),
                    z-(s-first_arc)*math.sin(ANGLE), ANGLE)
        if s < bend_end:
            a = ANGLE + (s-bend_start)/radius
            return (y-straight*math.cos(ANGLE)-radius*(math.sin(a)-math.sin(ANGLE)),
                    z-straight*math.sin(ANGLE)+radius*(math.cos(a)-math.cos(ANGLE)), a)
        return TIP_Y-(length-s), TIP_Z, math.pi

    return point, bend_start, radius


def envelope(point, start, stop, xmin, xmax):
    steps = math.ceil((stop-start)/0.2)
    points = [point(start+(stop-start)*i/steps) for i in range(steps+1)]
    def edge(sign):
        return [(y-sign*HALF_THICKNESS*math.sin(a), z+sign*HALF_THICKNESS*math.cos(a))
                for y, z, a in points]
    wire = edge(1) + edge(-1)[::-1]
    return (cq.Workplane("YZ", origin=(xmin, 0, 0)).polyline(wire).close()
            .extrude(xmax-xmin).val())


def routing(length=LENGTH):
    point, _, _ = centerline(length)
    # Bound the branched end as one full-width rectangular sheet. Keep the
    # J2 insertion segment separate because the latch grips the flex there.
    mouth = length - (TIP_Y-4.4)
    shoulder = envelope(point, 0, SHOULDER_END, 15.5, 63.2)
    narrow = envelope(point, SHOULDER_END, mouth, 15.75, 36.25)
    tip = envelope(point, mouth, length, 15.75, 36.25)
    return shoulder, narrow, tip


def check(step=None):
    _, bend_start, radius = centerline()
    print(f"Return bend starts at {bend_start:.2f} mm, radius {radius:.2f} mm")
    routes = [routing(length) for length in (LENGTH-0.5, LENGTH, LENGTH+0.5)]
    for name, solid in [('tray', case.tray().val()), ('bezel', case.bezel().val())] + [
            (f'button at {x}', case.button().val().translate((x, y, case.KEY_REST)))
            for x, y in case.KEYS]:
        gap = min(solid.distance(p) for parts in routes for p in parts)
        print(f"Ribbon envelope to {name}: {gap:.2f} mm", flush=True)
        assert gap > 0.01
    if step:
        board = cq.importers.importStep(step).val().translate((0, 0, case.PCB_Z))
        for p in (p for parts in routes for p in parts[:2]):
            assert board.intersect(p).Volume() < 1e-5, 'Flex before J2 hits PCBA'
        print('Flex clears PCBA up to connector mouth')


if __name__ == '__main__':
    check(sys.argv[1] if len(sys.argv)>1 else None)
