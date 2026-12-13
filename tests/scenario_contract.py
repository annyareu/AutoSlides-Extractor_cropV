#!/usr/bin/env python3
"""Real packaged CLI scenario contract; synthetic sources only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from smartcopy_contract import fixture, frame_hashes, audio_hash

def run(args, expect=0):
    p = subprocess.run(list(map(str, args)), stdin=subprocess.DEVNULL,
                       capture_output=True, timeout=360)
    assert p.returncode == expect, (args, p.returncode, p.stdout[-8000:], p.stderr[-8000:])
    return [json.loads(x) for x in p.stdout.decode("utf-8").splitlines()]

def write(p, o):
    p.write_text(json.dumps(o), encoding="utf-8")
def read(p):
    return json.loads(Path(p).read_text(encoding="utf-8"))
def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, required=True)
    exe = parser.parse_args().exe.resolve()
    with tempfile.TemporaryDirectory(prefix="ASE-scenario-") as tmp:
        root=Path(tmp).resolve()
        src=fixture(root)
        original=sha(src)
        settings=root/"settings.ini"
        settings.write_text("",encoding="utf-8")
        os.environ["ASE_SETTINGS_FILE"]=str(settings)
        base=[exe,"--cli"]
        caps=run([*base,"--capabilities"])[-1]
        assert caps["scenarioVersion"]==1 and caps["automaticMotion"] and caps["ml"]
        assert caps["ffmpegVersion"] and caps["onnxVersion"]
        assert "CPUExecutionProvider" in caps["mlProviders"] and not caps["mlProviderQueryError"],caps
        if os.name=="nt":
            assert "cuda" in caps["compiledVideoDevices"] and "cuda" in caps["h264HardwareDevices"],caps
            assert "d3d11va" in caps["h264HardwareDevices"] and "dxva2" in caps["h264HardwareDevices"],caps
        print("Compiled backends and actual ORT provider list:",caps["compiledVideoDevices"],caps["h264HardwareDevices"],caps["mlProviders"],flush=True)
        spec=root/"scenario.json"
        extract={"id":"slides","kind":"extract","args":["--video-decoder","CPU","--ssim-threshold","0.99"]}
        ml={"id":"ml","kind":"postprocess","input":"slides","args":["--ml-classify","--ml-execution-provider","CPU","--ml-not-slide-high","1","--ml-not-slide-low","1","--ml-maybe-slide-high","1","--ml-maybe-slide-low","1","--ml-delete-maybe-slides","false"]}
        hybrid={"id":"video","kind":"video","input":"ml","args":["--video-smart-copy","--video-auto-motion","--video-height","0","--video-audio","copy"]}
        pdf={"id":"pdf","kind":"pdf","input":"ml","args":[]}
        scenario={"version":1,"id":"contract","name":"Native scenario contract","steps":[extract,ml,hybrid,pdf]}
        write(spec,scenario)
        run([*base,"--validate-scenario",spec])
        bad=root/"bad.json"
        write(bad,{**scenario,"steps":[hybrid,extract]})
        assert run([*base,"--validate-scenario",bad],8)[-1]["event"]=="scenario_error"
        common=[*base,"--scenario",spec,"--video",src,"--output",root/"runs"]
        records=run(common)
        done=records[-1]
        assert done["event"]=="scenario_done" and done["status"] in ("completed","completed_with_warnings"),done
        report=Path(done["report"]); data=read(report)
        assert len(data["steps"])==4 and all(x["status"] in ("completed","completed_with_warnings") for x in data["steps"].values()),data
        assert any(e.get("event")=="ml_started" for e in data["steps"]["ml"]["events"])
        ml_done=next(e for e in data["steps"]["ml"]["events"] if e["event"]=="done")
        actual_slides=len(list(Path(data["outputs"]["ml"]).glob("*.jpg")))+len(list(Path(data["outputs"]["ml"]).glob("*.png")))
        assert ml_done["slideCount"]==actual_slides, (ml_done,actual_slides)
        video=Path(data["outputs"]["video"])
        motion=read(data["steps"]["video"]["outputs"][1]["path"])
        assert motion["reviewed"] is False and motion["provenance"]=="auto_conservative" and motion["scannedFrames"]==144,motion
        original_frames=frame_hashes(src); actual_frames=frame_hashes(video)
        wanted={t:h for t,h in original_frames.items() if 4<=t<8}
        assert all(actual_frames.get(t)==h for t,h in wanted.items()),"motion frames changed"
        assert audio_hash(src)==audio_hash(video)
        assert Path(data["outputs"]["pdf"]).read_bytes().startswith(b"%PDF-")
        assert sha(src)==original
        before=sha(video)
        resumed=run([*common,"--resume",report.parent])
        assert len([r for r in resumed if r.get("status")=="reused"])==4,resumed
        assert sha(video)==before
        saved_report=report.read_bytes()
        stamp=src.stat()
        with src.open("r+b") as f:
            f.seek(-1,2); b=f.read(1); f.seek(-1,2); f.write(bytes([b[0]^1]))
        os.utime(src,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
        assert run([*common,"--resume",report.parent],8)[-1]["event"]=="scenario_error"
        assert report.read_bytes()==saved_report, "rejected resume modified report"
        with src.open("r+b") as f:
            f.seek(-1,2); f.write(b)
        os.utime(src,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
        assert sha(src)==original
        fallback=dict(hybrid)
        fallback["input"]="slides"
        fallback["args"]=["--video-smart-copy","--video-height","0","--video-audio","copy"]
        fallback["fallback"]={"exitCodes":[6],"reasonCodes":["motion_map_missing"],"args":hybrid["args"]}
        write(spec,{**scenario,"steps":[extract,fallback]})
        fallback_events=run(common)
        assert any(e.get("event")=="scenario_retry_authorized" and e.get("reasonCode")=="motion_map_missing" for e in fallback_events)
        fallback_report=read(fallback_events[-1]["report"])
        assert fallback_report["status"]=="completed_with_warnings" and len(fallback_report["steps"]["video"]["attempts"])==2
        token=root/"cancel-now";token.touch()
        cancel=run([*common,"--cancel-file",token],130)[-1]
        assert cancel["status"]=="cancelled" and not cancel["outputs"],cancel
        print("Native scenarios: local ML, full decode, motion/audio/PDF, resume, changed-content rejection and cancellation passed",flush=True)

if __name__=="__main__":
    main()
