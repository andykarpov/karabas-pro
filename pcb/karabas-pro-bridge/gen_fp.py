#!/usr/bin/env python3
"""Footprint of the PS/2 plugs J4 / J5: the contact insert of a cable mini-DIN 6 plug, its
solder tails straight through the board (the board of the bridge stands vertically behind the
board of the Karabas, the plugs go straight into CON5 / CON6).

    python3 gen_fp.py   # writes karabas-pro-bridge.pretty/MiniDIN-6_Male_Insert_THT.kicad_mod

NOT CHECKED AGAINST A PART: the pin positions are the usual mini-DIN 6 geometry from memory
(3 / 4 on a 6.8 mm line, 1 / 2 2.6 mm apart at the bottom, 5 / 6 at the top, all near a
3.4 mm circle). Measure the insert before ordering boards and correct PINS below.

Top view = looking at the face of the plug (it sticks out of the top side): the male face is the
mirror of the socket face, so pin 1 is at the RIGHT (in the socket face pin 1 is at the left).
The key (the gap of the shell) is up.
Pads "3" around the pins are for the shell (pin 3 is GND): optional, solder it or not.
"""
import math
import os
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "MiniDIN-6_Male_Insert_THT"
R = 3.4  # mm, the circle of the contacts
PINS = {
    "1": (1.3, math.sqrt(R * R - 1.3 * 1.3)),   # bottom right
    "2": (-1.3, math.sqrt(R * R - 1.3 * 1.3)),  # bottom left
    "3": (R, 0.0),                               # right
    "4": (-R, 0.0),                              # left
    "5": (R * math.cos(math.radians(45)), -R * math.sin(math.radians(45))),   # top right
    "6": (-R * math.cos(math.radians(45)), -R * math.sin(math.radians(45))),  # top left
}
DRILL, PAD = 1.0, 1.6
SHELL_D = 9.5  # mm, the metal shell
TABS = [(-(SHELL_D / 2 + 1.2), 0.0), (SHELL_D / 2 + 1.2, 0.0)]  # shell tabs: slots on GND


def u(*p):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "karabas-pro-bridge/fp/" + "/".join(map(str, p))))


def f(v):
    return f"{v:.3f}".rstrip("0").rstrip(".")


def main():
    out = [f'(footprint "{NAME}"', ' (version 20241229)', ' (generator "gen_fp.py")', ' (layer "F.Cu")',
           ' (descr "Contact insert of a cable mini-DIN 6 plug (PS/2), tails through the board; shell tabs optional. '
           'Pin positions NOT checked against a part")',
           ' (tags "mini-DIN PS/2 plug male")',
           f' (property "Reference" "REF**" (at 0 {-(SHELL_D / 2 + 2.5)} 0) (layer "F.SilkS") (uuid "{u("ref")}") '
           '(effects (font (size 1 1) (thickness 0.15))))',
           f' (property "Value" "{NAME}" (at 0 {SHELL_D / 2 + 2.5} 0) (layer "F.Fab") (uuid "{u("val")}") '
           '(effects (font (size 1 1) (thickness 0.15))))',
           ' (attr through_hole)']
    # the shell outline, the key gap at the top
    r = SHELL_D / 2
    out.append(f' (fp_circle (center 0 0) (end {f(r)} 0) (stroke (width 0.12) (type solid)) (fill no) (layer "F.SilkS") (uuid "{u("silk")}"))')
    out.append(f' (fp_circle (center 0 0) (end {f(r)} 0) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab") (uuid "{u("fab")}"))')
    out.append(f' (fp_line (start -1 {f(-r - 0.6)}) (end 1 {f(-r - 0.6)}) (stroke (width 0.12) (type solid)) (layer "F.SilkS") (uuid "{u("key")}"))')
    out.append(f' (fp_text user "KEY" (at 0 {f(-r + 1.2)} 0) (layer "F.Fab") (uuid "{u("keyt")}") (effects (font (size 0.6 0.6) (thickness 0.1))))')
    cr = r + 2.6
    out.append(f' (fp_circle (center 0 0) (end {f(cr)} 0) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd") (uuid "{u("crt")}"))')
    for num, (x, y) in PINS.items():
        shape = "rect" if num == "1" else "circle"
        out.append(f' (pad "{num}" thru_hole {shape} (at {f(x)} {f(y)}) (size {PAD} {PAD}) (drill {DRILL}) '
                   f'(layers "*.Cu" "*.Mask") (uuid "{u("pad", num)}"))')
        out.append(f' (fp_text user "{num}" (at {f(x * 1.0)} {f(y + (1.6 if y >= 0 else -1.6))} 0) (layer "F.Fab") '
                   f'(uuid "{u("pn", num)}") (effects (font (size 0.6 0.6) (thickness 0.1))))')
    for i, (x, y) in enumerate(TABS):
        out.append(f' (pad "3" thru_hole oval (at {f(x)} {f(y)}) (size 2.2 3.6) (drill oval 1.2 2.6) '
                   f'(layers "*.Cu" "*.Mask") (uuid "{u("tab", i)}"))')
    out.append(")")
    os.makedirs(os.path.join(HERE, "karabas-pro-bridge.pretty"), exist_ok=True)
    with open(os.path.join(HERE, "karabas-pro-bridge.pretty", NAME + ".kicad_mod"), "w") as fh:
        fh.write("\n".join(out) + "\n")
    with open(os.path.join(HERE, "fp-lib-table"), "w") as fh:
        fh.write('(fp_lib_table\n  (version 7)\n  (lib (name "karabas-pro-bridge")(type "KiCad")'
                 '(uri "${KIPRJMOD}/karabas-pro-bridge.pretty")(options "")(descr "parts of the bridge"))\n)\n')


if __name__ == "__main__":
    main()
