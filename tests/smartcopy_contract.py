#!/usr/bin/env python3
"""Exercise the actual packaged ASE binary, not a surrogate renderer."""
import argparse
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


def run(args, timeout=120, expect=0):
    p = subprocess.run([str(x) for x in args], capture_output=True,
                       stdin=subprocess.DEVNULL, timeout=timeout)
    if expect is not None and p.returncode != expect:
        raise AssertionError(f"{args}: exit {p.returncode}, expected {expect}\n"
                             f"{p.stdout[-8000:]!r}\n{p.stderr[-8000:]!r}")
    return p


def ffmpeg(*args):
    return run(["ffmpeg", "-nostdin", "-v", "error", "-xerror", *args]).stdout


def probe(path, *args):
    return json.loads(run(["ffprobe", "-v", "error", *args, "-of", "json", path]).stdout)


def frame_hashes(path):
    raw = ffmpeg("-i", path, "-map", "0:v:0", "-an", "-fps_mode", "passthrough",
                 "-enc_time_base", "demux", "-c:v", "rawvideo", "-pix_fmt", "yuv420p",
                 "-threads", "1", "-f", "framehash", "-hash", "sha256", "-")
    tb = None
    frames = {}
    for line in raw.decode("ascii").splitlines():
        if line.startswith("#tb 0:"):
            tb = Fraction(line.split(":", 1)[1].strip())
        elif line and not line.startswith("#"):
            stream, dts, pts, duration, size, digest = (v.strip() for v in line.split(","))
            assert tb is not None
            t = int(pts) * tb
            assert t not in frames, ("duplicate PTS", t)
            frames[t] = digest
    return frames


def audio_hash(path):
    raw = ffmpeg("-i", path, "-map", "0:a:0", "-c:a", "pcm_s16le", "-f", "s16le", "-")
    a = probe(path, "-select_streams", "a:0", "-show_packets", "-show_streams", "-show_data_hash", "sha256")
    print("Audio diagnostics", path.name, len(raw), hashlib.sha256(raw).hexdigest(),
          "stream", a["streams"][0].get("duration_ts"), a["streams"][0].get("start_pts"),
          "first", a["packets"][0], "last", a["packets"][-1], flush=True)
    return hashlib.sha256(raw).hexdigest()


def fixture(root, repeat_headers=False):
    source = root / "mixed.mp4"
    ffmpeg("-f", "lavfi", "-i",
           "color=red:s=320x180:r=12:d=4[a];testsrc2=s=320x180:r=12:d=4[b];"
           "color=white:s=320x180:r=12:d=4[c];[a][b][c]concat=n=3:v=1:a=0,drawbox=x=30:y=30:w=20:h=20:color=white:t=fill:enable='between(t,1.15,1.35)'",
           "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=12",
           "-c:v", "libx264", "-preset", "medium", "-profile:v", "high",
           "-pix_fmt", "yuv420p", "-bf", "2", "-g", "12", "-keyint_min", "12",
           "-sc_threshold", "0", "-x264-params", "open-gop=0:repeat-headers=1" if repeat_headers else "open-gop=0",
           "-video_track_timescale", "12000", "-c:a", "aac", "-b:a", "96k",
           "-movflags", "+faststart", source)
    return source


def write_json(path, value):
    path.write_text(json.dumps(value), encoding="utf-8")


def check_last_sample_clock(root, source, motion, common, export):
    # Introduce 1 ms of PTS drift in the last GOP. DTS, sample durations
    # and AAC stay unchanged. The final GOP becomes sparse stills on export.
    shifted = root / "drift.mp4"
    ffmpeg("-i", source, "-map", "0", "-c", "copy", "-bsf:v",
           r"setts=pts=PTS+if(gte(PTS\,132000)\,12\,0):dts=DTS:duration=DURATION",
           "-movie_timescale", "12000", "-video_track_timescale", "12000",
           "-use_editlist", "1", shifted)
    src = probe(shifted, "-select_streams", "v:0", "-show_streams", "-show_packets")
    packets = src["packets"]
    assert src["streams"][0]["duration_ts"] == 144000
    assert max(p["pts"] for p in packets) == 143012
    assert packets[-1]["dts"] - packets[0]["dts"] + packets[-1]["duration"] == 144000
    marks = root / "drift.motion-intervals.json"
    write_json(marks, {**motion, "source": {**motion["source"],
               "path": shifted.resolve().as_posix(), "size": shifted.stat().st_size,
               "mtimeMs": shifted.stat().st_mtime_ns // 1000000}})
    args = [shifted if x == source else x for x in common]
    opts = [marks if x == root / "motion-intervals.json" else x for x in export]
    result = run([*args, "--output", root / "drift-check", *opts])
    events = [json.loads(line) for line in result.stdout.decode("utf-8").splitlines()]
    output = Path(next(e["path"] for e in events if e["event"] == "video_exported"))
    got = probe(output, "-select_streams", "v:0", "-show_streams", "-show_packets")
    assert got["streams"][0]["codec_tag_string"] == "avc3"
    assert got["streams"][0]["duration_ts"] == 144000
    assert got["packets"][-1]["pts"] == 143012
    assert audio_hash(shifted) == audio_hash(output)
    print("B-frame tail: 1 ms presentation drift preserves the 12 s decode clock.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    args = parser.parse_args()
    exe = args.exe.absolute()
    assert exe.is_file(), exe
    with tempfile.TemporaryDirectory(prefix="ASE-smartcopy-") as tmp:
        root = Path(tmp).resolve()
        source = fixture(root)
        source_digest = hashlib.sha256(source.read_bytes()).hexdigest()
        src = probe(source, "-show_streams", "-show_format")
        video = next(s for s in src["streams"] if s["codec_type"] == "video")
        assert video["has_b_frames"] > 0 and video["codec_tag_string"] == "avc1", video
        duration = int(video["duration_ts"]) * Fraction(video["time_base"])
        assert duration == 12, duration
        roi = {"version": 2, "referenceWidth": 320, "referenceHeight": 180,
               "includes": [[0, 0, 300, 180]], "exclusions": [[300, 0, 20, 180]]}
        roi_path = root / "analysis-regions.json"
        write_json(roi_path, roi)
        motion = {"version": 1,
                  "source": {"path": source.resolve().as_posix(), "size": source.stat().st_size,
                             "mtimeMs": source.stat().st_mtime_ns // 1000000,
                             "durationUs": int(duration * 1000000)},
                  "analysisRegions": roi, "reviewed": True,
                  "intervals": [{"startUs": 4000000, "endUs": 8000000}]}
        motion_path = root / "motion-intervals.json"
        write_json(motion_path, motion)
        common = [exe, "--cli", "--json", "--video", source,
                  "--ssim-threshold", "0.99", "--enable-downsampling", "true",
                  "--downsample-width", "160", "--downsample-height", "90",
                  "--analysis-regions", roi_path, "--write-timeline"]
        out = root / "out"
        out.mkdir()
        occupied = out / "mixed.mp4"
        occupied.write_bytes(b"existing result, do not overwrite")
        export = ["--export-video", "--video-smart-copy", "--motion-map", motion_path,
                  "--video-height", "0", "--video-audio", "copy", "--video-repeat", "0"]
        result = run([*common, "--output", out, *export])
        events = [json.loads(line) for line in result.stdout.decode("utf-8").splitlines()]
        exported = [e for e in events if e["event"] == "video_exported"]
        assert len(exported) == 1 and any(e["event"] == "done" for e in events), events
        output = Path(exported[0]["path"])
        assert output.is_file() and output != occupied, output
        assert occupied.read_bytes() == b"existing result, do not overwrite"
        assert hashlib.sha256(source.read_bytes()).hexdigest() == source_digest
        assert not list(out.glob(".ase-export-*")), "staging directory leaked"
        assert exported[0]["bytes"] == output.stat().st_size
        assert any(e.get("event") == "video_progress" and e.get("percent") == 100 for e in events)
        slide_dirs = [p for p in out.iterdir() if p.is_dir() and (p / "timeline.json").is_file()]
        assert len(slide_dirs) == 1, slide_dirs
        saved = json.loads((slide_dirs[0] / "analysis-regions.json").read_text(encoding="utf-8"))
        assert saved == roi, (saved, roi)
        got = next(s for s in probe(output, "-show_streams")["streams"] if s["codec_type"] == "video")
        assert got["codec_tag_string"] == "avc3", got
        assert (got["width"], got["height"]) == (320, 180), got
        assert int(got["duration_ts"]) * Fraction(got["time_base"]) == duration, got
        original_frames, output_frames = frame_hashes(source), frame_hashes(output)
        expected = {t: h for t, h in original_frames.items() if 4 <= t < 8}
        actual = {t: h for t, h in output_frames.items() if 4 <= t < 8}
        assert len(expected) == 48 and actual == expected, "Copied motion differs in PTS or decoded pixels"
        assert 48 < len(output_frames) < len(original_frames), (len(output_frames), len(original_frames))
        assert audio_hash(source) == audio_hash(output), "Decoded audio differs"
        print(f"Native Smart Copy: {len(original_frames)} -> {len(output_frames)} frames, "
              "48 original motion frames pixel-identical, duration and decoded audio identical.", flush=True)

        check_last_sample_clock(root, source, motion, common, export)

        automatic = run([*common, "--output", root / "automatic", "--export-video",
                         "--video-smart-copy", "--video-auto-motion", "--video-height", "0",
                         "--video-audio", "copy", "--video-repeat", "0"])
        ae = next(json.loads(l) for l in automatic.stdout.decode("utf-8").splitlines()
                  if json.loads(l)["event"] == "video_exported")
        amap = json.loads(Path(ae["motionMap"]).read_text(encoding="utf-8"))
        assert amap["reviewed"] is False and amap["provenance"] == "auto_conservative"
        assert amap["scannedFrames"] == len(original_frames)
        auto_frames = frame_hashes(Path(ae["path"]))
        short = {t:h for t,h in original_frames.items() if Fraction(115,100)<=t<=Fraction(135,100)}
        assert short and all(auto_frames.get(t)==h for t,h in short.items()), "Short event lost"
        assert all(auto_frames.get(t)==h for t,h in expected.items()), "Automatic motion lost"
        assert audio_hash(source) == audio_hash(Path(ae["path"]))
        print("Automatic independent scan: short event + motion pixels, full coverage, unreviewed provenance",flush=True)

        # Static Video used to truncate the source when --output was its parent.
        # This is a disposable fixture, never a user's only copy.
        static = run([*common, "--output", root, "--export-video",
                      "--video-audio", "copy", "--video-height", "0", "--video-repeat", "0"])
        static_events = [json.loads(line) for line in static.stdout.decode("utf-8").splitlines()]
        static_export = [e for e in static_events if e["event"] == "video_exported"]
        assert len(static_export) == 1, static_events
        static_path = Path(static_export[0]["path"])
        assert static_path.is_file() and static_path != source, static_path
        assert static_export[0]["bytes"] == static_path.stat().st_size
        assert hashlib.sha256(source.read_bytes()).hexdigest() == source_digest
        assert occupied.read_bytes() == b"existing result, do not overwrite"
        assert audio_hash(source) == audio_hash(static_path), "Static Video copy audio differs"
        assert frame_hashes(static_path), "Static Video cannot be decoded"
        assert not list(root.glob(".ase-export-*")), "staging directory leaked"
        print("Static Video: same-directory collision preserves source and emits actual output path.", flush=True)

        # A map that has not been reviewed must never authorize the export.
        motion["reviewed"] = False
        write_json(motion_path, motion)
        failed_out = root / "unreviewed"
        bad = run([*common, "--output", failed_out, *export], expect=None)
        assert bad.returncode != 0 and not list(failed_out.rglob("*.mp4")), bad.stdout
        assert b"unreviewed" in bad.stderr.lower(), bad.stderr
        # A typo in the explicit mask path must not silently turn the mask off.
        missing = root / "missing.json"
        bad_args = [missing if x == roi_path else x for x in common]
        missing_out = root / "missing-mask"
        bad = run([*bad_args, "--output", missing_out], expect=None)
        assert bad.returncode != 0 and not list(missing_out.rglob("*.jpg")), bad.stdout
        print("Native rejection tests: unreviewed motion map and missing explicit mask.", flush=True)


if __name__ == "__main__":
    main()
