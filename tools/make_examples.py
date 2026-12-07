# SPDX-License-Identifier: Apache-2.0
"""Generate the example projects in examples/ (deterministic ids, run lvdharness-cli resave afterwards; for 04 also
resave --lengths-from-3d, its segments take their lengths from the 3D path).

    python tools/make_examples.py [examples-dir]

01-db9-straight     DE-9 to DE-9, nine single wires, one straight segment.
02-shielded-sensors DA-15 to two DE-9 sensors: shielded twisted pairs (M27500) with drains, a power splice, a braid.
03-d38999-multihead D38999 main connector to four heads on a curved trunk, shielded pair and quad cables, a ground
                    splice, coverings and ties, and a 3D route with control points.
04-flat-cable-and-sensors  A 40-way flat cable through three IDC sockets (daisy chain, a fold in 3D), an angled M12
                    sensor to a DE-9 with a 90 degree backshell on a generic multi-core cable, and wires with ferrules and
                    a ring terminal.
"""
import json
import math
import sys
import uuid
from pathlib import Path

NS = uuid.UUID("6f1d3c52-8a0e-4b7a-9c61-2d4e5f708192")
CAVITIES = {"DE-9": 9, "DA-15": 15, "WB35": 13, "WC35": 22, "WD35": 37, "GEN-IDC-2X20": 40, "M12-A4": 4}
MIL_COLOR =["BK", "BN", "RD", "OG", "YE", "GN", "BU", "VT", "GY", "WH"]


def uid(*parts):
    return str(uuid.uuid5(NS, "/".join(str(p) for p in parts)))


class Harness:
    def __init__(self, key, part_number, title):
        self.key = key
        self.doc = {
            "format": "lvdharness.harness", "version": 3, "id": uid(key, "harness"),
            "part_number": part_number, "revision": "A", "title": title, "author": "LVD", "status": "draft",
            "history": [{"revision": "A", "date": "2026-12-04", "author": "LVD", "description": "Example"}],
            "connectors": [], "splices": [], "terminals": [], "cables": [], "wires": [],
            "nodes": [], "segments": [], "coverings": [], "items": [],
        }
        self.conn = {}
        self.node = {}
        self.pos = {}
        self.seg = []

    def connector(self, refdes, library, mpn, mate=None):
        c = {"id": uid(self.key, "conn", refdes), "refdes": refdes, "part": {"library": library, "mpn": mpn}}
        if mate:
            c["mate"] = {"unit": mate[0], "connector": mate[1]}
        self.doc["connectors"].append(c)
        self.conn[refdes] = c["id"]
        return c

    def splice(self, name):
        s = {"id": uid(self.key, "splice", name), "name": name, "kind": "inline"}
        self.doc["splices"].append(s)
        self.conn[name] = s["id"]

    def terminal(self, name, kind, library, mpn):
        t = {"id": uid(self.key, "terminal", name), "name": name, "kind": kind, "part": {"library": library, "mpn": mpn}}
        self.doc["terminals"].append(t)
        self.conn[name] = t["id"]

    def end(self, ref, cavity=None):
        if cavity == "terminal":
            return {"terminal": self.conn[ref]}
        if cavity is None:
            return {"splice": self.conn[ref]}
        return {"connector": self.conn[ref], "cavity": str(cavity)}

    def wire(self, name, a, b, awg=22, color=0, signal=None, cable=None, a_node=None, b_node=None):
        w = {"id": uid(self.key, "wire", name), "name": name, "from": a, "to": b}
        if cable is None:
            w["part"] = {"library": "m22759_32", "mpn": f"M22759/32-{awg}-{color}"}
        w["color"] = MIL_COLOR[color]
        if signal:
            w["signal"] = signal
        w["length"] = 0
        w["length_mode"] = "auto"
        if cable:
            w["cable"] = cable
        w["_ends"] = (a_node, b_node)
        self.doc["wires"].append(w)
        return w

    def cable(self, name, mpn, kind, cores, drain=None, impedance=None, notes=None):
        c = {"id": uid(self.key, "cable", name), "name": name, "kind": kind,
             "part": {"library": "m27500", "mpn": mpn}, "cores": [w["id"] for w in cores]}
        for w in cores:
            w["cable"] = c["id"]
            w.pop("part", None)
        if drain:
            c["shield"] = {"a": {"termination": "pigtail", "to": drain}, "b": {"termination": "floating"}}
        if impedance:
            c["impedance"] = impedance
        if notes:
            c["notes"] = notes
        self.doc["cables"].append(c)
        return c

    def node_(self, name, kind, x, y, z=None, ref=None, at3d=None):
        n = {"id": uid(self.key, "node", name), "name": name, "kind": kind}
        if ref:
            n["ref"] = self.conn[ref]
        n["position"] = {"x": round(x, 1), "y": round(y, 1)}
        if at3d is not None:  # a 3D place other than the layout one (x, y, z in 3D coordinates)
            n["position_3d"] = {"x": round(at3d[0], 1), "y": round(at3d[1], 1), "z": round(at3d[2], 1)}
        elif z is not None:
            n["position_3d"] = {"x": round(x, 1), "y": round(-y, 1), "z": round(z, 1)}
        self.doc["nodes"].append(n)
        self.node[name] = n["id"]
        self.pos[name] = (x, -at3d[1], at3d[2]) if at3d is not None else (x, y, z)

    def segment(self, name, a, b, path3d=None, extra=0.0):
        (ax, ay, az), (bx, by, bz) = self.pos[a], self.pos[b]
        length = math.hypot(bx - ax, by - ay)
        if az is not None and bz is not None:
            pts = [(ax, -ay, az)] + [(p[0], p[1], p[2]) for p in (path3d or [])] + [(bx, -by, bz)]
            length = max(length, sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1)))
        s = {"id": uid(self.key, "segment", name), "name": name, "a": self.node[a], "b": self.node[b],
             "length": round(length + extra)}
        if path3d:
            s["path_3d"] = [{"x": p[0], "y": p[1], "z": p[2]} for p in path3d]
        self.doc["segments"].append(s)
        self.seg.append((name, a, b, s["length"], s["id"]))
        return s

    def covering(self, name, segment, start, end, mpn=None, notes=None):
        s = next(x for x in self.doc["segments"] if x["name"] == segment)
        c = {"id": uid(self.key, "covering", name), "segment": s["id"]}
        if mpn:
            c["part"] = {"mpn": mpn}
        c["start"] = start
        c["end"] = min(end, s["length"]) if end > 0 else s["length"] + end
        if notes:
            c["notes"] = notes
        self.doc["coverings"].append(c)

    def tie(self, name, segment, position, mpn="MS3367-4-9"):
        s = next(x for x in self.doc["segments"] if x["name"] == segment)
        self.doc.setdefault("ties", []).append(
            {"id": uid(self.key, "tie", name), "segment": s["id"], "position": position, "part": {"mpn": mpn}})

    def route_length(self, a, b):
        dist = {a: 0.0}
        todo = [a]
        while todo:
            todo.sort(key=lambda n: dist[n])
            n = todo.pop(0)
            for _, x, y, length, _ in self.seg:
                for p, q in ((x, y), (y, x)):
                    if p == n and dist[n] + length < dist.get(q, 1e18):
                        dist[q] = dist[n] + length
                        todo.append(q)
        return dist[b]

    def finish(self, allowance=50):
        # Unused cavities: sealing plugs on the environmental D38999, left empty on the D-Subs (CHK-04).
        used = {}
        for w in self.doc["wires"]:
            for e in (w["from"], w["to"]):
                if "connector" in e:
                    used.setdefault(e["connector"], set()).add(e["cavity"])
        for c in self.doc["cables"]:
            e = c.get("shield", {}).get("a", {}).get("to", {})
            if "connector" in e:
                used.setdefault(e["connector"], set()).add(e["cavity"])
        for c in self.doc["connectors"]:
            mpn = c["part"]["mpn"]
            count = CAVITIES[next(k for k in CAVITIES if k in mpn)]
            treatment = "plug" if c["part"]["library"] == "d38999" else "empty"
            free = [str(i) for i in range(1, count + 1) if str(i) not in used.get(c["id"], set())]
            if free:
                c["cavities"] = [{"cavity": x, "treatment": treatment} for x in free]
        for w in self.doc["wires"]:
            a, b = w.pop("_ends")
            w["length"] = round(self.route_length(a, b) + allowance)
        if not self.doc["coverings"]:
            del self.doc["coverings"]
        if not self.doc["terminals"]:
            del self.doc["terminals"]
        return self.doc


def project(name, description, units, harness_file):
    return {
        "format": "lvdharness.project", "version": 1, "id": uid(name, "project"), "name": name,
        "description": description, "settings": {"length_unit": "mm", "gauge_display": "awg"},
        "libraries": [], "units": units, "harnesses": [harness_file],
    }


def unit(key, refdes, name, connectors):
    return {"id": uid(key, "unit", refdes), "refdes": refdes, "name": name,
            "connectors": [{"id": uid(key, "unit", refdes, c[0]), "refdes": c[0],
                            "part": {"library": c[1], "mpn": c[2]}} for c in connectors]}


def mate(key, unit_refdes, connector_refdes):
    return (uid(key, "unit", unit_refdes), uid(key, "unit", unit_refdes, connector_refdes))


def example1():
    k = "ex01"
    h = Harness(k, "EX-W1-001", "DB9 to DB9 straight cable")
    h.connector("P1", "dsub", "DE-9S", mate(k, "A1", "J1"))
    h.connector("P2", "dsub", "DE-9P", mate(k, "A2", "J1"))
    h.node_("N1", "connector", 0, 0, 100, "P1")
    h.node_("N2", "connector", 1000, 0, 100, "P2")
    h.segment("B1", "N1", "N2", [(500, 0, 40)])  # the cable sags between the two units
    names = ["DCD", "RXD", "TXD", "DTR", "GND", "DSR", "RTS", "CTS", "RI"]
    for i in range(9):
        h.wire(f"W{i + 1}", h.end("P1", i + 1), h.end("P2", i + 1), 22, (i + 1) % 10, names[i], None, "N1", "N2")
    h.covering("HS1", "B1", 0, 40, "M23053/5-105-0", "heat-shrink sleeve")
    h.covering("HS2", "B1", 960, 1000, "M23053/5-105-0", "heat-shrink sleeve")
    h.covering("BR1", "B1", 60, 940, "GEN-PET-EXP-06", "braided sleeve")
    units = [unit(k, "A1", "Terminal", [("J1", "dsub", "DE-9P")]),
             unit(k, "A2", "Modem", [("J1", "dsub", "DE-9S")])]
    return "01-db9-straight", "db9-straight", h.finish(), project(
        "DB9 straight cable", "Simplest example: DE-9 to DE-9, pin to pin", units, "harnesses/W1.lvdhw")


def example2():
    k = "ex02"
    h = Harness(k, "EX-W2-001", "Controller to two sensors, shielded pairs")
    h.connector("P1", "dsub", "DA-15S", mate(k, "A1", "J1"))
    h.connector("P2", "dsub", "DE-9S", mate(k, "A2", "J1"))
    h.connector("P3", "dsub", "DE-9S", mate(k, "A3", "J1"))
    h.splice("SP1")
    h.node_("N1", "connector", 0, 0, 80, "P1")
    h.node_("N2", "branch", 350, 0, 80)
    h.node_("N3", "splice", 470, 0, 80, "SP1")
    h.node_("N4", "connector", 800, -200, 80, "P2")
    h.node_("N5", "branch", 620, 120, 80)
    h.node_("N6", "connector", 820, 260, 80, "P3")
    h.segment("B1", "N1", "N2")
    h.segment("B2", "N2", "N3")
    h.segment("B3", "N3", "N4")
    h.segment("B4", "N3", "N5")
    h.segment("B5", "N5", "N6")
    # Power: 28 V through a splice to both sensors, separate returns.
    h.wire("W1", h.end("P1", 1), h.end("SP1"), 20, 2, "28V", None, "N1", "N3")
    h.wire("W2", h.end("SP1"), h.end("P2", 1), 22, 2, "28V_A", None, "N3", "N4")
    h.wire("W3", h.end("SP1"), h.end("P3", 1), 22, 2, "28V_B", None, "N3", "N6")
    h.wire("W4", h.end("P1", 9), h.end("P2", 5), 22, 0, "RTN_A", None, "N1", "N4")
    h.wire("W5", h.end("P1", 10), h.end("P3", 5), 22, 0, "RTN_B", None, "N1", "N6")
    # Signals: one shielded pair per sensor, drain to the controller.
    a1 = h.wire("C1.1", h.end("P1", 2), h.end("P2", 2), color=9, signal="SENS_A+", cable=True, a_node="N1", b_node="N4")
    a2 = h.wire("C1.2", h.end("P1", 3), h.end("P2", 3), color=6, signal="SENS_A-", cable=True, a_node="N1", b_node="N4")
    h.cable("C1", "M27500-22SB2T23", "twisted_pair", [a1, a2], h.end("P1", 4), 100, "sensor A")
    b1 = h.wire("C2.1", h.end("P1", 5), h.end("P3", 2), color=9, signal="SENS_B+", cable=True, a_node="N1", b_node="N6")
    b2 = h.wire("C2.2", h.end("P1", 6), h.end("P3", 3), color=6, signal="SENS_B-", cable=True, a_node="N1", b_node="N6")
    h.cable("C2", "M27500-22SB2T23", "twisted_pair", [b1, b2], h.end("P1", 7), 100, "sensor B")
    h.covering("BR1", "B1", 30, -20, "GEN-PET-EXP-10", "braided sleeve")
    h.covering("HS1", "B3", 300, -10, "M23053/5-106-0", "heat-shrink sleeve")
    h.covering("HS2", "B5", 180, -10, "M23053/5-106-0", "heat-shrink sleeve")
    h.tie("T1", "B2", 60)
    h.tie("T2", "B4", 40)
    units = [unit(k, "A1", "Controller", [("J1", "dsub", "DA-15P")]),
             unit(k, "A2", "Sensor A", [("J1", "dsub", "DE-9P")]),
             unit(k, "A3", "Sensor B", [("J1", "dsub", "DE-9P")])]
    return "02-shielded-sensors", "shielded-sensors", h.finish(), project(
        "Shielded sensors", "D-Sub controller to two sensors with shielded twisted pairs and a power splice", units,
        "harnesses/W2.lvdhw")


def example3():
    k = "ex03"
    h = Harness(k, "EX-W3-001", "Multi-head D38999 harness")
    h.connector("P1", "d38999", "D38999/26WD35SN", mate(k, "A1", "J1"))
    h.connector("P2", "d38999", "D38999/26WB35SN", mate(k, "A2", "J1"))
    h.connector("P3", "d38999", "D38999/26WB35SN", mate(k, "A3", "J1"))
    h.connector("P4", "dsub", "DE-9S", mate(k, "A4", "J1"))
    h.connector("P5", "d38999", "D38999/26WC35SN", mate(k, "A5", "J1"))
    h.splice("SP1")
    # Curved trunk: a quarter arc of radius 700 around (0, 700), from P1 at the top-left.
    z = 150.0
    h.node_("N1", "connector", -120, 0, z, "P1")
    arc = []
    for i in range(7):
        a = math.radians(-90 + 15 * i)
        arc.append((700 * math.cos(a), 700 + 700 * math.sin(a)))
    names = ["T0", "T1", "T2", "N_SP1", "T4", "T5", "T6"]
    for i, (x, y) in enumerate(arc):
        if names[i] == "N_SP1":
            h.node_(names[i], "splice", x, y, z, "SP1")
        else:
            h.node_(names[i], "branch", x, y, z)
    # Heads: P4 (debug) off T1, P2 off T4, P3 and P5 at the end of the arc.
    h.node_("N4", "connector", arc[1][0] + 60, arc[1][1] - 260, z + 60, "P4")
    h.node_("N2", "connector", arc[4][0] + 330, arc[4][1] - 120, z - 60, "P2")
    h.node_("N3", "connector", arc[6][0] + 200, arc[6][1] + 260, 40, "P3")
    h.node_("N5", "connector", arc[6][0] - 220, arc[6][1] + 300, 40, "P5")
    h.segment("B1", "N1", "T0")
    for i in range(6):
        h.segment(f"B{i + 2}", names[i], names[i + 1])
    h.segment("B8", "T1", "N4", [(arc[1][0] + 30, -arc[1][1] + 120, z + 40)])
    h.segment("B9", "T4", "N2", [(arc[4][0] + 160, -arc[4][1] + 40, z - 20)])
    h.segment("B10", "T6", "N3", [(arc[6][0] + 40, -arc[6][1] - 120, 120), (arc[6][0] + 150, -arc[6][1] - 200, 60)])
    h.segment("B11", "T6", "N5", [(arc[6][0] - 40, -arc[6][1] - 120, 120), (arc[6][0] - 170, -arc[6][1] - 220, 60)])

    n = 0

    def single(a, ca, b, cb, nb, signal, awg=22, color=None):
        nonlocal n
        n += 1
        return h.wire(f"W{n}", h.end(a, ca), h.end(b, cb), awg, (n % 10) if color is None else color, signal,
                      None, "N1" if a == "P1" else a, nb)

    # Head A (P2) and head B (P3): eight discrete signals and one shielded pair each.
    for i in range(8):
        single("P1", 1 + i, "P2", 1 + i, "N2", f"A_IO{i + 1}")
    p = [h.wire(f"C1.{j + 1}", h.end("P1", 9 + j), h.end("P2", 9 + j), color=(9, 6)[j], signal=f"A_BUS{'+-'[j]}",
                cable=True, a_node="N1", b_node="N2") for j in range(2)]
    h.cable("C1", "M27500-22SB2T23", "twisted_pair", p, h.end("P1", 11), 120, "head A bus")
    for i in range(8):
        single("P1", 12 + i, "P3", 1 + i, "N3", f"B_IO{i + 1}")
    p = [h.wire(f"C2.{j + 1}", h.end("P1", 20 + j), h.end("P3", 9 + j), color=(9, 6)[j], signal=f"B_BUS{'+-'[j]}",
                cable=True, a_node="N1", b_node="N3") for j in range(2)]
    h.cable("C2", "M27500-22SB2T23", "twisted_pair", p, h.end("P1", 22), 120, "head B bus")
    # Head C (P5): a shielded quad (Ethernet 100BASE-TX) and four discrete signals.
    q = [h.wire(f"C3.{j + 1}", h.end("P1", 23 + j), h.end("P5", 1 + j), color=(9, 6, 3, 5)[j],
                signal=["TX+", "TX-", "RX+", "RX-"][j], cable=True, a_node="N1", b_node="N5") for j in range(4)]
    h.cable("C3", "M27500-22SB4T23", "twisted_quad", q, h.end("P1", 27), 100, "Ethernet")
    for i in range(4):
        single("P1", 28 + i, "P5", 5 + i, "N5", f"C_IO{i + 1}")
    # Debug port (P4): RS-232 on a DE-9.
    for i, (cp, sig) in enumerate([(2, "RXD"), (3, "TXD"), (7, "RTS"), (8, "CTS")]):
        single("P1", 32 + i, "P4", cp, "N4", f"DBG_{sig}", 24)
    # Ground: one wire from P1 to the splice on the trunk, then to every head.
    h.wire("W30", h.end("P1", 37), h.end("SP1"), 22, 0, "GND", None, "N1", "N_SP1")
    for j, (ref, cav, nb) in enumerate([("P2", 13, "N2"), ("P3", 13, "N3"), ("P4", 5, "N4"), ("P5", 22, "N5")]):
        h.wire(f"W{31 + j}", h.end("SP1"), h.end(ref, cav), 22, 0, f"GND_{ref}", None, "N_SP1", nb)
    # Coverings: braid on the trunk, heat-shrink at the heads, convoluted tube on the long branch, ties.
    for seg in ["B2", "B3", "B4", "B5", "B6", "B7"]:
        h.covering(f"BR_{seg}", seg, 0, -0.0, "GEN-PET-EXP-13", "braided sleeve")
    h.covering("HS_P1", "B1", 0, 60, "M23053/5-108-0", "heat-shrink sleeve")
    h.covering("CT1", "B10", 20, -30, "GEN-PET-EXP-06", "braided sleeve")
    h.covering("CT2", "B11", 20, -30, "GEN-PET-EXP-06", "braided sleeve")
    h.covering("HS_P2", "B9", 250, -5, "M23053/5-107-0", "heat-shrink sleeve")
    h.covering("HS_P4", "B8", 200, -5, "M23053/5-105-0", "heat-shrink sleeve")
    for i, seg in enumerate(["B3", "B5", "B7"]):
        h.tie(f"T{i + 1}", seg, 90)
    h.doc["board"] = {"width": 1500, "height": 1800, "peg_spacing": 150}
    units = [unit(k, "A1", "Main computer", [("J1", "d38999", "D38999/20WD35PN")]),
             unit(k, "A2", "Head A", [("J1", "d38999", "D38999/20WB35PN")]),
             unit(k, "A3", "Head B", [("J1", "d38999", "D38999/20WB35PN")]),
             unit(k, "A4", "Debug port", [("J1", "dsub", "DE-9P")]),
             unit(k, "A5", "Camera", [("J1", "d38999", "D38999/20WC35PN")])]
    return "03-d38999-multihead", "d38999-multihead", h.finish(), project(
        "D38999 multi-head", "Curved trunk from a D38999 main connector to four heads, with shielded cables",
        units, "harnesses/W3.lvdhw")


def example4():
    k = "ex04"
    h = Harness(k, "EX-W4-001", "Flat cable bus and M12 sensor")
    # Flat cable bus: J1 (controller) - J2 - J3, 40-way IDC sockets on a 1.27 mm flat cable (daisy chain).
    for ref in ("J1", "J2", "J3"):
        h.connector(ref, "idc_header", "GEN-IDC-2X20-2.54-S")
    z = 120.0
    h.node_("NJ1", "connector", 0, 0, z, "J1")
    h.node_("NJ2", "connector", 300, 0, z, "J2")
    # Laid straight in the layout and on the formboard (cut and pressed flat); folded only when installed (3D).
    h.node_("NJ3", "connector", 800, 0, z, "J3", at3d=(480, -320, z))
    # B1 humps over an obstacle: bends across the flat side. The cable passes straight through J2, goes on and
    # turns in its own plane towards J3: a 90 degree fold.
    h.segment("B1", "NJ1", "NJ2", [(60, 0, z), (125, 0, z + 45), (175, 0, z + 45), (240, 0, z)])
    h.segment("B2", "NJ2", "NJ3", [(480, 0, z)])
    stops = ["J1", "J2", "J3"]
    nodes = ["NJ1", "NJ2", "NJ3"]
    cores = []
    for hop in range(2):
        for c in range(1, 41):
            name = f"FC1.{c}" + ("" if hop == 0 else f"-{hop + 1}")
            w = {"id": uid(k, "wire", name), "name": name, "from": h.end(stops[hop], c), "to": h.end(stops[hop + 1], c),
                 "gauge": 28, "color": "GY/RD" if c == 1 else "GY", "length": 0, "length_mode": "auto",
                 "_ends": (nodes[hop], nodes[hop + 1])}
            h.doc["wires"].append(w)
            cores.append(w)
    fc = {"id": uid(k, "cable", "FC1"), "name": "FC1", "kind": "flat", "part": {"library": "flat_cable", "mpn": "GEN-FC-1.27-40"},
          "cores": [w["id"] for w in cores], "stops": [h.conn[x] for x in stops], "diagram_view": "compact"}
    for w in cores:
        w["cable"] = fc["id"]
    h.doc["cables"].append(fc)

    # M12 sensor: angled A-coded 4-pole socket to a DE-9 plug with a 90 degree metal backshell, 4 x 0.25 mm2 cable.
    h.connector("P4", "m8_m12", "GEN-M12-A4-S-A")
    p5 = h.connector("P5", "dsub", "DE-9P")
    p5["accessories"] = [{"library": "dsub_hood", "mpn": "GEN-DHOOD-E-90T-M-JS"}]
    p5["allowance"] = 24
    # Everything leaves P5 through its backshell to the breakout NB: the sensor cable to P4, the leads to T1..T3.
    h.node_("N4", "connector", 0, 600, 60, "P4")
    h.node_("NB", "branch", 600, 600, 60)
    h.node_("N5", "connector", 820, 600, 60, "P5")
    h.segment("B3", "N4", "NB", [(300, -600, 20)])
    signals = ["24V", "OUT", "0V", "OUT2"]
    colors = ["BN", "WH", "BU", "BK"]  # M12 A-coded sensor convention
    mc = []
    for i in range(4):
        name = f"C2.{i + 1}"
        w = {"id": uid(k, "wire", name), "name": name, "from": h.end("P4", i + 1), "to": h.end("P5", i + 1),
             "color": colors[i], "signal": signals[i], "length": 0, "length_mode": "auto", "_ends": ("N4", "N5")}
        h.doc["wires"].append(w)
        mc.append(w)
    c2 = {"id": uid(k, "cable", "C2"), "name": "C2", "kind": "multicore", "part": {"library": "generic_multicore", "mpn": "GEN-MC-4X0.25"},
          "cores": [w["id"] for w in mc]}
    for w in mc:
        w["cable"] = c2["id"]
    h.doc["cables"].append(c2)
    # Supply and ground leads from P5 to a terminal block: ferrules, and a ring terminal for the chassis ground.
    h.terminal("T1", "ferrule", "ferrule", "GEN-FER-0.5-8")
    h.terminal("T2", "ferrule", "ferrule", "GEN-FER-0.5-8")
    h.terminal("T3", "ring", "ring_terminal", "GEN-RING-RD-M4")
    for name, x, y in (("NT1", 560, 800), ("NT2", 650, 820), ("NT3", 740, 800)):
        h.node_(name, "terminal", x, y, 60, "T" + name[-1])
    h.segment("B4", "NB", "N5")
    for t in ("NT1", "NT2", "NT3"):
        h.segment("B" + str(4 + int(t[-1])), "NB", t)
    h.wire("W1", h.end("P5", 8), h.end("T1", "terminal"), 22, 2, "24V_IN", None, "N5", "NT1")
    h.wire("W2", h.end("P5", 9), h.end("T2", "terminal"), 22, 0, "0V_IN", None, "N5", "NT2")
    h.wire("W3", h.end("P5", 5), h.end("T3", "terminal"), 20, 5, "CHASSIS", None, "N5", "NT3")
    h.covering("HS1", "B3", 0, 30, "M23053/5-107-0", "heat-shrink sleeve")
    # Free segment lengths: they follow the 3D path (out of the connectors and the backshell, over the hump, through
    # the fold). Written by: lvdharness-cli resave <W4.lvdhw> --lengths-from-3d --project <project>.
    for seg in h.doc["segments"]:
        seg["fixed"] = False
    h.doc["board"] = {"width": 1300, "height": 1000, "peg_spacing": 150}
    return "04-flat-cable-and-sensors", "flat-cable-and-sensors", h.finish(), project(
        "Flat cable and sensors", "A flat cable bus through three IDC sockets, an M12 sensor cable and terminated leads", [],
        "harnesses/W4.lvdhw")

def main():
    root = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "examples")
    for make in (example1, example2, example3, example4):
        folder, name, harness, proj = make()
        d = root / folder
        (d / "harnesses").mkdir(parents=True, exist_ok=True)
        (d / f"{name}.lvdhp").write_text(json.dumps(proj, indent=2) + "\n", encoding="utf-8", newline="\n")
        (d / proj["harnesses"][0]).write_text(json.dumps(harness, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(d)


if __name__ == "__main__":
    main()
