#!/usr/bin/env python3
"""MCP bench checks. Pass --live under a dedicated Xvfb to check GUI acquisition."""
import json
import os
from pathlib import Path
import statistics
import sys
import tempfile
import time

from contract import schema_errors
from live_parity import live_session, run, success
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "harness"))
from mcp_stdio_client import McpStdioClient


def assert_trace(data):
    assert data["total"] > 8 and len(data["x"]) == 8, data
    sine, dc = data["channels"]["CH1"], data["channels"]["CH2"]
    assert len(sine["volts"]) == len(dc["volts"]) == 8
    assert abs(sine["frequencyHz"] - 1000) < 1 and abs(sine["vpp"] - 4) < .01, sine
    assert abs(dc["meanV"] - 2) < .01 and "frequencyHz" not in dc, dc


def loaded_bench(call, path):
    """Follow one project from CV/CC regulation through a dual-channel capture."""
    call("new_design")
    supply = call("add_part", type="utp1306", properties={"output": "On", "voltage": "5V", "limit": "100mA"})
    scope = call("add_part", type="tbs1052b", x=3000)
    load = call("add_part", type="resistor", x=1500, properties={"power": "1W"})

    def connect(source, pin, target, terminal):
        call("connect", from_part=source["id"], from_pin=pin, to_part=target["id"], to_pin=terminal)

    for pin, channel, leg in [("plus", "ch1", "pin0"), ("minus", "gnd", "pin1")]:
        connect(supply, pin, load, leg)
        connect(scope, channel, load, leg)
    leads = call("get_design")["wires"]
    assert len(leads)==4 and all(w["style"]=="freehand" for w in leads), leads
    for ohms, mode, volts, amps in [(100, "CV", 5, .05), (10, "CC", 1, .1)]:
        call("set_part_properties", part=load["id"], properties={"resistance": f"{ohms}Ω"})
        for output in ("On", "Off"):
            call("set_part_properties", part=supply["id"], properties={"output": output})
            result = call("simulate", seconds=.002)
            meter = result["meters"][supply["label"]]
            measured = result["scopes"][scope["label"]]["CH1"]
            assert meter == (f"{mode} {volts:.2f}V {amps:.3f}A" if output=="On" else "OFF"), meter
            expected = volts if output=="On" else 0
            assert all(abs(measured[k]-expected)<.002 for k in ("minV", "maxV")), measured

    call("set_part_properties", part=supply["id"], properties={"mains":"Off", "output":"On"})
    off = call("simulate", seconds=.002)
    assert off["meters"][supply["label"]] == "OFF"
    assert abs(off["scopes"][scope["label"]]["CH1"]["maxV"]) < 1e-6
    call("set_part_properties", part=supply["id"], properties={"mains":"On"})
    # Under current limit, 5 mA RMS across 10 ohms gives 50 mV RMS.
    call("set_part_properties", part=supply["id"], properties={"output":"On", "ripple":"100Hz"})
    call("set_part_properties", part=scope["id"], properties={"timeDiv":"2ms"})
    call("control_scope", part=scope["id"], action="run", seconds=.045)
    ripple = call("read_scope", part=scope["id"], limit=0)["channels"]["CH1"]
    assert abs(ripple["vpp"]-.14142)<.002 and abs(ripple["frequencyHz"]-100)<1, ripple
    for voltage, limit in (("0V", "100mA"), ("5V", "0A")):
        call("set_part_properties", part=supply["id"], properties={"voltage": voltage, "limit": limit})
        reading = call("simulate", seconds=.02)["scopes"][scope["label"]]["CH1"]
        assert max(abs(reading[k]) for k in ("minV", "maxV")) < 1e-6, reading
    # An externally driven terminal must not sink current into the regulator.
    other = call("add_part", type="utp1306", x=-3000, properties={"output":"On", "voltage":"3V"})
    for pin in ("plus", "minus"):
        connect(other, pin, supply, pin)
    call("set_part_properties", part=supply["id"], properties={"voltage":"2V", "limit":"100mA", "ripple":"Off"})
    meters = call("simulate", seconds=.002)["meters"]
    assert meters[supply["label"]] == "EXT 3.00V 0.000A" and meters[other["label"]] == "CV 3.00V 0.300A", meters
    call("set_part_properties", part=scope["id"], properties={"timeDiv":"200us"})
    call("set_part_properties", part=supply["id"], properties={"output":"Off"})
    # Disconnect the supply before applying AC to the same load and scope.
    for wire in call("get_design")["wires"]:
        if wire["from"].split(".")[0] in (supply["label"], other["label"]):
            call("remove_wire", wire=wire["id"])
    call("remove_part", part=other["id"])
    call("set_part_properties", part=load["id"], properties={"resistance": "50Ω"})
    gen = call("add_part", type="sdg1032x", x=6000, properties={
        "enable1":"On", "enable2":"On", "wave2":"Square", "vpp1":"2V", "vpp2":"2V"})
    for pin in ("ch1", "ch2", "gnd"):
        connect(gen, pin, scope, pin)
    call("save_design", path=str(path))
    call("new_design")
    call("open_design", path=str(path))
    wires = call("get_design")["wires"]
    assert len(wires)==5 and all(w["style"]=="freehand" for w in wires), wires
    call("control_scope", part=scope["id"], action="run", seconds=.005)
    trace = call("read_scope", part=scope["id"], limit=4096)
    for name, peak in (("CH1", .5), ("CH2", 1)):
        y = trace["channels"][name]["volts"]
        assert len(y)==trace["total"] >= 16
        assert abs(min(y)+peak)<.03 and abs(max(y)-peak)<.03, (name,min(y),max(y))
        middle = sum(abs(v)<.7*peak for v in y)/len(y)
        assert (middle > .25 if name=="CH1" else middle < .125), (name, middle)
    # A 500 µs positive square pulse ends at 40% of a 2 ms record
    # when the screen center is 200 µs after the trigger.
    def capture(**settings):
        call("set_part_properties", part=scope["id"], properties=settings)
        call("control_scope", part=scope["id"], action="single", seconds=.006)
        return call("read_scope", part=scope["id"], limit=4096)

    waiting = capture(triggerType="Pulse", trigger="CH2", pulseWidth="400us", delay="200us")
    assert waiting["state"] == "single" and waiting["trigger"] == "ready" and not waiting["total"]
    pulse = capture(pulseWidth="500us")
    assert abs(pulse["delaySeconds"] - .0002) < 1e-9
    y = pulse["channels"]["CH2"]["volts"]
    i = min(range(len(y)), key=lambda i: abs(pulse["x"][i] - .4))
    assert pulse["trigger"] == "complete" and 4 < i < len(y)-4 and y[i-4] > .9 and y[i+4] < -.9
    grounded = capture(triggerType="Edge", trigger="CH1", delay="0s", couple2="GND", slope="Falling")
    y = grounded["channels"]["CH1"]["volts"]
    assert grounded["trigger"] == "complete" and y[len(y)//2-5] > 0 > y[len(y)//2+5]
    assert set(grounded["channels"]["CH2"]["volts"]) == {0}

    # Interpolation traverses intermediate voltages, TrueArb holds each sample.
    call("set_part_properties", part=scope["id"], properties={"couple2":"DC", "trigger":"Free"})
    for mode in ("DDS", "TrueArb"):
        call("set_part_properties", part=gen["id"], properties={
            "enable1":"Off", "wave2":"Arb", "arb2":"0,1,0,-0.25", "arbMode2":mode})
        call("control_scope", part=scope["id"], action="run", seconds=.005)
        y = call("read_scope", part=scope["id"], limit=4096)["channels"]["CH2"]["volts"]
        assert abs(min(y)+.25) < .03 and abs(max(y)-1) < .03, (mode, min(y), max(y))
        assert any(.3 < v < .7 for v in y) == (mode=="DDS"), mode
    # Each 10 ms linear leg spans two cycles. At 5 ms the phase is
    # 0.75 cycles up and 1.25 down. Read the voltage at the generator terminal.
    for direction, expected in (("Up",-1),("Down",1),("UpDown",-1)):
        call("set_part_properties", part=gen["id"], properties={"wave2":"Sine", "sweep2":"Linear",
             "sweepStart2":"100Hz","sweepStop2":"300Hz","sweepTime2":"10ms","sweepDir2":direction})
        call("control_scope", part=scope["id"], action="run", seconds=.005)
        record = call("read_scope", part=scope["id"], limit=4096)
        v = record["channels"]["CH2"]["volts"][-1]
        assert abs(v-expected)<.01, (direction,v)
    call("control_scope", part=scope["id"], action="step", seconds=.010)
    assert call("read_scope", part=scope["id"], limit=4096)["channels"]["CH2"]["volts"][-1] > .99
    call("set_part_properties", part=gen["id"], properties={"sweep2":"Log","sweepDir2":"Up"})
    call("control_scope", part=scope["id"], action="run", seconds=.005)
    # Integrated phase = (sqrt(3)-1)/ln(3) cycles.
    assert abs(call("read_scope", part=scope["id"], limit=4096)["channels"]["CH2"]["volts"][-1]+.865)<.015
    call("set_part_properties", part=gen["id"], properties={"sweep2":"Off","hz2":"10MHz"})
    peaks = []
    for bw in ("Full","20MHz"):
        call("set_part_properties", part=scope["id"], properties={"timeDiv":"20ns","bw2":bw})
        call("control_scope", part=scope["id"], action="run", seconds=.0000006)
        peaks.append(call("read_scope", part=scope["id"], limit=0)["channels"]["CH2"]["vpp"])
    assert .88 < peaks[1]/peaks[0] < .95, peaks
    print("PASS CV/CC, output off, reconnect, reload and matched/unloaded scope channels")


def four_channel_bench(call):
    """Check all SDS inputs, including the second pair's own trigger and measurement data."""
    call("new_design")
    osc = call("add_part", type="sds824xhd", x=3000, properties={
        "trigger": "CH4", "timeDiv": "200us", "scale3": "2V", "position4": "-1.5",
        "invert4": "On", "couple3": "DC", "bw4": "20MHz",
    })
    gen = call("add_part", type="sdg1032x", x=-3000, properties={
        "enable1": "On", "enable2": "On", "vpp1": "4V", "vpp2": "2V", "phase2": "90",
    })
    part = osc["id"]
    for pin, channel in (("gnd", "gnd"), ("gnd", "ch1"), ("gnd", "ch2"), ("ch1", "ch3"), ("ch2", "ch4")):
        call("connect", from_part=gen["id"], from_pin=pin, to_part=part, to_pin=channel)
    status = next(item for item in call("bench_status")["parts"] if item["id"] == part)
    assert status["state"] == "idle"
    assert set(status["pinNets"]) == {"ch1", "ch2", "ch3", "ch4", "gnd"}
    simulated = call("simulate", seconds=.005)["scopes"][osc["label"]]
    assert set(simulated) == {"CH1", "CH2", "CH3", "CH4"}
    assert call("control_scope", part=part, action="single", seconds=.006)["state"] == "stop"
    record = call("read_scope", part=part, offset=2, limit=8)
    assert record["channelCount"] == 4 and record["trigger"] == "complete"
    assert set(record["channels"]) == set(simulated)
    third, fourth = (record["channels"][name] for name in ("CH3", "CH4"))
    assert third["voltsPerDiv"] == 2 and fourth["positionDiv"] == -1.5 and fourth["visible"]
    assert abs(third["vpp"]-4) < .02 and abs(fourth["vpp"]-2) < .02

    def analyze(mode, **options):
        return call("read_scope", part=part, analysis=mode, offset=2, limit=8, **options)["analysis"]

    for source, peer, peak in (("CH3", "CH4", 4), ("CH4", "CH3", 2)):
        data = analyze("Measure", source=source)
        assert data["source"] == source and data["pairedSource"] == peer
        assert abs(data["snapshot"]["Peak-Peak"]["value"]-peak) < .02
        assert abs(abs(data["snapshot"]["Phase"]["value"])-90) < 1
        fft = analyze("FFT", source=source)
        assert abs(fft["peakHz"]-1000) < fft["binHz"]
        cursor = analyze("Time", source=source, cursor1=.25, cursor2=.75)
        assert abs(cursor["deltaSeconds"]-.001) < 1e-8
    for mode in ("CH3+CH4", "CH3-CH4", "CH4-CH3", "CH3*CH4"):
        values = analyze(mode)["values"]
        assert len(values) == 8
        for a, b, v in zip(third["volts"], fourth["volts"], values):
            assert abs(v-{"CH3+CH4": a+b, "CH3-CH4": a-b, "CH4-CH3": b-a, "CH3*CH4": a*b}[mode]) < 1e-5
    assert analyze("CH1-CH2", source="CH4")["values"] == analyze("CH3-CH4")["values"]
    call("read_scope", part=part, analysis="CH3+CH4", source="CH1", error=True)
    call("set_part_properties", part=part, properties={"trigger": "CH3", "show4": "Off"})
    assert call("control_scope", part=part, action="single", seconds=.006)["state"] == "stop"
    assert call("read_scope", part=part, limit=0)["channels"]["CH3"]["volts"] == []
    # Clock two channels of TrueArb from the same simulated time base.
    def capture(first, second, slow=False):
        def points(bits):
            return ",".join("1" if digit == "1" else "-1" for digit in bits)

        frequency = "200Hz" if slow else "1kHz"
        call("set_part_properties", part=gen["id"], properties={
            "wave1":"Arb", "wave2":"Arb", "arbMode1":"TrueArb", "arbMode2":"TrueArb",
            "arb1":points(first), "arb2":points(second), "phase2":"0", "hz1":frequency, "hz2":frequency})
        call("set_part_properties", part=part, properties={
            "trigger":"CH3", "invert4":"Off", "show4":"On", "acquire":"Sample", "triggerType":"Edge",
            "delay":"-1ms" if slow else "-300us", "timeDiv":"1ms" if slow else "200us"})
        assert call("control_scope", part=part, action="single", seconds=.03 if slow else .006)["state"] == "stop"

    def trigger_serial(protocol, condition, baud=9600, **fields):
        call("set_part_properties", part=part, properties={
            "triggerType":"Serial", "serialProtocol":protocol, "trigger":"CH3", "level":"0V",
            "serialSecond":"CH4", "serialLevel2":"0V", "serialCS":"CH1", "serialPolarity":"Low",
            "slope":"Rising", "serialCondition":condition, "serialBaud":str(baud), **fields})
        result = call("control_scope", part=part, action="single", seconds=.03)
        assert result["state"] == "stop", (protocol, result)
        assert call("read_scope", part=part, limit=0)["trigger"] == "complete"

    # 20 bits per millisecond including idle, start, byte (LSB first) and stop.
    capture("1111110"+"01001011"+"11111", "1111110"+"10100101"+"11111")
    uart = dict(part=part, analysis="UART", source="CH3", second="CH4", baud=20000,
                threshold=0, threshold2=0, bits=8, stop=1, parity="None", idleHigh=True, msb=False)
    frames = call("read_scope", **uart)["analysis"]["frames"]
    assert {(f["channel"], f["data"][0]) for f in frames} == {("CH3", 0xd2), ("CH4", 0xa5)}, frames
    assert all(not f["error"] and 0 <= f["start"] < f["end"] <= 1 for f in frames)
    assert abs(frames[0]["startSeconds"] + .0003 - (frames[0]["start"]-.5)*.002) < 1e-8
    assert call("read_scope", offset=1, limit=1, **uart)["analysis"]["frames"] == frames[1:2]
    uart.update(second="Off", msb=True)
    assert call("read_scope", **uart)["analysis"]["frames"][0]["data"] == [0x4b]
    trigger_serial("UART", "Data", 20000, serialValue="210")

    # I2C address 0x52, write, ACK, data 0x39, NACK. Change SDA only while SCL is low.
    bits = "10100100" + "0" + "00111001" + "1"
    capture("1110" + "0110"*len(bits) + "0111", "1000" + "".join(b*4 for b in bits) + "0011")
    i2c = dict(part=part, analysis="I2C", source="CH3", second="CH4", threshold=0, threshold2=0)
    report = call("read_scope", **i2c)["analysis"]
    assert report["total"] > 0 and call("read_scope", limit=0, **i2c)["analysis"]["frames"] == []
    frame = report["frames"][0]
    assert frame["address"] == 0x52 and not frame["read"] and frame["ack"] == [True, False], frame
    assert frame["data"] == [0x39]
    assert call("read_scope", includeRW=True, **i2c)["analysis"]["frames"][0]["address"] == 0xa4
    trigger_serial("I2C", "Address", serialId="82")
    call("set_part_properties", part=part, properties={"serialId":"83"})
    assert call("control_scope", part=part, action="single", seconds=.004)["state"] == "single"
    trigger_serial("I2C", "No Ack")

    # Clock timeout separates repeated SPI bursts. The grounded CS input
    # remains active for the subsequent single-shot data match.
    capture("0"*16 + "0110"*8 + "0"*16, "0"*16 + "".join(b*4 for b in "10100110") + "0"*16)
    spi = dict(part=part, analysis="SPI", source="CH3", second="CH4", threshold=0,
               threshold2=0, csType="Clock Timeout", timeout=.0001, bits=8)
    frames = call("read_scope", **spi)["analysis"]["frames"]
    assert any(f["words"] == [0xa6] and f["channel"] == "CH4" for f in frames), frames
    spi.update(second="Off", miso="CH4", threshold3=0, msb=False, falling=True)
    assert any(f["words"] == [0x65] for f in call("read_scope", **spi)["analysis"]["frames"])
    trigger_serial("SPI", "Data", serialValue="166", serialLevel2="0.1V")

    call("set_part_properties", part=part, properties={"serialPolarity":"High"})
    assert call("control_scope", part=part, action="single", seconds=.004)["state"] == "single"

    # CAN 2.0A, ID 0x123, DLC=2, F8 7F, CRC-15 0x46AC. The literal includes
    # inserted stuff bits through the CRC sequence, then delimiter/ACK/EOF.
    stuffed = "000100100011000001101111100000111110111100011010101100"
    bus = ("1"*20 + stuffed + "101" + "1"*7).ljust(125, "1")
    capture("".join("1" if b == "0" else "0" for b in bus), bus)
    can = dict(part=part, analysis="CAN", source="CH3", second="CH4", baud=125000,
               threshold=0, threshold2=0)
    frames = call("read_scope", **can)["analysis"]["frames"]
    assert any(f["address"] == 0x123 and f["data"] == [0xf8, 0x7f] and f["length"] == 2 and
               not f["remote"] and not f["extended"] and f["crc"] == 0x46ac and
               f["ack"] == [True] and not f["error"] for f in frames), frames
    trigger_serial("CAN", "ID", 125000, serialId="291")

    # LIN 19.2 kbit/s. Break, delimiter, sync, PID 0x92, data and enhanced checksum.
    def lin_stream(checksum):
        fields = (0x55, 0x92, 0x12, 0x34, checksum)
        payload = "".join("0" + f"{b:08b}"[::-1] + "1" for b in fields)
        return ("1"*10 + "0"*14 + "1" + payload).ljust(96, "1")

    capture(lin_stream(0x27), "11", slow=True)
    lin = dict(part=part, analysis="LIN", source="CH3", threshold=0, baud=19200)
    frames = call("read_scope", **lin)["analysis"]["frames"]
    assert any(f["address"] == 0x12 and f["data"] == [0x12, 0x34] and
               f["checksum"] == 0x27 and not f["error"] for f in frames), frames
    trigger_serial("LIN", "ID", 19200, serialId="18")
    capture(lin_stream(0x26), "11", slow=True)
    assert any(f["error"] for f in call("read_scope", **lin)["analysis"]["frames"])

    trigger_serial("LIN", "Error", 19200)

    for invalid in ({"analysis":"SPI","bits":33}, {"analysis":"SPI","second":"Off"},
                    {"analysis":"SPI","cs":"CH1"}, {"analysis":"SPI","csType":"Clock Timeout","timeout":0},
                    {"analysis":"CAN","bits":8}, {"analysis":"LIN","second":"CH2"},
                    {"analysis":"I2C","second":"Off"}, {"analysis":"I2C","baud":9600},
                    {"analysis":"UART","bits":9}, {"analysis":"UART","stop":0.5},
                    {"analysis":"UART","second":"CH1"}, {"analysis":"FFT","threshold":0}):
        call("read_scope", part=part, error=True, **invalid)
    print("PASS SDS824X HD four-channel acquisition, analysis, math, triggers, UART, I2C, SPI, CAN and LIN")


def instrument_contract(call):
    call("new_design")
    invalid = [
        ("multimeter", {"mode": "Power"}),
        ("test_probe", {"color": "Orange"}),
        ("tbs1052b", {"scale4": "1V"}),
        ("sds824xhd", {"position1": "30"}),
        ("utp1306", {"voltage": "5A"}),
        ("utp1306", {"voltage": "5Vpp"}),
        ("sds824xhd", {"serialProtocol": "SPI", "serialCondition": "Start"}),
        ("sds824xhd", {"triggerType": "Serial", "serialProtocol": "I2C", "serialSecond": "CH1"}),
        ("sds824xhd", {"triggerType": "Serial", "serialProtocol": "SPI", "serialCondition": "Data", "serialCS": "CH1"}),
        ("utp1306", {"output": "On", "limit": "-1A"}),
        ("sdg1032x", {"wave1": "Unknown"}),
        ("sdg1032x", {"hz1": "99GHz"}),
        ("sdg1032x", {"wave1": "Square", "hz1": "10MHz", "duty1": "5"}),
        ("sdg1032x", {"arb2": "1,0,1.01"}),
        ("sds824xhd", {"serialProtocol": "LIN", "serialId": "64"}),
        ("tbs1052b", {"level": "301V"}),
    ]
    ids = {kind: call("add_part", type=kind)["id"] for kind in sorted({k for k, _ in invalid})}
    before = call("bench_status")
    for kind, part in ids.items():
        controls = call("bench_status", detail="controls", part=part)["parts"][0]["controls"]
        defaults = next(p["properties"] for p in before["parts"] if p["id"] == part)
        info = call("get_part_info", type=kind)
        definitions = {d["key"] for d in info["propertyDefinitions"]}
        assert set(controls) == definitions, (kind, set(controls) ^ definitions)
        assert set(controls) == set(defaults), (kind, set(controls) ^ set(defaults))
        assert all(controls.values()), kind
        print(kind, len(controls), "controls")
        saved = call("set_part_properties", part=part, properties=defaults, summary=True)
        assert saved["properties"] == defaults, kind
    for kind, props in invalid:
        for issue in (call("add_part", type=kind, properties=props, error=True),
                      call("set_part_properties", part=ids[kind], properties=props, error=True)):
            assert issue["code"] == "INVALID_ARGUMENTS", issue
            assert issue["pointer"] == "/arguments/properties/" + next(reversed(props)), issue
    assert call("bench_status") == before, "rejected edits leaked into the bench"

    brief = call("bench_status", detail="summary")["parts"]
    assert {p["id"] for p in brief} == set(ids.values())
    assert all("properties" not in p for p in brief)
    call("bench_status", detail="controls", error=True)
    osc = ids["tbs1052b"]
    row, = call("bench_status", detail="controls", part=osc)["parts"]
    assert row["id"] == osc
    for key in ("pos1", "pos2", "display1", "display2", "fine1", "fine2"):
        assert isinstance(row["controls"][key], dict), key
    props = {"pos1": "1.5", "display2": "Off"}
    edited = call("set_part_properties", part=osc, properties=props, summary=True)
    assert edited == {"id": osc, "type": "tbs1052b", "label": row["label"], "properties": props}
    selected, = call("bench_status", part=row["label"], keys=["pos1"])["parts"]
    assert selected["id"] == osc and selected["properties"] == {"pos1": "1.5"}
    call("bench_status", part=osc, keys=["position1"], error=True)
    print("PASS instrument discovery, compact reads and writes, atomic input rejection")


def sds_triggers(call):
    call("load_example", name="SDS824X HD")
    def check(kind, expected, **extra):
        props = dict(triggerType=kind, trigger="CH1", slope="Rising", lowerLevel="-500mV",
                     upperLevel="500mV", pulseWidth="200us", timeLimit="<=", triggerMode="Normal")
        props.update(extra)
        call("set_part_properties", part="OSC1", properties=props)
        result = call("control_scope", part="OSC1", action="single", seconds=.004)
        assert result["state"] == ("stop" if expected else "single"), (props, result)
        if expected:
            out = call("read_scope", part="OSC1", limit=0)
            assert out["trigger"] == "complete" and 9900 <= out["total"] <= 10001, out
    check("Window", True)
    # The demo feeds a DC supply into CH3 and a sine into CH1. Use the
    # stopped record to compare arbitrary-pair math with the same page.
    page = dict(part="OSC1", offset=27, limit=8)
    full = call("read_scope", **page)
    single = call("read_scope", **page, payload="source", source="CH3")
    assert single["x"] == full["x"] and single["channels"] == {"CH3": full["channels"]["CH3"]}
    a, b = (full["channels"][key]["volts"] for key in ("CH3", "CH1"))
    assert len(a) == len(b) == 8
    for mode in ("Add", "Subtract", "Multiply"):
        result = call("read_scope", **page, analysis=mode, source="CH3", second="CH1", payload="analysis")
        assert "channels" not in result and "x" not in result
        values = result["analysis"]["values"]
        assert len(values) == 8
        for x, y, actual in zip(a, b, values):
            assert abs(actual - {"Add": x+y, "Subtract": x-y, "Multiply": x*y}[mode]) < 1e-5
    call("read_scope", **page, payload="analysis", error=True)
    call("read_scope", **page, analysis="Add", source="CH3", second="Off", error=True)
    check("Window", False, lowerLevel="-2V", upperLevel="2V")
    check("Slope", True)
    check("Slope", False, pulseWidth="100us")
    check("Interval", True, timeLimit="Inside", pulseWidth="900us", upperTime="1.1ms")
    check("Interval", False, timeLimit="Outside", pulseWidth="900us", upperTime="1.1ms")
    check("Dropout", True, pulseWidth="750us", dropout="Edge")
    check("Dropout", False, pulseWidth="750us", dropout="State")
    check("Runt", True, upperLevel="2V")
    check("Runt", False)
    check("Nth Edge", False, edgeNumber="3", pulseWidth="700us")
    check("Nth Edge", True, edgeNumber="1", pulseWidth="300us")
    call("set_part_properties", part="OSC1", properties={"triggerType":"Edge","memoryDepth":"100k","triggerMode":"Auto"})
    call("control_scope", part="OSC1", action="run", seconds=.0012)
    call("control_scope", part="OSC1", action="step", seconds=.001)
    deep = call("read_scope", part="OSC1", offset=99000, limit=2)
    assert 99002<=deep["total"]<=100001 and len(deep["x"])==2, deep["total"]
    # Check 1M sample spacing without making every debug run wait for a full record.
    call("set_part_properties", part="OSC1", properties={"memoryDepth":"1M", "timeDiv":"500us"})
    call("control_scope", part="OSC1", action="run", seconds=.00003)
    partial = call("read_scope", part="OSC1", offset=5500, limit=2)
    assert len(partial["x"]) == 2 and 5502 <= partial["total"] <= 6001, partial["total"]
    print("PASS SDS advanced triggers, thresholds, timing qualification and depth")


def standalone(exe, root):
    with McpStdioClient(exe, root, request_timeout=40) as client:
        descriptors = {t["name"]: t for t in client.request("tools/list")["tools"]}

        def call(tool, error=False, **args):
            result = client.request("tools/call", {"name": tool, "arguments": args})
            assert result["isError"] == error, (tool, result)
            if error:
                return result["structuredContent"]["issues"][0]
            data = result["structuredContent"]
            assert json.loads(result["content"][0]["text"]) == data
            assert not schema_errors(descriptors[tool]["outputSchema"], data), (tool, data)
            return data

        instrument_contract(call)
        loaded_bench(call, root.parent/"loaded.pvt")
        four_channel_bench(call)
        sds_triggers(call)
        call("load_example", name="Instrument bench")
        call("save_design", path=str(root.parent/"bench.pvt"))
        status = call("bench_status")
        assert not status["live"] and status["mode"] == "breadboard"
        parts = {p["type"]: p for p in status["parts"]}
        assert parts["test_probe"]["tipContacts"]
        osc = parts["tbs1052b"]["id"]
        assert call("read_scope", part=osc)["state"] == "idle"
        call("control_scope", part=osc, action="run")
        call("control_scope", part=osc, action="step", noisePercent=2, error=True)
        call("control_scope", part=osc, action="stop")
        trace = call("read_scope", part=osc, limit=8)
        assert_trace(trace)
        for channel in trace["channels"].values():
            assert channel["visible"] and channel["positionDiv"] == 0
        assert trace["channelCount"] == 2 and set(trace["channels"]) == {"CH1", "CH2"}
        call("read_scope", part=osc, analysis="FFT", source="CH3", error=True)
        call("read_scope", part=osc, analysis="CH4-CH3", error=True)
        assert trace["state"] == "stop"
        assert call("read_scope", part=osc, offset=4, limit=4)["x"] == trace["x"][4:]
        def analyze(mode, **options):
            return call("read_scope", part=osc, limit=8, analysis=mode, **options)["analysis"]
        measured = analyze("Measure")
        snapshot = measured["snapshot"]
        assert abs(snapshot["Frequency"]["value"]-1000)<1 and snapshot["Frequency"]["unit"]=="Hz"
        assert abs(snapshot["Peak-Peak"]["value"]-4)<.01
        gated = analyze("Measure",cursor1=.1,cursor2=.11)["snapshot"]
        assert gated["Peak-Peak"]["value"]<1
        call("read_scope",part=osc,analysis="Measure",cursor2=-.1,error=True)
        assert abs(measured["rmsV"]-2**.5)<.01 and abs(measured["periodSeconds"]-.001)<1e-6, measured
        assert abs(measured["riseSeconds"]-.000295)<.000003 and abs(measured["dutyPercent"]-50)<.1
        assert "periodSeconds" not in analyze("Measure",source="CH2")
        c = analyze("Time",cursor1=.25,cursor2=.75)
        assert abs(c["reciprocalHz"]-1000)<.01 and abs(c["deltaSeconds"]-.001)<1e-8
        assert analyze("Amplitude",cursor1=-2,cursor2=1)["deltaV"]==3
        call("read_scope",part=osc,analysis="Time",cursor1=1.1,error=True)
        for op in ("CH1+CH2","CH1-CH2","CH2-CH1","CH1*CH2"):
            values = analyze(op)["values"]
            for i,v in enumerate(values):
                a,b = (trace["channels"][ch]["volts"][i] for ch in ("CH1","CH2"))
                assert abs(v-{"CH1+CH2":a+b,"CH1-CH2":a-b,"CH2-CH1":b-a,"CH1*CH2":a*b}[op]) < 1e-5
        for window in ("Hanning","Rectangular","Flattop"):
            dc = analyze("FFT",window=window,source="CH2")
            assert dc["peakHz"] == 0 and abs(dc["peakDbV"]-6.02)<.01, dc
        fft = analyze("FFT",window="Hanning")
        assert abs(fft["peakHz"]-1000)<fft["binHz"] and abs(fft["peakDbV"]-3.01)<.2, fft
        compact = call("read_scope", part=osc, analysis="FFT", window="Hanning", limit=8, payload="analysis")
        assert compact["analysis"] == fft and "channels" not in compact and "x" not in compact
        assert fft["total"]==1025 and len(fft["dbV"])==8
        assert call("read_scope",part=osc,analysis="FFT",offset=4,limit=4)["analysis"]["dbV"]==fft["dbV"][4:]
        assert trace["noisePercent"] == 0
        call("set_part_properties", part=osc, properties={"invert2":"On","fine2":"Fine"})
        call("control_scope", part=osc, action="run")
        assert abs(call("read_scope", part=osc, limit=0)["channels"]["CH2"]["meanV"]+2)<.001
        call("set_part_properties", part=osc, properties={"invert2":"Off"})
        for level in (.125, .5, 5, 0):
            call("control_scope", part=osc, action="run", seconds=.005, noisePercent=level)
            record = call("read_scope", part=osc, limit=4096)
            dc = record["channels"]["CH2"]
            assert record["noisePercent"] == level and "frequencyHz" not in dc
            sigma = statistics.pstdev(dc["volts"])
            assert abs(sigma-level*.01) < max(.00001, level*.002), (level, sigma)
            call("control_scope", part=osc, action="step", seconds=.005)
            call("control_scope", part=osc, action="stop")
            frozen = call("read_scope", part=osc, limit=4096)["channels"]["CH2"]
            if level:
                assert dc["volts"][:32] != frozen["volts"][:32], level
            assert frozen == call("read_scope", part=osc, limit=4096)["channels"]["CH2"]
        for invalid in (-.01, 5.01, "0.5"):
            call("control_scope", part=osc, action="run", noisePercent=invalid, error=True)
        call("read_scope", part=osc, limit=4097, error=True)
        call("control_scope", part="PS1", action="run", error=True)
        call("set_part_properties", part=osc, properties={"acquire":"Average", "averages":"4"})
        assert call("control_scope", part=osc, action="single", seconds=.0035)["state"]=="single"
        partial = call("read_scope", part=osc, limit=0)
        assert partial["averageCount"]==1 and partial["averageTarget"]==4, partial
        assert call("control_scope", part=osc, action="step", seconds=.02)["state"]=="stop"
        averaged = call("read_scope", part=osc, limit=8)
        assert averaged["acquire"]=="Average" and averaged["averageCount"]==4, averaged
        assert_trace(averaged)
        call("control_scope", part=osc, action="single", seconds=.02, noisePercent=5)
        filtered = call("read_scope", part=osc, limit=4096)
        assert filtered["averageCount"] == 4 and filtered["noisePercent"] == 5
        assert .008 < statistics.pstdev(filtered["channels"]["CH2"]["volts"]) < .032
        call("set_part_properties", part=osc, properties={"acquire":"Sample", "trigger": "CH2", "level": "9V"})
        assert call("read_scope", part=osc)["total"] == 0
        assert call("control_scope", part=osc, action="single")["state"] == "single"
        assert call("control_scope", part=osc, action="step")["state"] == "single"
        assert call("control_scope", part=osc, action="force")["state"] == "stop"
        assert call("read_scope", part=osc, limit=0)["trigger"] == "complete"
        call("new_design")
        board = call("add_part", type="breadboard", properties={"size": "SYB-500"})["id"]
        for pin, size in [("1u15", 15), ("1u16", 20), ("1j1", 5), ("P3_1", 25), ("J1B", 1)]:
            assert len(call("bench_status", board=board, hole=pin)["hole"]["bus"]) == size
        probe = call("attach_probe", part=board, pin="1u15", color="Blue", rotation=90)
        assert probe["lead"] == "lead" and probe["properties"]["color"] == "Blue"
        call("attach_probe", part=probe["id"], pin="tip", error=True)
        supply = call("add_part", type="utp1306")["id"]
        call("connect", from_part=probe["id"], from_pin="lead", to_part=supply, to_pin="plus")
        lead, = call("get_design")["wires"]
        assert lead["style"] == "freehand", lead
        original = call("get_wire", wire=lead["id"])
        for style in ("routed", "freehand"):
            wire = call("set_wire_style", wire=lead["id"], style=style)
            assert wire["style"] == style
            assert all(wire["points"][i] == original["points"][i] for i in (0, -1))
        linked = call("bench_status", board=board, hole="1u1")["hole"]
        assert "PS1.plus" in linked["externalPins"], linked
        assert call("bench_status", board=board, hole="1u16")["hole"]["net"] != linked["net"]
        assert call("set_project_mode", mode="multi_view")["mode"] == "multi_view"
        assert call("bench_status")["mode"] == "multi_view"
        assert call("set_project_mode", mode="breadboard")["mode"] == "breadboard"
        print("PASS standalone acquisition, trigger, paging, physical probe, SYB-500 and project mode")
        call("new_design")
        call("set_project_mode", mode="multi_view")
        call("add_part", type="resistor", x=0, y=0)
        call("add_part", type="resistor", x=2000, y=0)
        pair = dict(from_part="R1", from_pin="pin0", to_part="R2", to_pin="pin0")
        samples = [{"x": 400, "y": -380}, {"x": 1100, "y": -480}]
        call("connect", **pair, views=["breadboard"])
        call("connect", **pair, views=["schematic"], points=samples)
        call("connect", **pair, views=["pcb"], style="freehand", error=True)
        call("connect", **pair, views=["pcb"])
        bb, sch, pcb = call("get_design")["wires"]
        assert bb["style"] == pcb["style"] == "routed"
        assert sch["style"] == "freehand" and call("get_wire", wire=sch["id"])["pointCount"] > 4
        call("set_wire_style", wire=pcb["id"], style="freehand", error=True)
        stroke = call("set_wire_style", wire=bb["id"], style="freehand", points=samples)
        assert min(p["y"] for p in stroke["points"]) < -400
        saved = str(root.parent/"paths.pvt")
        call("save_design", path=saved)
        call("open_design", path=saved)
        assert call("get_wire", wire=bb["id"]) == stroke
        assert call("set_wire_style", wire=sch["id"], style="routed")["style"] == "routed"
        call("add_part", type="resistor", x=3300, y=500)
        branch = dict(from_part="R2", from_pin="pin0", to_part="R3", to_pin="pin0")
        call("connect", **branch, views=["breadboard"])
        assert call("get_design")["wires"][-1]["style"] == "freehand"
        call("connect", **branch, views=["schematic"])
        assert call("get_design")["wires"][-1]["style"] == "routed"
        call("add_part", type="vep_terminal", label="T", x=5000, y=500)
        call("connect", wires=[["T.plus", "R3.pin1"], ["R2.pin1", "T.minus"]], views=["breadboard"])
        call("connect", wires=[["T.plus", "R3.pin1"]], views=["schematic"], style="routed")
        call("connect", wires=[["T.plus", "R1.pin1"]], views=["schematic"])
        call("connect", wires=[["T.plus", "R1.pin1"]], views=["breadboard"])
        leads = call("get_design")["wires"][-5:]
        assert [w["style"] for w in leads] == ["freehand", "routed", "routed", "routed", "freehand"], leads
        assert call("get_wire", wire=leads[0]["id"])["pointCount"] > 2
        print("PASS freehand defaults, VEP overrides per view, conversion, curves, persistence and PCB exclusion")


def live(exe, root):
    with live_session(exe, root, root/"bench.pvt") as (_, _, client, _):
        def call(tool, **args):
            return success(run(exe, client, "--attach", [(tool, args)])[0])

        assert call("get_design")["title"] == "Instrument bench"
        assert call("bench_status", detail="summary")["live"]
        row, = call("bench_status", part="OSC1", detail="controls", keys=["pos2"])["parts"]
        assert row["controls"] == {"pos2": {"min": -4, "max": 4, "unit": "div"}}
        changed = call("set_part_properties", part="OSC1", properties={"fine2": "Fine"}, summary=True)
        assert changed["properties"] == {"fine2": "Fine"}
        assert call("control_scope", part="OSC1", action="run")["live"]
        deadline = time.monotonic()+20
        while True:
            trace = call("read_scope", part="OSC1", limit=8)
            if trace.get("channels", {}).get("CH1", {}).get("frequencyHz"):
                break
            if time.monotonic() > deadline:
                raise TimeoutError("No live scope trace")
            time.sleep(.1)
        assert_trace(trace)
        for channel in trace["channels"].values():
            assert channel["visible"] and channel["positionDiv"] == 0
        call("control_scope", part="OSC1", action="stop")
        one = call("read_scope", part="OSC1", limit=8)
        two = call("read_scope", part="OSC1", limit=8, analysis="Measure")
        assert abs(two["analysis"]["rmsV"]-2**.5)<.02
        result = call("read_scope", part="OSC1", limit=0, analysis="FFT", payload="analysis")
        assert "channels" not in result and "x" not in result
        fft = result["analysis"]
        assert abs(fft["peakHz"]-1000)<fft["binHz"]
        assert one["state"] == "stop" and one["channels"] == two["channels"]
        assert one["x"] == two["x"] and two["simulatedSeconds"] > one["simulatedSeconds"]
        wire = call("get_design")["wires"][0]
        style = "routed" if wire["style"] == "freehand" else "freehand"
        call("set_wire_style", wire=wire["id"], style=style)
        assert call("get_wire", wire=wire["id"])["style"] == style
        assert call("set_project_mode", mode="multi_view")["mode"] == "multi_view"
        assert call("bench_status")["mode"] == "multi_view"
        print("PASS live GUI acquisition, stopped trace with advancing clock and project mode")


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="pv-mcp-bench-") as tmp:
        directory = Path(tmp)
        os.environ["PV_DOCUMENT_OPERATIONS_DIR"] = str(directory/"operations")
        standalone(binary, directory/"stdio")
        if "--live" in sys.argv:
            live(binary, directory)
