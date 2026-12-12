#!/usr/bin/env python3
"""Exercise actual native recovery after deliberately damaged H.264 IDR."""
import argparse
import hashlib
import json
from pathlib import Path
import tempfile
from smartcopy_contract import fixture, probe, run, frame_hashes, audio_hash

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--exe",required=True,type=Path)
    exe=parser.parse_args().exe.resolve()
    with tempfile.TemporaryDirectory(prefix="ASE-recovery-") as tmp:
        root=Path(tmp).resolve()
        src=fixture(root)
        original=hashlib.sha256(src.read_bytes()).hexdigest()
        packet=next(p for p in probe(src,"-select_streams","v:0","-show_packets")["packets"]
                    if "K" in p["flags"] and abs(float(p["pts_time"])-6)<0.001)
        data=bytearray(src.read_bytes())
        pos=int(packet["pos"])
        data[pos:pos+4]=b"\x7f\xff\xff\xff"
        bad=root/"damaged.mp4";bad.write_bytes(data)
        before=hashlib.sha256(bad.read_bytes()).hexdigest()
        out=root/"out"
        p=run([exe,"--cli","--json","--video",bad,"--output",out,
               "--video-decoder","CPU","--write-timeline","--ssim-threshold","0.99",
               "--export-video","--video-audio","copy","--video-height","0","--video-repeat","0"],timeout=180)
        events=[json.loads(l) for l in p.stdout.decode("utf-8").splitlines()]
        done=events[-1];assert done["event"]=="done" and done["status"]=="completed_with_warnings",events
        report=json.loads((Path(done["slidesDir"])/"decode-issues.json").read_text(encoding="utf-8"))
        intervals=report["intervals"]
        assert any(float(x["start"])<=6.01 and float(x["end"])>6 and x["recovered"] for x in intervals),report
        output=Path(next(e["path"] for e in events if e["event"]=="video_exported"))
        metadata=probe(output,"-show_streams","-show_format")
        assert abs(float(metadata["format"]["duration"])-12)<.05,metadata
        assert max(frame_hashes(output))>=8,"valid tail not exported"
        assert audio_hash(src)==audio_hash(output)
        assert hashlib.sha256(src.read_bytes()).hexdigest()==original
        assert hashlib.sha256(bad.read_bytes()).hexdigest()==before
        print("Native recovery: corrupt IDR, warning, marked interval, valid tail, audio and duration",flush=True)
if __name__=="__main__":
    main()
