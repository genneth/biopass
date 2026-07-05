# molly IR unlock — handoff to almon

> Status: **VALIDATED** (2026-07-05 live-face run: eval 20/20 at median 1.07 s;
> posture 5/5; phone-screen replay correctly rejected 0/3 — details in the spec's
> Results addendum). Ready for almon to evaluate installation.
> Produced by the biopass workstream, 2026-07-05. Design + plan:
> `docs/superpowers/specs/2026-07-05-molly-ir-unlock-design.md`,
> `docs/superpowers/plans/2026-07-05-molly-ir-unlock.md`.

## What this is

IR-only face unlock for molly using the built-in Windows Hello 2D-IR camera
(`/dev/video2`, GREY 640×360, alternating flood torch). Liveness = validated
bright-dark-bright torch pulse + detected IR face (`pulse_only` mode; the neural
anti-spoof model is not used — it is RGB-trained and mis-scores IR).
Convenience-grade by design: defeats screen replay (screens emit no IR), not
printed photos.

## Artifacts (built in the `dev` toolbox, branch `molly-ir` of this worktree)

- `auth/build/pam/biopass-helper` — CLI helper (enrollment + auth; the PAM module execs this)
- `auth/build/pam/libbiopass_pam.so` — PAM module (thin wrapper around the helper)
- Models (git-lfs, already present): `auth/face/models/{yolov8n-face,edgeface_s_gamma_05}.onnx`

Rebuild: `toolbox run -c dev cmake --build auth/build -j8` (configured with `-DBUILD_TESTS=ON`).

## User-scope state (already in place; NOT host changes)

- Config: `~/.config/com.ticklab.biopass/config.yaml` — unified IR mode
  (`camera == ir_camera == /dev/video2`, `ir_antispoof_mode: pulse_only`,
  `ir_min_face_area_ratio: 0.03`, `recognition.threshold: 0.75`, RGB AI
  anti-spoof off). Model paths point into this worktree — **if artifacts move
  to /usr, update these paths**.
- Enrollment: `~/.local/share/com.ticklab.biopass/faces/ir_0..9.png` — 10 IR
  references (5-pose cycle at two distances). Reference diversity matters:
  10 varied refs took the eval from 12/20 to 20/20.

## Install story (almon's call, in order of increasing risk)

1. **Test binary only** (zero risk): leave everything user-scope; run
   `toolbox run -c dev ./auth/build/pam/biopass-helper auth -u genneth -s test` to demo.
2. **PAM for a low-risk service first**: copy `libbiopass_pam.so` to the host
   (e.g. `/usr/local/lib/security/`), add to ONE service, e.g. `/etc/pam.d/sudo`:
   `auth sufficient /usr/local/lib/security/libbiopass_pam.so`
   ABOVE the existing auth lines (`sufficient` = fall through to password on failure).
   Keep a root shell open while testing. Note `/etc/pam.d/sudo` may be
   rpm-ostree-managed — almon knows the right layering approach for this host.
3. **gdm/login later**, only after sudo has been reliable for a while.

The helper also needs to be reachable by the PAM module (it execs
`biopass-helper`; check the exec path baked into `pam.cc` before installing —
install helper to `/usr/bin/biopass-helper` or patch the path).

## Rollback

Remove the PAM line; optionally delete the copied `.so`/binary. User-scope state
(`~/.config/com.ticklab.biopass`, `~/.local/share/com.ticklab.biopass`) is inert
without the PAM line and can be deleted any time.

## What was verified on hardware (2026-07-05, no user present)

- Unified single-stream capture works: one V4L2 GREY session, no RGB session opened.
- Relative illumination classifier: bright/dark frames (mean 60 vs 0.97 with empty
  chair; 28–38 vs 6–9 with a person, measured earlier) classify correctly.
- pulse_only mode active: model scoring disabled at debug level, policy reports
  `mode=pulse_only`.
- No-face auth fails cleanly: `0 usable IR face(s)` → exit 1 in ~4.4 s; no crash,
  password fallback semantics preserved.
- `enroll-ir` with no face: prompts, times out per pose after 8 s, exit 1.
- Unit tests: 3/3 suites pass (policy truth table incl. pulse_only; relative
  classifier vs measured molly stats; config).

## Outstanding (Task 7 — needs genneth at the camera)

1. `rm -f ~/.local/share/com.ticklab.biopass/faces/face_*.png` (stale RGB crops)
2. `toolbox run -c dev ./auth/build/pam/biopass-helper enroll-ir -m auth/face/models/yolov8n-face.onnx`
3. `toolbox run -c dev ./auth/test/eval-molly.sh 20` — acceptance ≥ 18/20; if
   recognition-score misses, set `recognition.threshold: 0.75` in config and re-run.
4. Posture variation (5 runs leaning back) and phone-screen replay negative (3 runs).
5. Update this file's status line to "validated" with the numbers.
