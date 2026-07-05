# molly IR unlock — design

**Date:** 2026-07-05
**Status:** approved (approach + design sections approved in session; molly-only scope)
**Base:** branch `molly-ir`, forked from PR #108 (`feat/ir-liveness-model` @ `e37023b`)

## Goal

A working, reliable IR-camera face unlock on molly (Razer Blade 16, Luxvisions `30c9:00cb`
2D-IR Windows Hello module: `/dev/video2`, GREY 640×360, free-running alternating flood
torch). Convenience-grade by explicit decision — defeats screen replay, not printed
photos. Molly-only: upstream contribution is a later maybe; do not constrain the design
by upstream mergeability.

Non-goals: Tauri UI changes, config migration for other users' schemas, an IR-trained
anti-spoof neural model, PAM installation (owned by almon; this work ends at
helper-verified + handoff doc).

## Decisions (from brainstorm)

1. **Scope:** molly-only working unlock; upstream later/maybe.
2. **Liveness:** validated bright-dark-bright torch pulse + detected IR face. The neural
   anti-spoof model is NOT consulted on the IR path (RGB-trained model scores live IR
   faces real=0.002–0.45 — measured, unusable).
3. **End-to-end stops at:** repeated `biopass-helper auth` success on real hardware +
   `ALMON-HANDOFF.md`. No live PAM wiring in this workstream.
4. **Recognition:** IR-only. Enroll IR crops, authenticate against them. RGB camera
   unused for auth. (Measured: IR→IR cosine 0.92 same-pose / 0.73 pose-drift;
   IR→RGB 0.48–0.61 — cross-domain is a dead end; multi-pose IR enrollment required.)

## Design

### 1. Config surface

- Molly config: `methods.face.camera: /dev/video2` AND
  `methods.face.anti_spoofing.ir_camera: /dev/video2`.
- **Unified IR mode rule:** when `camera == ir_camera` (string equality after both are
  set), FaceAuth opens ONE `V4L2Grey` session used for both liveness and recognition.
  No second stream is ever opened — correct for single-stream hardware in general.
- New mode value `ir_antispoof_mode: pulse_only` (alongside `balanced`/`strict`):
  IR leg passes iff pulse validated AND ≥1 usable IR face. Unknown strings already
  normalize to `balanced`, so the addition is backward compatible.
- `ir_min_face_area_ratio: 0.03` in molly config (existing knob, default untouched).

### 2. Illuminated-frame classification (replaces `kIlluminatedMeanMin = 35`)

Relative-to-dark-baseline with an absolute floor:

- Track the minimum frame mean observed in the current capture window (`dark_baseline`).
- A frame is **illuminated** iff `mean >= max(kIlluminatedAbsFloor, kIlluminatedDarkRatio * dark_baseline)`
  and the existing `max_val`/`stddev` conditions hold.
- Constants: `kIlluminatedAbsFloor = 12.0`, `kIlluminatedDarkRatio = 2.5`.
- Measured margins on molly: dark means 6–9, bright means 28–38 → ratio ≥ 3.1 with the
  floor comfortably below the dimmest observed bright frame (13.1) — wide margin both
  sides where the absolute 35 had none (it rejected every bright frame).
- Dark-frame classification (`isDarkPulseFrame`) and pulse validation
  (`validateIlluminationPulse`) are untouched — validated correct on hardware (~15/15
  rounds; swing 25–30, span 100–250 ms).
- Bootstrap note: until a dark frame is seen, `dark_baseline` is unset; classification
  then uses the absolute floor alone. The torch alternates every frame, so a dark frame
  arrives within ~2 frames.

### 3. Recognition on IR (unified capture)

- In unified IR mode, the recognition probe is the best usable IR face crop from the
  liveness frame window: highest detection confidence among illuminated frames passing
  the area-ratio gate — the same crops that establish presence.
- Flow: one session → frame loop (stats → classify → detect on illuminated frames) →
  pulse validation over the window → liveness verdict → recognition match on best crop.
- Matching unchanged: max over enrolled refs, threshold 0.8 (config-lowerable to ~0.75
  if the 20× eval shows flakiness with 5-pose enrollment).
- GREY→pseudo-RGB triplication at capture is already how the pipeline works; EdgeFace
  and yolov8n-face are measured-good on it (det conf 0.82–0.87).

### 4. Enrollment: `biopass-helper enroll-ir`

- New CLI subcommand: `enroll-ir --camera /dev/video2 --model <det.onnx> [--count 5]
  [--output-dir <faces dir>]` (output-dir defaults to the standard per-user faces dir).
- Opens the `V4L2Grey` session, reuses illuminated-frame + face-detection + area-ratio
  selection, prompts poses on stdout (straight/left/right/up/down), captures one crop
  per pose with a settle delay, writes `ir_0.png … ir_4.png`.
- Molly's faces dir holds only IR crops; stale RGB crops are removed (they would never
  match an IR probe; removal is cleanliness, not correctness).

### 5. Error handling

- Camera busy / lid closed / device missing → session open fails or frame window times
  out → existing `Unavailable`/`Retry` semantics preserved; password fallback unaffected.
- Torch not strobing (stream misconfigured, replay attack) → pulse validation fails →
  auth `Failure`. This is the anti-replay property, not a bug.
- No new states added to PAM-visible semantics.

### 6. Testing

- **Unit (no hardware):** relative classifier over synthetic `FrameStats` sequences
  (molly-like, dim-module-like, torch-off, bright-ambient cases); `pulse_only` policy
  truth table alongside the existing `antispoof_policy_test`.
- **Hardware, no user needed:** strobe classification sanity (stream frames, assert
  alternating classify); no-face negative: `auth` with nobody present must fail with
  0 usable faces, never crash or hang past timeouts; phone-screen replay must fail
  (screens emit no IR).
- **Hardware, user needed (queued):** `enroll-ir` with live poses; 20× `auth` eval →
  ≥90 % success, timing distribution reported; leaning-back posture variations.
- Eval script lives in the branch (`auth/test/eval-molly.sh` or similar).

### 7. Deliverables

- Branch `molly-ir` in `.worktrees/pr-108` (commits: spec, classifier, policy, unified
  capture, enroll-ir, tests, eval script).
- Built artifacts out of the `dev` toolbox: `biopass-helper`, `libbiopass_pam.so`.
- Molly config at `~/.config/com.ticklab.biopass/config.yaml`.
- `ALMON-HANDOFF.md`: what to install where, suggested PAM line, rollback story.

## Results addendum (2026-07-05, live validation on molly)

- **Enrollment:** 10 IR references (5-pose cycle × 2 distances) via `enroll-ir`; det conf
  0.82–0.84, area 0.065–0.072. Initial 5-ref near-identical-pose enrollment was
  insufficient (12/20 then 17/20) — reference diversity, not the threshold, was the
  main lever.
- **Recognition threshold:** 0.75 in molly config (spec-sanctioned fallback; observed
  genuine scores 0.70–0.81 vs same-day IR enrollment at 0.8 default).
- **Acceptance eval: 20/20 passed, min 1.04 s / median 1.07 s / max 1.17 s** — every
  run first-attempt. Posture variation (leaning back): 5/5 at identical timings.
- **Phone-screen replay: 0/3 authenticated** — every attempt died at
  `only 0 usable IR face(s)`; screens emit no IR, as designed. Printed-photo attack
  remains out of scope (convenience-grade).
- Intermittent secondary failure mode observed pre-tuning: "usable IR face frames did
  not bracket a valid dark pulse frame" (~2/12 windows). Vanished from results at
  first-attempt success rates; worth revisiting only if reliability regresses.

## Risks

- Based on unmerged PR #108; upstream drift means rebase work if we later upstream. Accepted.
- Recognition threshold 0.8 may be tight even with 5-pose enrollment (RGB baseline
  showed 0.63–0.81 same-day drift). Mitigation: eval run decides; molly config can set
  0.75 without code change.
- Single enrolled user (genneth); false-accept surface unmeasurable locally. Accepted
  for convenience-grade.
