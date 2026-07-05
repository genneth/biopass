# molly IR unlock — handoff to almon

> Status: **VALIDATED** (2026-07-05 live-face run: eval 20/20 at median 1.07 s;
> posture 5/5; phone-screen replay correctly rejected 0/3 — details in the spec's
> Results addendum). Ready for almon to evaluate installation.
> Produced by the biopass workstream, 2026-07-05. Design + plan:
> `docs/superpowers/specs/2026-07-05-molly-ir-unlock-design.md`,
> `docs/superpowers/plans/2026-07-05-molly-ir-unlock.md`.
>
> **Update 2026-07-05 (packaging slice done):** almon chose a real RPM over raw
> artifacts, and it is built & reviewed —
> `~/rpmbuild/RPMS/x86_64/biopass-0^git20260705.a7bfa66-1.fc44.x86_64.rpm`
> (system onnxruntime 1.22.2 → the ORT-1.19-validated eval above must be re-run
> against the installed binaries before PAM wiring). Branch layout since the
> reorg: `molly-ir` = the validated feature series this handoff describes;
> **`molly-packaging`** (this worktree's checkout; `.worktrees/pr-108` dir name
> is historical) = molly-ir + CMake system-deps/install fixes + `packaging/fedora/`.
> Install story & gates: almon's `plans/2026-07-05-biopass-rpm-design.md`.

## What this is

IR-only face unlock for molly using the built-in Windows Hello 2D-IR camera
(`/dev/video2`, GREY 640×360, alternating flood torch). Liveness = validated
bright-dark-bright torch pulse + detected IR face (`pulse_only` mode; the neural
anti-spoof model is not used — it is RGB-trained and mis-scores IR).
Convenience-grade by design: defeats screen replay (screens emit no IR), not
printed photos.

## Artifacts (built in the `dev` toolbox; this worktree, branch `molly-packaging`)

- **Primary: the RPM** — `~/rpmbuild/RPMS/x86_64/biopass-0^git*.rpm`; installs
  `/usr/bin/biopass-helper`, `/usr/lib64/security/pam_biopass.so`,
  `/usr/share/biopass/models/*.onnx` (all four models).
  Rebuild: commit, then `toolbox run -c dev packaging/fedora/make-tarball.sh`, paste
  its `%global` lines into `packaging/fedora/biopass.spec`, then
  `toolbox run -c dev rpmbuild -ba packaging/fedora/biopass.spec`.
- Dev-tree binaries (for toolbox-side testing only): `auth/build/pam/biopass-helper`,
  `auth/build/pam/libbiopass_pam.so`; rebuild
  `toolbox run -c dev cmake --build auth/build -j8` (configured with `-DBUILD_TESTS=ON`).
  Note the dev tree predates the packaging changes' PAM-module rename (RPM ships
  `pam_biopass.so`); a fresh configure would also pick up system deps by default (AUTO).
- Models (git-lfs, already present): `auth/face/models/*.onnx`

## User-scope state (already in place; NOT host changes)

- Config: `~/.config/com.ticklab.biopass/config.yaml` — unified IR mode
  (`camera == ir_camera == /dev/video2`, `ir_antispoof_mode: pulse_only`,
  `ir_min_face_area_ratio: 0.03`, `recognition.threshold: 0.75`, RGB AI
  anti-spoof off). Model paths currently point into this worktree — **after the
  RPM is installed, switch them to `/usr/share/biopass/models/`**.
- Enrollment: `~/.local/share/com.ticklab.biopass/faces/ir_0..9.png` — 10 IR
  references (5-pose cycle at two distances). Reference diversity matters:
  10 varied refs took the eval from 12/20 to 20/20.

## Install story (almon's call — now designed & packaged; see almon's
## plans/2026-07-05-biopass-rpm-design.md for the authoritative staged plan)

1. **Test binary only** (zero risk): leave everything user-scope; run
   `toolbox run -c dev ./auth/build/pam/biopass-helper auth -u genneth -s test` to demo.
2. **Layer the RPM**: `rpm-ostree install ./biopass-*.rpm` + reboot; update user config
   model paths to `/usr/share/biopass/models/`; **re-run the eval gate** (ORT 1.19→1.22);
   then PAM for ONE low-risk service first — `auth sufficient pam_biopass.so` at the top
   of `/etc/pam.d/sudo` (bare module name works: the RPM installs into
   `/usr/lib64/security/`). Keep a root shell open while testing.
3. **gdm/login later**, only after sudo has been reliable for a while (needs SELinux
   work — xdm_t → v4l device policy).

The helper exec path baked into `pam.cc` is `/usr/bin/biopass-helper`, which is
exactly where the RPM installs it — no patching needed.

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
