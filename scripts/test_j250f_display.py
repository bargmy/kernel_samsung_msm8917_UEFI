#!/usr/bin/env python3
"""Test real ownership/scanout code and execute embedded AML in simulated memory.

This never maps hardware. UEFI scalar/MMIO test doubles are used for the C
scanout unit, not as evidence of a complete Project Mu build or hardware ABI.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TEST = ROOT / "tests/display"

def run(args, env=None):
    p = subprocess.run([str(x) for x in args], capture_output=True, text=True,
                       env=env, timeout=30)
    if p.returncode:
        raise RuntimeError(f"command failed ({p.returncode}): {args}\n{p.stdout}{p.stderr}")
    return p.stdout + p.stderr

def value(text,name):
    m=re.search(r"Evaluation of "+re.escape(name)+r" returned object[^\n]*\n(.*?)(?=\nEvaluating |\Z)",text,re.S)
    if not m: raise AssertionError(f"Missing evaluation {name}\n{text}")
    return m.group(1)

def expected_display_resources():
    ranges = [(0xD800C000, 0x1000), (0xA8000000, 0x300000),
              (0xA8500000, 0x200000), (0x01C00000, 0x10000),
              (0x01F00000, 0x10000), (0xD8800000, 0x800000)]
    resources = [struct.pack("<BHBII", 0x86, 9, 1, base, size) for base, size in ranges]
    resources.append(struct.pack("<BHBII", 0x86, 9, 1, 0x01A01010, 0xC))
    resources.append(struct.pack("<BHBII", 0x86, 9, 0, 0x01A6B800, 0xB4))
    resources.append(struct.pack("<BHBII", 0x86, 9, 1, 0x01A94000, 0x200))
    # Extended MDSS interrupt after GPU registers, consumer, level, active high, exclusive.
    resources.insert(4, struct.pack("<BHBBI", 0x89, 6, 1, 1, 104))
    return b"".join(resources) + b"\x79\x00"

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc",default="cc")
    ap.add_argument("--iasl",default="iasl")
    ap.add_argument("--acpiexec",default="acpiexec")
    ap.add_argument("--report",type=Path,default=Path("display-uefi-tests.json"))
    args=ap.parse_args()
    env=os.environ.copy();env["ASAN_OPTIONS"]="detect_leaks=0"
    results=[]; logs=[]
    include=ROOT/"Silicon/Qualcomm/QcomPkg/Include"
    with tempfile.TemporaryDirectory() as temp:
        tmp=Path(temp)
        for name in ("ownership","scanout"):
            exe=tmp/name
            logs.append(run([args.cc,"-std=c11","-O1","-g","-Wall","-Wextra","-Werror",
                             "-fsanitize=address,undefined","-fno-omit-frame-pointer","-fno-pie","-no-pie",
                             "-I",TEST/"stubs","-I",include,TEST/(name+".c"),"-o",exe]))
            logs.append(run([exe],env=env));results.append({"test":name,"result":"PASS"})
        embedded=ROOT/"Platforms/Samsung/J250fPkg/J250fAcpiDxe/J250fDisplayAml.h"
        aml=bytes(int(v,16) for v in re.findall(r"0x([0-9A-Fa-f]{2})\b",embedded.read_text()))
        assert aml[:4]==b"SSDT" and struct.unpack_from("<I",aml,4)[0]==len(aml) and sum(aml)%256==0
        assert struct.unpack_from("<I", aml, 24)[0] == 5
        native=tmp/"J250fDisplay.aml";native.write_bytes(aml)
        fixture=tmp/"fixture"
        logs.append(run([args.iasl,"-we","-p",fixture,TEST/"status_fixture.asl"]))
        def execute(commands):
            output=run([args.acpiexec,"-di","-fv","0","-b",commands,native,fixture.with_suffix(".aml")])
            for line in output.splitlines():
                if ("ACPI Error:" in line or "ACPI Exception:" in line or "failed with status" in line) and "Outstanding cache allocations" not in line:
                    raise AssertionError(line)
            logs.append(output);return output
        initial=execute(r"evaluate \_SB.JDIS._CRS;evaluate \_SB.JDIS._HID;evaluate \_SB.JDIS._CCA;evaluate \_SB.JDIS._STA")
        body=value(initial,r"\_SB.JDIS._CRS")
        crs=b"".join(bytes.fromhex(m.group(1)) for m in re.finditer(r"\s[0-9A-Fa-f]{4}:\s*(.*?)\s*//",body))
        expect=expected_display_resources()
        assert crs==expect and aml.count(crs)==1
        assert 'HNBD0001' in value(initial,r"\_SB.JDIS._HID")
        assert int(re.search(r"\[Integer\]\s*=\s*([0-9A-Fa-f]+)",value(initial,r"\_SB.JDIS._CCA")).group(1),16)==0
        cases=[("empty",[0,0,0,0],0),("ready",[0x3144484A,1,128,0x17],15),
               ("monitor_pending",[0x3144484A,1,128,0x13],15),
               ("direct32",[0x3144484A,1,128,0x1F],15)]
        for field in range(3):
            words=[0x3144484A,1,128,0x17];words[field]+=1
            cases.append((f"bad_header_{field}",words,0))
        for bit in (1,2,16):
            cases.append((f"missing_flag_{bit}",[0x3144484A,1,128,0x17&~bit],0))
        for name,words,expected in cases:
            output=execute("evaluate \\TSTD "+" ".join(hex(w) for w in words)+r";evaluate \_SB.JDIS._STA")
            actual=int(re.search(r"\[Integer\]\s*=\s*([0-9A-Fa-f]+)",value(output,r"\_SB.JDIS._STA")).group(1),16)
            assert actual==expected,(name,actual,expected)
            results.append({"test":"acpi_"+name,"words":words,"result":"PASS","sta":actual})
        report={"result":"PASS","tests":results,"aml_bytes":len(aml),
                "aml_sha256":hashlib.sha256(aml).hexdigest(),"crs_hex":crs.hex(),
                "native_aml_unchanged":True,"simulated_mmio":True,"acpi_system_memory_simulated":True,
                "full_uefi_build":False,"hardware_tested":False}
    args.report.parent.mkdir(parents=True,exist_ok=True)
    args.report.write_text(json.dumps(report,indent=2)+"\n")
    args.report.with_suffix(".log").write_text("\n".join(logs))
    print(f"PASS: {len(results)} ownership, scanout and executed ACPI checks; no hardware tested")
    print(args.report)

if __name__=="__main__":main()
