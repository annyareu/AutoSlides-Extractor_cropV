# ASE 2.2.3: settings and local scenarios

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

No diagnostic scripts are required for normal use. Generic regression tests run before the packages are published.

## Settings

Windows portable packages include portable.mode; settings.ini always stays next to the executable. No permission failure redirects it to AppData. The Windows installer excludes portable.mode and writes installed.mode; that mode uses the Qt per-user AppConfigLocation. Unmarked Windows executables default to portable. For an older installation with settings in AppData, use the installer or Import INI to preserve the old settings. ASE_SETTINGS_FILE explicitly selects a settings file for scenario children and diagnostic runs. No user preferences are loaded from the registry.

Use Settings to edit the normal controls, Apply to save, Open INI to open the actual file in the Windows-associated editor, Reload INI to apply saved manual edits (discarding unsaved dialog edits), or Import/Export INI for backups. The current path is selectable for copying. Ordinary settings and exclusions changed externally are not overwritten by an outdated in-memory configuration; reload first. Separate PDF/video export options are saved in their own INI groups.

## Compiled and real GPU capabilities

`--cli --capabilities` lists the FFmpeg version, compiled device types, H.264 hardware configurations, ONNX Runtime version and provider list. This is separate from the selectable backend names. Windows x64 builds compile FFmpeg NVDEC through the pinned vcpkg nvcodec feature; the NVIDIA driver is loaded dynamically, without redistributing the CUDA toolkit. The standard ONNX package is CPU-only. GPU ML needs an appropriate separate ONNX Runtime provider and its compatible runtime libraries. PyTorch, Node.js and external FFmpeg executables are not dependencies of the desktop ASE program. A strict decode/inference without CPU fallback is the runtime check; a missing backend is not evidence that the whole GPU is broken.
