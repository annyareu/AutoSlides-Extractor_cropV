#!/usr/bin/env python3
"""Real Smart Copy regression for a screen recording switching its SPS at IDRs."""
import argparse
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import tempfile
from smartcopy_contract import fixture, probe, run, frame_hashes, audio_hash, write_json

def switch_level(source):
    packets = probe(source, "-select_streams", "v:0", "-show_packets")["packets"]
    data = bytearray(source.read_bytes())
    changed = 0
    original = set()
    for packet in packets:
        if "K" not in packet["flags"]:
            continue
        i = int(packet["pos"])
        end = i + int(packet["size"])
        types = []
        while i < end:
            n = int.from_bytes(data[i:i+4], "big")
            assert 0 < n <= end-i-4
            at = i+4
            t = data[at]&31
            types.append(t)
            if t == 7:
                original.add(data[at+3])
                if Fraction(packet["pts_time"]) >= 4:
                    data[at+3] = 40 if data[at+3] != 40 else 41
                    changed += 1
            i = at+n
        assert 5 in types and 7 in types and 8 in types, types
    assert len(original) == 1 and changed >= 2
    source.write_bytes(data)
    print(f"Fixture: {changed} IDRs carry the changed SPS level", flush=True)

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, required=True)
    exe = parser.parse_args().exe.resolve()
    with tempfile.TemporaryDirectory(prefix="ASE-avc-switch-") as tmp:
        root = Path(tmp).resolve()
        source = fixture(root, repeat_headers=True)
        switch_level(source)
        before = hashlib.sha256(source.read_bytes()).hexdigest()
        original = frame_hashes(source)
        assert len(original) == 144
        roi = {"version":2,"referenceWidth":320,"referenceHeight":180,"includes":[[0,0,320,180]],"exclusions":[]}
        motion = {"version":1,"source":{"path":source.resolve().as_posix(),"size":source.stat().st_size,
                  "mtimeMs":source.stat().st_mtime_ns//1000000,"durationUs":12000000},
                  "analysisRegions":roi,"reviewed":True,
                  "intervals":[{"startUs":4000000,"endUs":8000000}]}
        motion_path = root/"motion.json"
        write_json(motion_path,motion)
        roi_path = root/"roi.json"
        write_json(roi_path,roi)
        common=[exe,"--cli","--json","--video",source,"--video-decoder","CPU",
                "--write-timeline","--ssim-threshold","0.99","--analysis-regions",roi_path,
                "--export-video","--video-smart-copy","--video-height","0","--video-audio","copy","--video-repeat","0"]
        for label,options in (("reviewed",["--motion-map",motion_path]),("automatic",["--video-auto-motion"])):
            result=run([*common,"--output",root/label,*options],timeout=240)
            events=[json.loads(line) for line in result.stdout.decode("utf-8").splitlines()]
            event=next(e for e in events if e["event"]=="video_exported")
            output=Path(event["path"])
            actual=frame_hashes(output)
            expected={t:h for t,h in original.items() if 4<=t<8}
            assert len(expected)==48 and all(actual.get(t)==h for t,h in expected.items()), label
            assert audio_hash(source)==audio_hash(output),label
            assert event["durationSeconds"]==12 and hashlib.sha256(source.read_bytes()).hexdigest()==before
            if label=="reviewed":
                assert 48<len(actual)<144, "Regression must exercise both original and newly encoded frames"
            else:
                amap=json.loads(Path(event["motionMap"]).read_text(encoding="utf-8"))
                assert amap["scannedFrames"]==144
            print(f"{label}: all {len(expected)} copied motion frames, source hash, duration and audio verified",flush=True)
if __name__=="__main__":
    main()
