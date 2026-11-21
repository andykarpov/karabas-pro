#!/usr/bin/env python3
"""KiCad 9 schematic of the Karabas-Pro bridge (RP2040 + level shifters): the FIRST DRAFT.

DO NOT RUN: since 2026-11-21 karabas-pro-bridge.kicad_sch is edited by hand in KiCad (layout,
labels, texts); this script would overwrite it. Kept as the history of the draft. It refuses
to write unless given --force.

    python3 gen_sch.py --force  # writes karabas-pro-bridge.kicad_sch / .kicad_pro

Symbols come from the KiCad libraries (/usr/share/kicad/symbols), every pin is named in the
tables below (a net or "NC") and gets a short wire with a net label: labels of the same name
are one net. check_nets.py compares the netlist with the pins of the firmware (board.h).
The firmware is tools/karabas-pro-bridge.
"""
import os
import re
import sys
import uuid

LIBDIR = os.environ.get("KICAD_SYMBOL_DIR", "/usr/share/kicad/symbols")
HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = "karabas-pro-bridge"
ROOT_UUID = str(uuid.uuid5(uuid.NAMESPACE_URL, "karabas-pro-bridge/root"))

# ---------------------------------------------------------------- s-expressions

TOKEN = re.compile(r'\s*(?:(\()|(\))|"((?:[^"\\]|\\.)*)"|([^\s()"]+))')


class Q(str):
    """a quoted string"""


def parse(text):
    stack, cur, pos = [], [], 0
    while True:
        m = TOKEN.match(text, pos)
        if not m or m.end() == pos:
            break
        pos = m.end()
        if m.group(1):
            stack.append(cur)
            cur = []
        elif m.group(2):
            done = cur
            cur = stack.pop()
            cur.append(done)
        elif m.group(3) is not None:
            cur.append(Q(m.group(3).replace('\\"', '"').replace("\\\\", "\\")))
        else:
            cur.append(m.group(4))
    return cur


def dump(node):
    if isinstance(node, list):
        return "(" + " ".join(dump(x) for x in node) + ")"
    if isinstance(node, Q):
        return '"' + node.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'
    return str(node)


def find(node, key):
    return [x for x in node if isinstance(x, list) and x and x[0] == key]


# ---------------------------------------------------------------- library symbols

_libs = {}


def lib_symbol(lib, name):
    if lib not in _libs:
        with open(os.path.join(LIBDIR, lib + ".kicad_sym"), encoding="utf-8") as f:
            _libs[lib] = parse(f.read())[0]
    for s in find(_libs[lib], "symbol"):
        if s[1] == name:
            ext = find(s, "extends")
            if not ext:
                return s
            parent = lib_symbol(lib, ext[0][1])
            pname = parent[1]
            # the child's properties replace the parent's of the same name, the rest stay
            # (ki_locked of a multi-unit part: without it KiCad reports a library mismatch)
            own = {str(p[1]): p for p in find(s, "property")}
            node = []
            for x in parent:
                if isinstance(x, list) and x[0] == "property":
                    x = own.pop(str(x[1]), x)
                node.append(x)
            props_at = max(i for i, x in enumerate(node) if isinstance(x, list) and x[0] == "property")
            node = node[:props_at + 1] + list(own.values()) + node[props_at + 1:]
            return rename(node, pname, name)
    raise KeyError(f"{lib}:{name}")


def rename(node, old, new):
    """the symbol `old` as `new`: its own name and the names of its units"""
    out = [node[0], Q(new)]
    for x in node[2:]:
        if isinstance(x, list) and x and x[0] == "symbol" and str(x[1]).startswith(old + "_"):
            x = [x[0], Q(new + str(x[1])[len(old):])] + x[2:]
        out.append(x)
    return out


def pins_of(sym, unit):
    """pin number -> (x, y, angle, name, type) for one unit (and the common unit 0)"""
    res = {}
    base = sym[1]
    for sub in find(sym, "symbol"):
        m = re.match(re.escape(base) + r"_(\d+)_(\d+)$", sub[1])
        if not m:
            continue
        u, style = int(m.group(1)), int(m.group(2))
        if u not in (0, unit) or style not in (0, 1):
            continue
        for p in find(sub, "pin"):
            at = find(p, "at")[0]
            num = find(p, "number")[0][1]
            nm = find(p, "name")[0][1]
            res[str(num)] = (float(at[1]), float(at[2]), int(float(at[3])) if len(at) > 3 else 0, str(nm), p[1])
    return res


# ---------------------------------------------------------------- the schematic

def uid(*parts):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "karabas-pro-bridge/" + "/".join(str(p) for p in parts)))


SPREAD = 1.4


def spread(v):
    """the layout below was drawn tight: spread it out, back on the 2.54 mm grid"""
    return round(round(v * SPREAD / 2.54) * 2.54, 2)


class Sheet:
    def __init__(self):
        self.lib = {}
        self.items = []
        self.pwr = 0
        self.nets = {}  # net -> [(ref, pin)]

    def use(self, lib, name):
        key = f"{lib}:{name}"
        if key not in self.lib:
            s = lib_symbol(lib, name)
            self.lib[key] = [s[0], Q(key)] + s[2:]
        return key, lib_symbol(lib, name)

    def symbol(self, lib, name, ref, value, x, y, conns, unit=1, footprint="", rot=0,
               in_bom=True, hide_value=False, stub=2.54):
        x, y = spread(x), spread(y)
        key, sym = self.use(lib, name)
        pins = pins_of(sym, unit)
        missing = set(pins) - set(conns)
        extra = set(conns) - set(pins)
        if missing or extra:
            raise SystemExit(f"{ref} ({name} unit {unit}): pins not named {sorted(missing)}, unknown {sorted(extra)}")
        u = uid(ref, unit)
        props = [
            ["property", Q("Reference"), Q(ref), ["at", x + 2.54, y - 2.54, 0],
             ["effects", ["font", ["size", 1.27, 1.27]], ["justify", "left"]] + ([["hide", "yes"]] if ref.startswith("#") else [])],
            ["property", Q("Value"), Q(value), ["at", x + 2.54, y + 2.54, 0],
             ["effects", ["font", ["size", 1.27, 1.27]], ["justify", "left"]] + ([["hide", "yes"]] if hide_value else [])],
            ["property", Q("Footprint"), Q(footprint), ["at", x, y, 0], ["effects", ["font", ["size", 1.27, 1.27]], ["hide", "yes"]]],
            ["property", Q("Datasheet"), Q(""), ["at", x, y, 0], ["effects", ["font", ["size", 1.27, 1.27]], ["hide", "yes"]]],
        ]
        node = ["symbol", ["lib_id", Q(key)], ["at", x, y, rot], ["unit", unit],
                ["exclude_from_sim", "no"], ["in_bom", "yes" if in_bom else "no"],
                ["on_board", "yes" if in_bom else "no"], ["dnp", "no"], ["uuid", Q(u)]] + props
        for num in sorted(pins):
            node.append(["pin", Q(num), ["uuid", Q(uid(ref, unit, "pin", num))]])
        node.append(["instances", ["project", Q(PROJECT), ["path", Q("/" + ROOT_UUID), ["reference", Q(ref)], ["unit", unit]]]])
        self.items.append(node)
        for num, (px, py, ang, pname, ptype) in pins.items():
            net = conns[num]
            ex, ey = round(x + px, 2), round(y - py, 2)
            if net == "NC":
                self.items.append(["no_connect", ["at", ex, ey], ["uuid", Q(uid(ref, unit, num, "nc"))]])
                continue
            if net is None:
                continue  # wired by hand
            self.nets.setdefault(net, []).append((ref, num))
            dx, dy = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}[ang]
            lx, ly = round(ex + dx * stub, 2), round(ey + dy * stub, 2)
            self.items.append(["wire", ["pts", ["xy", ex, ey], ["xy", lx, ly]],
                               ["stroke", ["width", 0], ["type", "default"]], ["uuid", Q(uid(ref, unit, num, "w"))]])
            la = {(-1, 0): 180, (1, 0): 0, (0, 1): 270, (0, -1): 90}[(dx, dy)]
            just = {0: "left", 180: "right", 90: "left", 270: "right"}[la]
            self.items.append(["label", Q(net), ["at", lx, ly, la], ["fields_autoplaced", "yes"],
                               ["effects", ["font", ["size", 1.27, 1.27]], ["justify", just, "bottom"]],
                               ["uuid", Q(uid(ref, unit, num, "l"))]])

    def flag(self, net, x, y):
        self.pwr += 1
        self.symbol("power", "PWR_FLAG", f"#FLG{self.pwr:02d}", "PWR_FLAG", x, y, {"1": net},
                    in_bom=False, hide_value=True)

    def text(self, s, x, y, size=1.27):
        x, y = spread(x), spread(y)
        self.items.append(["text", Q(s), ["exclude_from_sim", "no"], ["at", x, y, 0],
                           ["effects", ["font", ["size", size, size]], ["justify", "left", "bottom"]],
                           ["uuid", Q(uid("text", x, y))]])

    def check(self):
        """a wire end or a no-connect of one net must not touch a wire of another: KiCad joins them"""
        segs = []
        for it in self.items:
            if it[0] == "wire":
                (_, x1, y1), (_, x2, y2) = it[1][1], it[1][2]
                segs.append((x1, y1, x2, y2))
        net_at = {}
        for it in self.items:
            if it[0] == "label":
                net_at[(it[2][1], it[2][2])] = str(it[1])
        owner = {}
        for sgm in segs:
            owner[sgm] = net_at.get((sgm[2], sgm[3]))
        bad = []
        for a in segs:
            for b in segs:
                if a is b:
                    continue
                for px, py in ((b[0], b[1]), (b[2], b[3])):
                    x1, y1, x2, y2 = a
                    if min(x1, x2) - .01 <= px <= max(x1, x2) + .01 and min(y1, y2) - .01 <= py <= max(y1, y2) + .01 \
                            and owner[a] != owner[b]:
                        bad.append((owner[a], owner[b], px, py))
        if bad:
            raise SystemExit("nets touch: " + "; ".join(f"{a}/{b} at {x},{y}" for a, b, x, y in bad[:10]))

    def write(self, path, title, date, rev, comments):
        self.check()
        tb = ["title_block", ["title", Q(title)], ["date", Q(date)], ["rev", Q(rev)], ["company", Q("karabas-pro")]]
        for i, c in enumerate(comments, 1):
            tb.append(["comment", i, Q(c)])
        out = ["kicad_sch", ["version", 20250114], ["generator", Q("eeschema")], ["generator_version", Q("9.0")],
               ["uuid", Q(ROOT_UUID)], ["paper", Q("A2")], tb,
               ["lib_symbols"] + list(self.lib.values())] + self.items + \
              [["sheet_instances", ["path", Q("/"), ["page", Q("1")]]], ["embedded_fonts", "no"]]
        with open(path, "w", encoding="utf-8") as f:
            f.write(dump_pretty(out))


def dump_pretty(node):
    # one top-level item per line, lib_symbols one symbol per line: readable diffs
    parts = ["(" + " ".join(dump(x) for x in node[:7])]
    lib = node[7]
    parts.append("(lib_symbols")
    for s in lib[1:]:
        parts.append(dump(s))
    parts.append(")")
    for x in node[8:]:
        parts.append(dump(x))
    return "\n".join(parts) + "\n)\n"


# ---------------------------------------------------------------- parts

FP_R = "Resistor_SMD:R_0603_1608Metric"
FP_C = "Capacitor_SMD:C_0603_1608Metric"
FP_C10U = "Capacitor_SMD:C_0805_2012Metric"
FP_LED = "LED_SMD:LED_0603_1608Metric"
FP_SW = "Button_Switch_SMD:SW_SPST_TL3342"
FP_D = "Diode_SMD:D_SMA"
FP_TSSOP14 = "Package_SO:TSSOP-14_4.4x5mm_P0.65mm"

sh = Sheet()
n = {"R": 0, "C": 0, "D": 0, "Q": 0, "SW": 0}


def nxt(kind):
    n[kind] += 1
    return f"{kind}{n[kind]}"


def R(value, a, b, x, y, fp=FP_R):
    sh.symbol("Device", "R", nxt("R"), value, x, y, {"1": a, "2": b}, footprint=fp)


def C(value, a, b, x, y, fp=FP_C):
    sh.symbol("Device", "C", nxt("C"), value, x, y, {"1": a, "2": b}, footprint=fp)


def LED(net, x, y, colour="green"):
    k = nxt("D")
    sh.symbol("Device", "LED", k, colour, x, y, {"1": "GND", "2": net + "_A"}, footprint=FP_LED)
    R("1k", net, net + "_A", x + 10.16, y)


def BTN(net, x, y, label):
    sh.symbol("Switch", "SW_Push", nxt("SW"), label, x, y, {"1": net, "2": "GND"}, footprint=FP_SW)


# ---- power: USB-C to the computer, the 5 V of the board, 3.3 V
X0, Y0 = 25.4, 50.8
sh.symbol("Connector", "USB_C_Receptacle_USB2.0_16P", "J1", "USB-C (PC)", X0 + 10.16, Y0 + 25.4, {
    "A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND", "A4": "VBUS_PC", "A9": "VBUS_PC",
    "B4": "VBUS_PC", "B9": "VBUS_PC", "A5": "CC1", "B5": "CC2", "A6": "USB_DP_C", "B6": "USB_DP_C",
    "A7": "USB_DM_C", "B7": "USB_DM_C", "A8": "NC", "B8": "NC", "SH": "GND"},
    footprint="Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12")
R("5.1k", "CC1", "GND", X0 + 40.64, Y0 + 7.62)
R("5.1k", "CC2", "GND", X0 + 48.26, Y0 + 7.62)
R("27", "USB_DP_C", "USB_DP", X0 + 40.64, Y0 + 30.48)
R("27", "USB_DM_C", "USB_DM", X0 + 48.26, Y0 + 30.48)

sh.symbol("Device", "D_Schottky", nxt("D"), "SS14", X0 + 76.2, Y0, {"1": "+5V", "2": "VBUS_PC"}, footprint=FP_D)
sh.symbol("Device", "D_Schottky", nxt("D"), "SS14", X0 + 76.2, Y0 + 12.7, {"1": "+5V", "2": "VTGT"}, footprint=FP_D)
C("10u", "+5V", "GND", X0 + 96.52, Y0 + 5.08, FP_C10U)
sh.symbol("Regulator_Linear", "AP2112K-3.3", "U1", "AP2112K-3.3", X0 + 121.92, Y0 + 5.08,
          {"1": "+5V", "2": "GND", "3": "+5V", "4": "NC", "5": "+3V3"}, footprint="Package_TO_SOT_SMD:SOT-23-5")
C("1u", "+5V", "GND", X0 + 106.68, Y0 + 5.08)
C("1u", "+3V3", "GND", X0 + 139.7, Y0 + 5.08)
C("10u", "+3V3", "GND", X0 + 147.32, Y0 + 5.08, FP_C10U)
sh.flag("VBUS_PC", X0 + 66.04, Y0 - 12.7)
sh.flag("VTGT", X0 + 76.2, Y0 + 25.4)
sh.flag("+5V", X0 + 88.9, Y0 - 12.7)
sh.flag("GND", X0 + 96.52, Y0 + 20.32)
LED("+3V3", X0 + 160.02, Y0 + 5.08, "green PWR")

# ---- RP2040, flash, crystal (as on the Karabas Go rev.C)
XR, YR = 203.2, 165.1
gp = {
    0: "TX_3V3", 1: "RX_3V3", 2: "USBH_DP_R", 3: "USBH_DM_R",
    4: "KB_CLK_3V3", 5: "KB_DAT_3V3", 6: "MS_CLK_3V3", 7: "MS_DAT_3V3",
    8: "TCK_R", 9: "TMS_R", 10: "TDI_R", 11: "TDO_R",
    12: "MOSI_3V3", 13: "SCK_3V3", 14: "MISO_3V3", 15: "ISP_RST_N",
    16: "ISP_OE_N", 17: "NC", 18: "MODE", 19: "LED_JTAG", 20: "LED_ISP",
    21: "NC", 22: "NC", 23: "NC", 24: "NC", 25: "LED_USB", 26: "VTGT_S", 27: "VJTAG_S",
    28: "NC", 29: "NC",
}
_, rp = sh.use("MCU_RaspberryPi", "RP2040")
rpins = pins_of(rp, 1)
conns = {}
for num, (_, _, _, name, _) in rpins.items():
    m = re.match(r"GPIO(\d+)", name)
    if m:
        conns[num] = gp[int(m.group(1))]
    elif name in ("IOVDD", "USB_VDD", "ADC_AVDD", "VREG_IN", "VREG_VIN"):
        conns[num] = "+3V3"
    elif name in ("DVDD", "VREG_VOUT"):
        conns[num] = "DVDD"
    elif name in ("GND", "TESTEN"):
        conns[num] = "GND"
    elif name == "XIN":
        conns[num] = "XIN"
    elif name == "XOUT":
        conns[num] = "XOUT"
    elif name == "RUN":
        conns[num] = "RUN"
    elif name in ("SWCLK", "SWD", "SWDIO"):
        conns[num] = "SWCLK" if name == "SWCLK" else "SWDIO"
    elif name in ("USB_DP", "USB_DM"):
        conns[num] = name
    elif name.startswith("QSPI_") or name == "~{QSPI_SS}":
        conns[num] = name.replace("~{", "").replace("}", "")
    else:
        raise SystemExit(f"RP2040 pin {num} {name}: not mapped")
sh.symbol("MCU_RaspberryPi", "RP2040", "U2", "RP2040", XR, YR, conns,
          footprint="Package_DFN_QFN:QFN-56-1EP_7x7mm_P0.4mm_EP3.2x3.2mm", stub=5.08)

XF, YF = 106.68, 152.4
sh.symbol("Memory_Flash", "W25Q16JVSS", "U3", "W25Q16JVSS", XF, YF, {
    "1": "QSPI_SS", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND", "5": "QSPI_SD0",
    "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3"}, footprint="Package_SO:SOIC-8_5.3x5.3mm_P1.27mm")
C("100n", "+3V3", "GND", XF + 22.86, YF - 15.24)
R("10k", "+3V3", "QSPI_SS", XF - 25.4, YF - 15.24)
R("1k", "QSPI_SS", "BOOT_SW", XF - 17.78, YF - 15.24)
BTN("BOOT_SW", XF - 20.32, YF + 22.86, "BOOT")

XY, YY = 106.68, 198.12
sh.symbol("Device", "Crystal_GND24", "Y1", "12MHz", XY, YY, {"1": "XIN", "2": "GND", "3": "XTAL_O", "4": "GND"},
          footprint="Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm")
C("22p", "XIN", "GND", XY - 15.24, YY + 10.16)
C("22p", "XTAL_O", "GND", XY + 15.24, YY + 10.16)
R("1k", "XOUT", "XTAL_O", XY + 25.4, YY + 10.16)

for i in range(6):
    C("100n", "+3V3", "GND", 165.1 + i * 7.62, 236.22)
C("1u", "DVDD", "GND", 215.9, 236.22)
C("100n", "DVDD", "GND", 223.52, 236.22)
C("100n", "DVDD", "GND", 231.14, 236.22)
R("10k", "+3V3", "RUN", 246.38, 236.22)
BTN("RUN", 256.54, 228.6, "RESET")
sh.symbol("Connector_Generic", "Conn_01x03", "J2", "SWD", 279.4, 236.22,
          {"1": "SWCLK", "2": "GND", "3": "SWDIO"}, footprint="Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical")

# ---- MODE button, LEDs, power senses
BTN("MODE", 50.8, 238.76, "MODE (USB-Blaster only)")
LED("LED_USB", 30.48, 264.16, "green USB")
LED("LED_JTAG", 60.96, 264.16, "yellow JTAG")
LED("LED_ISP", 91.44, 264.16, "red ISP")
R("22k", "VTGT", "VTGT_S", 124.46, 256.54)
R("33k", "VTGT_S", "GND", 132.08, 256.54)
C("100n", "VTGT_S", "GND", 139.7, 256.54)

# ---- USB host for the keyboard / mouse (Pico-PIO-USB)
sh.symbol("Device", "Polyfuse", "F1", "500mA", 30.48, 152.4, {"1": "+5V", "2": "VBUS_H"},
          footprint="Fuse:Fuse_1206_3216Metric")
C("10u", "VBUS_H", "GND", 40.64, 152.4, FP_C10U)
R("22", "USBH_DP_R", "USBH_DP", 50.8, 152.4)
R("22", "USBH_DM_R", "USBH_DM", 58.42, 152.4)
sh.symbol("Connector", "USB_A", "J3", "USB-A (keyboard, mouse)", 30.48, 180.34,
          {"1": "VBUS_H", "2": "USBH_DM", "3": "USBH_DP", "4": "GND", "SH": "GND"},
          footprint="Connector_USB:USB_A_CNCTech_1001-011-01101_Horizontal")
sh.flag("VBUS_H", 40.64, 139.7)

# ---- PS/2: two male mini-DIN plugs into CON5 / CON6 of the board (15.494 mm apart)
XP = 340.36
for i, (dev, con, ref) in enumerate((("KB", "keyboard", "J4"), ("MS", "mouse", "J5"))):
    y = 50.8 + i * 50.8
    for j, sig in enumerate(("CLK", "DAT")):
        q = nxt("Q")
        lv, hv = f"{dev}_{sig}_3V3", f"PS2_{dev}_{sig}"
        sh.symbol("Transistor_FET", "BSS138", q, "BSS138", XP - 50.8 + j * 25.4, y,
                  {"1": "+3V3", "2": lv, "3": hv}, footprint="Package_TO_SOT_SMD:SOT-23")
        R("10k", "+3V3", lv, XP - 63.5 + j * 25.4, y - 2.54)
    sh.symbol("Connector", "Mini-DIN-6", ref, f"PS/2 plug ({con})", XP + 17.78, y, {
        "1": f"PS2_{dev}_DAT", "2": "NC", "3": "GND", "4": "VTGT", "5": f"PS2_{dev}_CLK", "6": "NC",
        }, footprint="karabas-pro-bridge:MiniDIN-6_Male_Insert_THT")  # gen_fp.py

# ---- level shifters: U4 3.3 -> 5 V (VCC from the board), U5 5 -> 3.3 V (VCC 3.3 V)
XB, YB = 254.0, 66.04
_, lv4 = sh.use("74xx", "SN74LV4T125")


# the pins of one '125 gate: ~OE, A, Y (the library names them only by number)
LV4_PINS = {1: ("1", "2", "3"), 2: ("4", "5", "6"), 3: ("10", "9", "8"), 4: ("13", "12", "11")}


def lv4_unit(ref, unit, a, oe, y_out, x, y):
    if unit == 5:  # power: a = the supply
        conns = {"14": a, "7": "GND"}
    else:
        p_oe, p_a, p_y = LV4_PINS[unit]
        conns = {p_oe: oe, p_a: a, p_y: y_out}
    sh.symbol("74xx", "SN74LV4T125", ref, "SN74LV4T125", x, y, conns, unit=unit, footprint=FP_TSSOP14)


# U4: to the board (5 V side)
lv4_unit("U4", 1, "TX_3V3", "GND", "AVR_RX", XB, YB)
R("10k", "+3V3", "TX_3V3", XB - 15.24, YB - 7.62)  # AVR_RX idles high while GP0 is an input
lv4_unit("U4", 2, "MOSI_3V3", "ISP_OE_N", "ISP_MOSI", XB, YB + 20.32)
lv4_unit("U4", 3, "SCK_3V3", "ISP_OE_N", "ISP_SCK", XB, YB + 40.64)
lv4_unit("U4", 4, "GND", "ISP_RST_N", "ISP_RST", XB, YB + 60.96)
lv4_unit("U4", 5, "VTGT", "GND", None, 167.64, 269.24)
C("100n", "VTGT", "GND", 180.34, 269.24)
R("10k", "+3V3", "ISP_OE_N", XB - 15.24, YB + 22.86)
R("10k", "+3V3", "ISP_RST_N", XB - 15.24, YB + 63.5)
# U5: from the board (3.3 V side, 5 V tolerant inputs)
XB2 = XB + 0
lv4_unit("U5", 1, "AVR_TX", "GND", "RX_3V3", XB2, YB + 101.6)
lv4_unit("U5", 2, "ISP_MISO", "GND", "MISO_3V3", XB2, YB + 121.92)
lv4_unit("U5", 3, "GND", "+3V3", "NC", 198.12, 264.16)
lv4_unit("U5", 4, "GND", "+3V3", "NC", 223.52, 264.16)
lv4_unit("U5", 5, "+3V3", "GND", None, 248.92, 269.24)
C("100n", "+3V3", "GND", 261.62, 269.24)
R("100k", "AVR_TX", "GND", XB2 + 25.4, YB + 104.14)
R("100k", "ISP_MISO", "GND", XB2 + 25.4, YB + 124.46)

# ---- cables to the board: JTAG (J2), ISP (J5), UART (J6); same pinout, straight ribbons
XJ = 340.36
sh.symbol("Connector_Generic", "Conn_02x05_Odd_Even", "J6", "JTAG -> J2 FPGA JTAG", XJ, 172.72, {
    "1": "JTAG_TCK", "2": "GND", "3": "JTAG_TDO", "4": "JTAG_VREF", "5": "JTAG_TMS",
    "6": "NC", "7": "NC", "8": "NC", "9": "JTAG_TDI", "10": "GND"},
    footprint="Connector_IDC:IDC-Header_2x05_P2.54mm_Horizontal")
R("33", "TCK_R", "JTAG_TCK", XJ - 50.8, 162.56)
R("33", "TMS_R", "JTAG_TMS", XJ - 43.18, 162.56)
R("33", "TDI_R", "JTAG_TDI", XJ - 35.56, 162.56)
R("33", "TDO_R", "JTAG_TDO", XJ - 27.94, 162.56)
R("10k", "JTAG_VREF", "VJTAG_S", XJ - 50.8, 187.96)
R("100k", "VJTAG_S", "GND", XJ - 43.18, 187.96)

sh.symbol("Connector_Generic", "Conn_02x03_Odd_Even", "J7", "ISP -> J5 AVR ISP", XJ, 218.44, {
    "1": "ISP_MISO", "2": "NC", "3": "ISP_SCK", "4": "ISP_MOSI", "5": "ISP_RST", "6": "GND"},
    footprint="Connector_IDC:IDC-Header_2x03_P2.54mm_Horizontal")
sh.symbol("Connector_Generic", "Conn_01x04", "J8", "UART -> J6 AVR UART", XJ, 248.92, {
    "1": "NC", "2": "GND", "3": "AVR_TX", "4": "AVR_RX"},
    footprint="Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Horizontal")

# ---- notes
sh.text("Karabas-Pro bridge: USB -> PS/2, USB-Blaster (JTAG), AVR ISP, AVR UART.\n"
        "Прошивка: tools/karabas-pro-bridge (board.h = выводы этой схемы).\n"
        "Черновик из gen_sch.py, дальше правится руками. Сверка с прошивкой: check_nets.py.", 25.4, 22.86, 1.8)
sh.text("Питание: от платы через PS/2 (контакт 4, VTGT) и/или от USB-C, через D1 / D2.\n"
        "5 В USB-C в плату не попадают (VTGT только вход, D2). Выключенную плату переходник\n"
        "подпитывает только через PS/2: 3,3 В -> 10k -> диод BSS138 -> 4k7 платы, ~0,2 мА на линию.", 101.6, 27.94)
sh.text("RP2040, flash, кварц, RUN / BOOT: как на Karabas Go rev.C.\n"
        "USB к ПК: 27 Ом. USB-host (GP2 / GP3, Pico-PIO-USB): 22 Ом.", 91.44, 220.98)
sh.text("U4 (питание VTGT = 5 В платы): к плате. Ioff: без 5 В платы\n"
        "выходы в Z и входы ничего не питают. ~OE MOSI / SCK = GP16, RESET = GP15\n"
        "(вход A = GND: открытый сток), подтяжки 10k: при сбросе RP2040 линии отпущены.\n"
        "Но U4 питается от платы раньше, чем встанут 3,3 В: при включении переходника\n"
        "в работающую плату AVR коротко сбрасывается. TX_3V3: 10k к 3,3 В (AVR_RX = 1).\n"
        "U5 (3,3 В): от платы, входы терпят 5 В. MISO без подтяжки к питанию:\n"
        "на плате MISO идёт через TXB0104 (подтяжки меньше 50k ему мешают).\n"
        "74AHCT125 / 74LVC125 по цоколёвке совместимы, но без Ioff.", 205.74, 38.1)
sh.text("PS/2: вилки mini-DIN 6 в CON5 / CON6 платы, между центрами 15,494 мм\n"
        "(rev.E). Подтяжки 4k7 к 5 В на плате; со стороны 3,3 В 10k.\n"
        "Вилки: колодка контактов кабельной вилки, хвосты сквозь плату (футпринт gen_fp.py,\n"
        "площадки под обойму по желанию). Плата переходника стоит вертикально за платой.\n"
        "Координаты контактов по памяти: сверить с колодкой до заказа плат.", 299.72, 27.94)
sh.text("J6 / J7 / J8: угловые, шлейфы вбок; те же номера, что у J2 / J5 / J6 платы, прямые шлейфы.\n"
        "J6 4 (3,3 В платы) только для GP27: без него JTAG не включается.\n"
        "J7 2 / J8 1 (VCC платы) не подключены: питание идёт через PS/2.", 299.72, 266.7)

if __name__ == "__main__":
    if "--force" not in sys.argv:
        raise SystemExit("gen_sch.py: the schematic is edited by hand now, this would overwrite it "
                         "(see the docstring); --force to write anyway")
    sh.write(os.path.join(HERE, PROJECT + ".kicad_sch"), "Karabas-Pro bridge: USB -> PS/2, USB-Blaster, AVR ISP, UART",
             "2026-11-21", "1", ["Firmware: tools/karabas-pro-bridge (RP2040, pico-sdk)",
                                 "Draft from gen_sch.py, edited by hand; check_nets.py compares it with board.h"])
    with open(os.path.join(HERE, PROJECT + ".kicad_pro"), "w") as f:
        f.write('{\n  "meta": {\n    "filename": "%s.kicad_pro",\n    "version": 3\n  }\n}\n' % PROJECT)
    print("nets:", len(sh.nets))
