# ASE 2.2.3: local scenarios and verification

All commands use the same portable executable. No cloud model is used. Use a disposable copy for experiments; the standard stages read the source and publish unique results.

## Agent procedure

1. Run `AutoSlidesExtractor.exe --cli --capabilities`. Read the JSON event, not an assumed list of supported accelerators.
2. Run `AutoSlidesExtractor.exe --cli --scenario-profile local-ml-smart --video "C:\VIDEO\lecture.mp4" --output "C:\VIDEO\results"`.
3. Read the actual `scenario_done.report` and every step status. A failed, cancelled or skipped step is not success. Inspect actual paths, SHA256 and per-step stdout/stderr. Never fabricate a path or mark an automatic motion map reviewed.
4. To resume, repeat the same arguments plus `--resume "actual ASE-run directory"`. Changed source, binary, scenario, settings, ROI or declared model/map files reject reuse. Previously completed artifacts are checked by hashes.
5. For cancellation, create the exact file shown by `scenario_start.cancelFile` (or use GUI Cancel). Do not terminate an unrelated process or delete the source.
6. If a hardware probe fails, use CPU or enable the explicit fallback; a provider name in capabilities is not proof of device availability.

## Custom JSON format (version 1)

```json
{
  "version": 1,
  "id": "my-slides",
  "name": "Extract and make PDF",
  "steps": [
    {"id":"extract","kind":"extract","args":["--video-decoder","CPU"]},
    {"id":"pdf","kind":"pdf","input":"extract","args":[]}
  ]
}
```

Validate: `--cli --validate-scenario profile.json`. Run with `--cli --scenario profile.json --video SOURCE --output DIR`. Available kinds: extract, postprocess, video, pdf, external. The latter requires a user-authorized absolute executable path, a separate args array, expected outputs with relative paths and type (file, json, pdf, video, slides), and `--allow-external`. External programs are not sandboxed. Never approve an untrusted executable. Each step runs in order, and steps consuming slides specify a previous slide-producing step. GUI: select video, open Scenarios, choose/edit a profile, Save as new, Run, Resume, Cancel or Open report.

An explicit fallback can specify `{"exitCodes":[6],"reasonCodes":["motion_map_missing"],"args":[...]}` inside a step. Only one alternative attempt, only if exit code and stable reason code both match. `optional:true` permits skip; dependencies without artifacts do not execute. `timeoutSec` sets the limit (1–86400). Step directories and previous results remain intact.

Smart Copy automatic mode (`--video-smart-copy --video-auto-motion --video-height 0 --video-audio copy`) decodes all frames on CPU, compares held slides, and retains uncertain GOPs. It saves an unreviewed map; manual review remains separate. It may keep more motion than a human would. Never confuse automatic map coverage with semantic recognition accuracy.

One-click check: run START_ASE_check_v5.cmd with no arguments for the default local video or supply -Exe, -Video, -Output. It checks capabilities, a full CPU/local ML scenario, explicit CUDA with fallback disabled, source hash and logs. A missing GPU is not a CPU failure. The CI contract uses synthetic videos and never a private source.
