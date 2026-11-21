#!/usr/bin/env python3
"""Compares the netlist of the schematic with the pins of the firmware.

    python3 check_nets.py     # needs kicad-cli; exits 1 on a difference

For every PIN_* of tools/karabas-pro-bridge/src/board.h the GPIO of the RP2040 (U2) must sit on
the net that leads to the expected part pin, through at most one series resistor.
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD_H = os.path.join(HERE, "../../tools/karabas-pro-bridge/src/board.h")

# PIN_* -> where its signal must end up: (ref, pin) of the part on the other side
EXPECT = {
    "PIN_UART_TX": [("U4", "2")],       # 1A -> 1Y AVR_RX
    "PIN_UART_RX": [("U5", "3")],       # 1Y <- 1A AVR_TX
    "PIN_USBH_DP": [("J3", "3")],       # via 22R
    "PIN_KB_CLK": [("Q1", "2")],
    "PIN_KB_DAT": [("Q2", "2")],
    "PIN_MS_CLK": [("Q3", "2")],
    "PIN_MS_DAT": [("Q4", "2")],
    "PIN_TCK": [("J6", "1")],
    "PIN_TMS": [("J6", "5")],
    "PIN_TDI": [("J6", "9")],
    "PIN_TDO": [("J6", "3")],
    "PIN_ISP_MOSI": [("U4", "5")],
    "PIN_ISP_SCK": [("U4", "9")],
    "PIN_ISP_MISO": [("U5", "6")],
    "PIN_ISP_RST": [("U4", "13")],      # ~OE of the reset gate
    "PIN_ISP_OE": [("U4", "4"), ("U4", "10")],
    "PIN_MODE": [("SW3", "1")],
    "PIN_LED_JTAG": [("R11", "1")],
    "PIN_LED_ISP": [("R12", "1")],
    "PIN_LED": [("R10", "1")],
    "PIN_VTGT": [("R13", "2"), ("R14", "1")],
    "PIN_VJTAG": [("R30", "2"), ("R31", "1")],
}
# the buffers and connectors behind them: (ref, pin) -> (ref, pin) on the board side
FAR = {
    ("U4", "2"): ("J8", "4"), ("U5", "3"): ("J8", "3"),
    ("U4", "5"): ("J7", "4"), ("U4", "9"): ("J7", "3"), ("U5", "6"): ("J7", "1"),
    ("U4", "13"): ("J7", "5"),
    ("Q1", "2"): ("J4", "5"), ("Q2", "2"): ("J4", "1"), ("Q3", "2"): ("J5", "5"), ("Q4", "2"): ("J5", "1"),
}
# gate in -> out of the '125 and the BSS138 source -> drain
THROUGH = {("U4", "2"): ("U4", "3"), ("U5", "3"): ("U5", "2"), ("U4", "5"): ("U4", "6"),
           ("U4", "9"): ("U4", "8"), ("U5", "6"): ("U5", "5"), ("U4", "13"): ("U4", "11"),
           ("Q1", "2"): ("Q1", "3"), ("Q2", "2"): ("Q2", "3"), ("Q3", "2"): ("Q3", "3"), ("Q4", "2"): ("Q4", "3")}


def netlist():
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "n.xml")
        subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml", "-o", out,
                        os.path.join(HERE, "karabas-pro-bridge.kicad_sch")], check=True, capture_output=True)
        x = open(out, encoding="utf-8").read()
    nets = {}
    for name, body in re.findall(r'<net code="\d+" name="([^"]*)"[^>]*>(.*?)</net>', x, re.S):
        nets[name] = set(re.findall(r'<node ref="([^"]+)" pin="([^"]+)"', body))
    pinfun = {}
    for ref, pin, fn in re.findall(r'<node ref="(U2)" pin="([^"]+)" pinfunction="([^"]*)"', x):
        pinfun[fn.rsplit("_", 1)[0].split("/")[0]] = pin  # "GPIO26/ADC0_38"
    return nets, pinfun


def main():
    nets, pinfun = netlist()
    net_of = {}
    for name, nodes in nets.items():
        for n in nodes:
            net_of[n] = name

    def reach(node):
        """nodes on the net of `node`, and one series resistor further"""
        res = set(nets[net_of[node]])
        for ref, pin in list(res):
            if ref.startswith("R") and (ref, pin) != node:
                other = (ref, "2" if pin == "1" else "1")
                if other in net_of:
                    res |= nets[net_of[other]]
        return res

    pins = dict(re.findall(r"#define (PIN_\w+)\s+(\d+)", open(BOARD_H).read()))
    bad = 0
    for name, gpio in pins.items():
        if name not in EXPECT:
            print(f"{name}: not in the check list"); bad += 1; continue
        u2 = ("U2", pinfun.get(f"GPIO{gpio}", "?"))
        if u2 not in net_of:
            print(f"{name} GPIO{gpio}: not connected"); bad += 1; continue
        got = reach(u2)
        for want in EXPECT[name]:
            if want not in got:
                print(f"{name} GPIO{gpio} (net {net_of[u2]}): {want} not reached"); bad += 1
                continue
            if want in FAR:
                nxt = THROUGH[want]
                if FAR[want] not in reach(nxt):
                    print(f"{name}: {nxt} does not reach {FAR[want]}"); bad += 1
    print("check_nets: " + ("OK, %d pins" % len(pins) if not bad else "%d differences" % bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
