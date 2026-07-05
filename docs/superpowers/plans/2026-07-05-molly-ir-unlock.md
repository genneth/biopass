# molly IR Unlock Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** IR-only face unlock on molly: enroll IR crops, authenticate against them with pulse+presence liveness, no neural anti-spoof model on the IR path.

**Architecture:** Thin patch series on branch `molly-ir` (based on PR #108). A relative illuminated-frame classifier replaces the absolute brightness gate; a new `pulse_only` policy mode makes validated-pulse + detected-face satisfy liveness; when `camera == ir_camera` FaceAuth runs one V4L2Grey session whose frame window feeds both liveness and the recognition probe; a new `enroll-ir` helper subcommand captures multi-pose IR references.

**Tech Stack:** C++17, CMake, ONNX Runtime (vendored), spdlog, CLI11. Plain-assert unit tests via ctest (no gtest).

## Global Constraints

- Working directory: `/var/home/genneth/biopass/.worktrees/pr-108`, branch `molly-ir`.
- ALL builds/tests/git-commits run through the `dev` toolbox: `toolbox run -c dev <cmd>` (host git lacks git-lfs; host has no compiler).
- Build: `toolbox run -c dev cmake --build auth/build -j8` (already configured with `-DBUILD_TESTS=ON`).
- Tests: `toolbox run -c dev bash -c 'cd auth/build && ctest --output-on-failure'`.
- Commit as: `git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit …`.
- NEVER install the PAM module or touch `/etc/pam.d` — testing is `biopass-helper` CLI only.
- The user is AWAY: no live face available. Tasks 1–6 run now; Task 7 is queued for the user's return. Hardware steps that need no face (no-face negative auth, strobe classification) are fine to run.
- Camera facts (measured): `/dev/video2` GREY 640×360, torch strobes bright/dark per frame; dark frame means 6–9, bright 28–38, bright max 255, bright stddev 41–50.

---

### Task 1: `pulse_only` policy mode

**Files:**
- Modify: `auth/core/antispoof_policy.h`
- Test: `auth/test/unit/antispoof_policy_test.cc`

**Interfaces:**
- Produces: `IrAntispoofMode::PulseOnly` enum value; `parseIrAntispoofMode("pulse_only")` → `PulseOnly`; `normalizeIrAntispoofMode("pulse_only")` → `"pulse_only"`; `evaluateAntiSpoofPolicy(PulseOnly, …)` — IR leg passes on `ir_presence_confirmed` alone (presence already implies validated pulse upstream). Tasks 3–4 consume `parseIrAntispoofMode`.

- [ ] **Step 1: Write the failing tests** — in `antispoof_policy_test.cc`:
  - In `testModeParsing()` add:
    ```cpp
    expect(biopass::parseIrAntispoofMode("pulse_only") == IrAntispoofMode::PulseOnly,
           "pulse_only parses as PulseOnly");
    expect(biopass::normalizeIrAntispoofMode("pulse_only") == "pulse_only",
           "pulse_only normalizes to itself");
    ```
  - Update the local oracle `expectedPolicy()` to model the new mode (insert before the Strict branch):
    ```cpp
    if (mode == biopass::IrAntispoofMode::PulseOnly) {
      // presence (which upstream only confirms after pulse validation) suffices
      if (!ai_enabled && ir_enabled) return ir_presence_confirmed;   // replaces model requirement
      if (ai_enabled && ir_enabled) return ir_presence_confirmed;
    }
    ```
    NOTE: the existing `!ai_enabled && ir_enabled` early-return sits above — restructure the oracle so the PulseOnly checks run first:
    ```cpp
    bool expectedPolicy(biopass::IrAntispoofMode mode, bool ai_enabled, bool ai_passed,
                        bool ir_enabled, bool ir_presence_confirmed, bool ir_model_passed) {
      if (!ai_enabled && !ir_enabled) return true;
      if (ai_enabled && !ir_enabled) return ai_passed;
      if (mode == biopass::IrAntispoofMode::PulseOnly) return ir_presence_confirmed;
      if (!ai_enabled && ir_enabled) return ir_presence_confirmed && ir_model_passed;
      if (!ir_presence_confirmed) return false;
      if (mode == biopass::IrAntispoofMode::Strict) return ai_passed && ir_model_passed;
      return ai_passed || ir_model_passed;
    }
    ```
  - Wherever the test enumerates modes for the truth-table sweep (find the loop/array over `{Balanced, Strict}`), add `IrAntispoofMode::PulseOnly`.

- [ ] **Step 2: Run test to verify it fails**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 --target antispoof_policy_test 2>&1 | tail -3'`
  Expected: compile error `PulseOnly is not a member` — that is the failing state for an enum addition.

- [ ] **Step 3: Implement** — replace the corresponding parts of `auth/core/antispoof_policy.h`:
  ```cpp
  enum class IrAntispoofMode {
    Balanced,
    Strict,
    PulseOnly,
  };

  constexpr IrAntispoofMode parseIrAntispoofMode(std::string_view mode) {
    if (mode == "strict") return IrAntispoofMode::Strict;
    if (mode == "pulse_only") return IrAntispoofMode::PulseOnly;
    return IrAntispoofMode::Balanced;
  }

  inline std::string normalizeIrAntispoofMode(std::string_view mode) {
    switch (parseIrAntispoofMode(mode)) {
      case IrAntispoofMode::Strict:
        return "strict";
      case IrAntispoofMode::PulseOnly:
        return "pulse_only";
      case IrAntispoofMode::Balanced:
        break;
    }
    return "balanced";
  }

  constexpr bool evaluateAntiSpoofPolicy(IrAntispoofMode mode, bool ai_enabled, bool ai_passed,
                                         bool ir_enabled, bool ir_presence_confirmed,
                                         bool ir_model_passed) {
    if (ai_enabled && ir_enabled) {
      if (!ir_presence_confirmed) {
        return false;
      }
      if (mode == IrAntispoofMode::PulseOnly) {
        return true;  // presence is only confirmed after pulse validation upstream
      }
      return mode == IrAntispoofMode::Strict ? ai_passed && ir_model_passed
                                             : ai_passed || ir_model_passed;
    }
    if (ai_enabled) {
      return ai_passed;
    }
    if (ir_enabled) {
      return mode == IrAntispoofMode::PulseOnly ? ir_presence_confirmed
                                                : ir_presence_confirmed && ir_model_passed;
    }
    return true;
  }
  ```

- [ ] **Step 4: Run tests to verify they pass**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 --target antispoof_policy_test && cd auth/build && ctest -R antispoof_policy --output-on-failure'`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  toolbox run -c dev git add auth/core/antispoof_policy.h auth/test/unit/antispoof_policy_test.cc
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "feat(policy): add pulse_only IR anti-spoof mode"
  ```

---

### Task 2: Relative illuminated-frame classifier

**Files:**
- Modify: `auth/face/antispoofing/ir_liveness_analyzer.h`, `auth/face/antispoofing/ir_liveness_analyzer.cc`
- Test: `auth/test/unit/ir_liveness_analyzer_test.cc`

**Interfaces:**
- Produces (signature change): `bool isIlluminatedFrame(const FrameStats& stats, double dark_baseline_mean);` — `dark_baseline_mean` is the minimum non-empty frame mean observed so far INCLUDING the current frame. A frame whose own mean equals the baseline classifies dark/neutral (needs a darker reference first; the strobe supplies one within ~2 frames). `validateIlluminationPulse` keeps its signature (computes the baseline internally over its window). Task 3 and Task 5 consume the new 2-arg form.
- Constants: `kIlluminatedAbsFloorMean = 12.0`, `kIlluminatedDarkRatio = 2.5` (replace `kIlluminatedMeanMin = 35.0`). Existing `kIlluminatedMaxMin = 120` and `kIlluminatedStddevMin = 6.0` are kept.

- [ ] **Step 1: Write the failing tests** — add to `ir_liveness_analyzer_test.cc` (uses the file's `expect(bool, msg)` helper and `FrameStats` aggregate init; keep the existing tests, updating their `isIlluminatedFrame(stats)` call sites to `isIlluminatedFrame(stats, /*dark_baseline_mean=*/5.0)`):
  ```cpp
  void testRelativeIlluminationClassifier() {
    using biopass::ir_liveness::FrameStats;
    // molly bright frame vs measured dark baseline
    FrameStats molly_bright;
    molly_bright.empty = false; molly_bright.mean_val = 33.0; molly_bright.max_val = 255;
    molly_bright.stddev_val = 43.0;
    expect(isIlluminatedFrame(molly_bright, 8.0), "molly bright frame vs dark baseline 8");
    expect(!isIlluminatedFrame(molly_bright, 33.0),
           "a frame is not illuminated relative to itself (no dark reference yet)");
    // dim module: barely above floor, well above its darker baseline
    FrameStats dim_bright = molly_bright; dim_bright.mean_val = 14.0;
    expect(isIlluminatedFrame(dim_bright, 4.0), "dim module bright frame passes via ratio+floor");
    FrameStats below_floor = molly_bright; below_floor.mean_val = 11.0;
    expect(!isIlluminatedFrame(below_floor, 3.0), "below absolute floor never illuminated");
    // torch-off ambient (uniformly bright, baseline equals it) is not illuminated
    FrameStats ambient = molly_bright; ambient.mean_val = 100.0;
    expect(!isIlluminatedFrame(ambient, 100.0), "static ambient scene is not a torch frame");
  }

  void testMollyLikePulseSequencePasses() {
    using biopass::ir_liveness::FrameStats;
    auto bright = [] { FrameStats s; s.empty=false; s.mean_val=33.0; s.max_val=255;
                       s.stddev_val=43.0; s.tile_mean_stddev=38.0; s.tile_stddev_mean=11.0; return s; }();
    auto dark   = [] { FrameStats s; s.empty=false; s.mean_val=9.0;  s.max_val=37;
                       s.stddev_val=4.8;  s.tile_mean_stddev=4.0;  s.tile_stddev_mean=1.9;  return s; }();
    const std::vector<FrameStats> window = {bright, dark, bright};
    const auto result = validateIlluminationPulse(window);
    expect(result.passed, "measured molly bright-dark-bright window validates (was rejected by the absolute mean>=35 gate)");
    expect(result.illuminated_frame_count == 2, "both molly bright frames classify illuminated");
    expect(result.dark_frame_count == 1, "molly dark frame classifies dark");
  }
  ```
  Register both in `main()` next to the existing test invocations.

- [ ] **Step 2: Run to verify failure**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 --target ir_liveness_analyzer_test 2>&1 | tail -3'`
  Expected: compile error (2-arg `isIlluminatedFrame` does not exist yet).

- [ ] **Step 3: Implement** — in `ir_liveness_analyzer.cc`:
  - Replace `constexpr double kIlluminatedMeanMin = 35.0;` with:
    ```cpp
    // The flood torch lights the face, not the scene: absolute scene-mean gates are
    // hardware/distance-dependent (measured bright means 28–38 on molly, 13–18 at other
    // distances). Classify relative to the darkest frame seen in the window instead.
    constexpr double kIlluminatedAbsFloorMean = 12.0;
    constexpr double kIlluminatedDarkRatio = 2.5;
    ```
  - Replace `isIlluminatedFrame`:
    ```cpp
    bool isIlluminatedFrame(const FrameStats& stats, double dark_baseline_mean) {
      return !stats.empty && stats.mean_val >= kIlluminatedAbsFloorMean &&
             stats.mean_val >= kIlluminatedDarkRatio * dark_baseline_mean &&
             stats.max_val >= kIlluminatedMaxMin && stats.stddev_val >= kIlluminatedStddevMin;
    }
    ```
  - `classifyFrame` gains the baseline parameter and forwards it:
    ```cpp
    FrameKind classifyFrame(const FrameStats& stats, double dark_baseline_mean) {
      if (isIlluminatedFrame(stats, dark_baseline_mean)) return FrameKind::Illuminated;
      if (isDarkPulseFrame(stats)) return FrameKind::Dark;
      return FrameKind::Neutral;
    }
    ```
  - In `validateIlluminationPulse`, before the classification loop:
    ```cpp
    double dark_baseline_mean = std::numeric_limits<double>::max();
    for (const auto& frame : frames) {
      if (!frame.empty) dark_baseline_mean = std::min(dark_baseline_mean, frame.mean_val);
    }
    ```
    and call `classifyFrame(frames[i], dark_baseline_mean)`.
  - In `ir_liveness_analyzer.h`, change the declaration to
    `bool isIlluminatedFrame(const FrameStats& stats, double dark_baseline_mean);` with a
    comment stating the baseline semantics (min non-empty mean seen so far, including current frame).
  - NOTE: this temporarily breaks `ir_camera_as.cc` (two 1-arg call sites) — fix them in the same commit exactly as Task 3 Step 3 specifies (Task 3 folds the call-site fix in; if executing strictly task-by-task, make the minimal call-site fix here: thread a running `double dark_baseline_mean` updated after each `process_and_log_ir_frame` and pass it — the full code is in Task 3).

- [ ] **Step 4: Run tests**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 && cd auth/build && ctest --output-on-failure'`
  Expected: all tests PASS (full build so ir_camera_as.cc call sites are verified fixed).

- [ ] **Step 5: Commit**
  ```bash
  toolbox run -c dev git add auth/face/antispoofing/ir_liveness_analyzer.h auth/face/antispoofing/ir_liveness_analyzer.cc auth/face/antispoofing/ir_camera_as.cc auth/test/unit/ir_liveness_analyzer_test.cc
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "fix(ir): classify illuminated frames relative to dark baseline, not absolute mean"
  ```

---

### Task 3: IR capture loop — baseline tracking, best-face capture, optional model

**Files:**
- Modify: `auth/face/antispoofing/ir_camera_as.h`, `auth/face/antispoofing/ir_camera_as.cc`
- Modify: `auth/face/antispoofing/antispoof_check.h`, `auth/face/antispoofing/antispoof_check.cc`
- Modify: `auth/face/face_auth.cc` (model-caching guard only)

**Interfaces:**
- Consumes: `isIlluminatedFrame(stats, dark_baseline_mean)` from Task 2; `parseIrAntispoofMode`/`IrAntispoofMode::PulseOnly` from Task 1.
- Produces: `IRLivenessResult` gains `ImageRGB best_face; float best_face_conf = 0.0f;` (highest-confidence accepted crop). `checkAntispoofByIRCamera` tolerates `ir_as_model == nullptr` (skips model scoring, `model_passed=false`, debug-level log). `checkAntiSpoof` gains trailing out-param `IRLivenessResult* ir_result_out = nullptr`, filled when the IR task ran. Task 4 consumes both.

- [ ] **Step 1: Changes in `ir_camera_as.h`** — extend the struct:
  ```cpp
  struct IRLivenessResult {
    bool face_presence_confirmed = false;
    bool model_passed = false;
    // Highest-confidence accepted IR face crop; the recognition probe in unified IR mode.
    ImageRGB best_face;
    float best_face_conf = 0.0f;
  };
  ```

- [ ] **Step 2: Changes in `ir_camera_as.cc`** (`checkAntispoofByIRCamera`):
  - Replace the null-model early-return:
    ```cpp
    if (!ir_as_model) {
      spdlog::debug(
          "FaceAuth: IR liveness check — no anti-spoofing model provided "
          "(pulse_only mode); model scoring disabled");
    }
    ```
    (keep the `!ir_det_model` error return).
  - Add running baseline before the first capture: `double dark_baseline_mean = std::numeric_limits<double>::max();` and inside `process_and_log_ir_frame` after computing `stats` (it already captures by reference): `if (!stats.empty) dark_baseline_mean = std::min(dark_baseline_mean, stats.mean_val);` — also apply the same update after the direct `calculateFrameStats(ir_frame)` call in the warm-up path.
  - Both classification call sites become `ir_liveness::isIlluminatedFrame(ir_stats, dark_baseline_mean)` / `(stats, dark_baseline_mean)`.
  - In the accept branch (after `ir_faces.push_back(best_detection.image);`) track the best crop:
    ```cpp
    if (max_conf > best_face_conf) {
      best_face_conf = max_conf;
      best_face = best_detection.image;
    }
    ```
    with `ImageRGB best_face; float best_face_conf = 0.0f;` declared next to `ir_faces`.
  - Final success return becomes:
    ```cpp
    IRLivenessResult result;
    result.face_presence_confirmed = true;
    result.best_face = best_face;
    result.best_face_conf = best_face_conf;
    result.model_passed =
        ir_as_model ? checkAntispoofByIRCrops(ir_faces, ir_as_model, username, debug_enabled)
                    : false;
    return result;
    ```

- [ ] **Step 3: Changes in `antispoof_check.{h,cc}`**:
  - Header: append `IRLivenessResult* ir_result_out = nullptr` to `checkAntiSpoof` (include `ir_camera_as.h` for the type or forward-declare the struct — it is returned by value inside, so include the header).
  - In `checkAntiSpoof`: `const bool ir_model_required = parseIrAntispoofMode(face_config.anti_spoofing.ir_antispoof_mode) != IrAntispoofMode::PulseOnly;` — gate the anti-spoof-model existence check (`if (!ir_as_model && ir_model_required && (antispoof_model.empty() || …))`) and the lazy `temp_as` construction (`if (!as && ir_model_required) { temp_as = …; as = temp_as.get(); }`) so pulse_only neither requires nor loads the model.
  - The IR async lambda already produces `IRLivenessResult` (line ~155): store the whole struct in `AntiSpoofMethodResult` (add member `IRLivenessResult ir;`), and where `ir_presence_confirmed = result.ir_presence_confirmed;` is set, also `if (ir_result_out) *ir_result_out = result.ir;`.
- [ ] **Step 4: `face_auth.cc` model-caching guard** — line ~102, add the mode condition so pulse_only never loads the IR scorer:
  ```cpp
  const bool ir_model_wanted =
      parseIrAntispoofMode(face_config_.anti_spoofing.ir_antispoof_mode) !=
      IrAntispoofMode::PulseOnly;
  if (ir_enabled && ir_model_wanted && !ir_antispoof_ && as_model_exists) { … }
  ```
  (add `#include "antispoof_policy.h"` if not already present).

- [ ] **Step 5: Build + full test suite**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 && cd auth/build && ctest --output-on-failure'`
  Expected: builds clean, 3/3 test suites PASS. (This task's logic is IO-bound; its behavioral verification is the Task 6 no-face hardware run and the queued Task 7.)

- [ ] **Step 6: Commit**
  ```bash
  toolbox run -c dev git add auth/face/antispoofing/ir_camera_as.h auth/face/antispoofing/ir_camera_as.cc auth/face/antispoofing/antispoof_check.h auth/face/antispoofing/antispoof_check.cc auth/face/face_auth.cc
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "feat(ir): track dark baseline + best face crop; make IR model optional in pulse_only"
  ```

---

### Task 4: Unified IR mode in FaceAuth

**Files:**
- Modify: `auth/face/face_auth.cc` (authenticate flow, lines ~125–200)

**Interfaces:**
- Consumes: `checkAntiSpoof(…, IRLivenessResult* ir_result_out)` and `IRLivenessResult::best_face` from Task 3.
- Produces: behavior only — when `methods.face.camera == methods.face.anti_spoofing.ir_camera`, one V4L2Grey session serves liveness + recognition; RGB AI anti-spoofing is force-disabled with a warning in that mode.

- [ ] **Step 1: Implement** in `FaceAuth::authenticate` — with minimal-diff restructuring:
  ```cpp
  const bool unified_ir = face_config_.camera.has_value() &&
                          face_config_.anti_spoofing.ir_camera.has_value() &&
                          *face_config_.camera == *face_config_.anti_spoofing.ir_camera;
  ```
  - Session block: when `unified_ir`, do NOT open `camera_session_`; open `ir_camera_session_` (V4L2Grey, same constants as the existing IR block at line ~167) up front, with the existing `checkCameraAvailability` fallback returning `Unavailable`/`Retry` on failure. When not unified, keep the existing code path exactly.
  - Probe block: wrap the RGB capture + `rgb_detector_->inference` + `detectedImages.empty()` handling in `if (!unified_ir) { … }`. Declare `Detection probe_detection;` — in the RGB path set `probe_detection = detectedImages[0];` and `ImageRGB face = probe_detection.image;`; in unified mode leave both empty for now.
  - AI-leg guard:
    ```cpp
    FaceMethodConfig effective_config = face_config_;
    if (unified_ir && effective_config.anti_spoofing.enable) {
      spdlog::warn(
          "FaceAuth: unified IR mode — RGB AI anti-spoofing disabled (no RGB frame exists)");
      effective_config.anti_spoofing.enable = false;
    }
    ```
  - The existing IR-session-open block (line ~167) is skipped when `unified_ir` (already open).
  - Call site:
    ```cpp
    IRLivenessResult ir_result;
    if (!checkAntiSpoof(effective_config, username, probe_detection, config,
                        ir_camera_session_.get(), rgb_antispoof_.get(), ir_detector_.get(),
                        ir_antispoof_.get(), &ir_result)) { … existing failure path … }
    ```
  - Recognition probe selection after anti-spoof passes:
    ```cpp
    if (unified_ir) {
      if (ir_result.best_face.empty()) {
        spdlog::error("FaceAuth: unified IR mode — no usable IR face crop for recognition");
        return AuthResult::Retry;
      }
      spdlog::debug("FaceAuth: unified IR mode — recognition probe from IR (conf={:.4f})",
                    ir_result.best_face_conf);
      face = ir_result.best_face;
    }
    ```
    (the existing enrolled-faces match loop then runs on `face` unchanged; keep the existing
    `ir_camera_session_.reset()` teardown semantics on the failure path).

- [ ] **Step 2: Build + tests**
  Run: `toolbox run -c dev bash -c 'cmake --build auth/build -j8 && cd auth/build && ctest --output-on-failure'`
  Expected: clean build, 3/3 PASS.

- [ ] **Step 3: Hardware smoke (no face needed)** — molly config not yet switched; run with an override-style check that the non-unified path still works: `toolbox run -c dev ./auth/build/pam/biopass-helper auth -u genneth -s test-biopass` with the CURRENT config (RGB primary + IR anti-spoof). Nobody is at the camera → expected: fails with "No face detected" on RGB or 0-usable-IR, exits 1, no crash, completes < 30 s.

- [ ] **Step 4: Commit**
  ```bash
  toolbox run -c dev git add auth/face/face_auth.cc
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "feat(face): unified IR mode — one GREY session feeds liveness and recognition"
  ```

---

### Task 5: `enroll-ir` helper subcommand

**Files:**
- Modify: `auth/pam/helper.cc`

**Interfaces:**
- Consumes: `biopass::openCameraSession(path, CameraCaptureFormat::V4L2Grey, 5, 3000, 10)`; `ir_liveness::calculateFrameStats` / `isIlluminatedFrame(stats, baseline)`; `FaceDetection::inference`.
- Produces: CLI `biopass-helper enroll-ir --camera /dev/video2 --model <det.onnx> [--count 5] [--output-dir DIR] [--min-area-ratio 0.03]` writing `ir_0.png … ir_{n-1}.png` face crops; exit 0 on success, 1 on failure, per-pose stdout prompts.

- [ ] **Step 1: Implement** — add to `helper.cc` (new includes: `<filesystem>`, `"antispoofing/ir_liveness_analyzer.h"` — include path per pam/CMakeLists `FaceAntiSpoof_INCLUDE_DIRS` means plain `"ir_liveness_analyzer.h"`):
  ```cpp
  int enrollIr(const std::string& cameraPath, const std::string& modelPath, int count,
               std::string outputDir, float minAreaRatio) {
    namespace irl = biopass::ir_liveness;
    if (outputDir.empty()) {
      const char* home = getenv("HOME");
      if (!home) {
        spdlog::error("HOME not set; pass --output-dir explicitly");
        return 1;
      }
      outputDir = std::string(home) + "/.local/share/com.ticklab.biopass/faces";
    }
    std::filesystem::create_directories(outputDir);

    auto session = biopass::openCameraSession(cameraPath, CameraCaptureFormat::V4L2Grey,
                                              /*warmup_frames=*/5, /*timeout_ms=*/3000,
                                              /*poll_interval_ms=*/10);
    if (!session || !session->isOpen()) {
      spdlog::error("Could not open IR camera '{}'", cameraPath);
      return 1;
    }

    std::unique_ptr<FaceDetection> detector;
    try {
      detector = std::make_unique<FaceDetection>(modelPath);
    } catch (const std::exception& e) {
      spdlog::error("Failed to load detection model: {}", e.what());
      return 1;
    }

    const std::vector<std::string> poses = {
        "look STRAIGHT at the camera", "turn your head slightly LEFT",
        "turn your head slightly RIGHT", "tilt your head slightly UP",
        "tilt your head slightly DOWN"};
    constexpr float kFaceConfMin = 0.45f;
    double dark_baseline_mean = std::numeric_limits<double>::max();

    for (int i = 0; i < count; ++i) {
      std::cout << "\n[" << (i + 1) << "/" << count << "] " << poses[i % poses.size()]
                << " — capturing in 2s..." << std::endl;
      std::this_thread::sleep_for(std::chrono::seconds(2));

      bool saved = false;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
      while (std::chrono::steady_clock::now() < deadline) {
        ImageRGB frame = session->capture();
        if (frame.empty()) continue;
        const irl::FrameStats stats = irl::calculateFrameStats(frame);
        if (!stats.empty) dark_baseline_mean = std::min(dark_baseline_mean, stats.mean_val);
        if (!irl::isIlluminatedFrame(stats, dark_baseline_mean)) continue;

        const std::vector<Detection> detections = detector->inference(frame);
        const Detection* best = nullptr;
        for (const auto& d : detections) {
          if (d.conf >= kFaceConfMin && (!best || d.conf > best->conf)) best = &d;
        }
        if (!best) continue;
        const float area_ratio =
            static_cast<float>((best->box.x2 - best->box.x1) * (best->box.y2 - best->box.y1)) /
            (static_cast<float>(frame.width) * static_cast<float>(frame.height));
        if (area_ratio < minAreaRatio) {
          std::cout << "  (move a little closer — face too small)" << std::endl;
          continue;
        }
        const std::string path = outputDir + "/ir_" + std::to_string(i) + ".png";
        if (!saveImage(path, best->image)) {
          spdlog::error("Could not save {}", path);
          return 1;
        }
        std::cout << "  captured (conf=" << best->conf << ", area=" << area_ratio << ") -> "
                  << path << std::endl;
        saved = true;
        break;
      }
      if (!saved) {
        spdlog::error("Pose {}/{} not captured within 8s (no illuminated face)", i + 1, count);
        return 1;
      }
    }
    std::cout << "\nEnrolled " << count << " IR reference(s) in " << outputDir << std::endl;
    return 0;
  }
  ```
  CLI wiring in `main()` next to the other subcommands:
  ```cpp
  std::string enrollCamera = "/dev/video2", enrollModel, enrollOut;
  int enrollCount = 5;
  float enrollMinArea = 0.03f;
  auto enroll_cmd = app.add_subcommand("enroll-ir", "Capture IR face reference crops for enrollment");
  enroll_cmd->add_option("--camera,-c", enrollCamera, "IR camera device path");
  enroll_cmd->add_option("--model,-m", enrollModel, "Detection model path")->required();
  enroll_cmd->add_option("--count,-n", enrollCount, "Number of poses to capture");
  enroll_cmd->add_option("--output-dir,-o", enrollOut, "Faces output dir (default: user faces dir)");
  enroll_cmd->add_option("--min-area-ratio", enrollMinArea, "Minimum face bbox area ratio");
  ```
  and in the dispatch chain: `if (*enroll_cmd) return enrollIr(enrollCamera, enrollModel, enrollCount, enrollOut, enrollMinArea);`

- [ ] **Step 2: Build**
  Run: `toolbox run -c dev cmake --build auth/build -j8 2>&1 | tail -2`
  Expected: `Built target biopass-helper`.

- [ ] **Step 3: Negative hardware test (no face needed)**
  Run: `toolbox run -c dev ./auth/build/pam/biopass-helper enroll-ir -m auth/face/models/yolov8n-face.onnx -n 1 -o /tmp/claude-1000/-var-home-genneth-biopass/1cb4de81-5636-4568-8038-aa934e3dbc44/scratchpad/enroll-test`
  Expected: prompts, waits ~8 s (torch strobing but no face), then `Pose 1/1 not captured` and exit 1. Confirms session, strobe classification, and timeout behavior.

- [ ] **Step 4: Commit**
  ```bash
  toolbox run -c dev git add auth/pam/helper.cc
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "feat(helper): enroll-ir subcommand for multi-pose IR enrollment"
  ```

---

### Task 6: molly config, eval script, no-face E2E, handoff doc

**Files:**
- Modify: `~/.config/com.ticklab.biopass/config.yaml` (outside repo)
- Create: `auth/test/eval-molly.sh`
- Create: `ALMON-HANDOFF.md` (repo root of the worktree; molly-local branch, never upstreamed)

- [ ] **Step 1: Switch molly config to unified IR + pulse_only** — full new content of `~/.config/com.ticklab.biopass/config.yaml`:
  ```yaml
  strategy:
    debug: true
    execution_mode: sequential
    order:
      - face
  methods:
    face:
      enable: true
      camera: /dev/video2
      detection:
        model: /var/home/genneth/biopass/.worktrees/pr-108/auth/face/models/yolov8n-face.onnx
      recognition:
        model: /var/home/genneth/biopass/.worktrees/pr-108/auth/face/models/edgeface_s_gamma_05.onnx
      anti_spoofing:
        enable: false
        ir_camera: /dev/video2
        ir_antispoof_mode: pulse_only
        ir_min_face_area_ratio: 0.03
    fingerprint:
      enable: false
  ```

- [ ] **Step 2: Create `auth/test/eval-molly.sh`** (`chmod +x`):
  ```bash
  #!/usr/bin/env bash
  # Repeated-auth eval for the molly IR unlock. Run from the worktree root, inside
  # the dev toolbox, with the user present:  ./auth/test/eval-molly.sh 20
  set -u
  N="${1:-20}"
  BIN="${2:-auth/build/pam/biopass-helper}"
  pass=0
  times=()
  for i in $(seq 1 "$N"); do
    start=$(date +%s.%N)
    if "$BIN" auth -u "$USER" -s eval-molly >/dev/null 2>&1; then
      pass=$((pass + 1)); verdict=OK
    else
      verdict=FAIL
    fi
    end=$(date +%s.%N)
    dt=$(echo "$end - $start" | bc)
    times+=("$dt")
    echo "run $i/$N: $verdict (${dt}s)"
  done
  echo "----"
  echo "passed: $pass/$N"
  printf '%s\n' "${times[@]}" | sort -n |
    awk '{a[NR]=$1} END {printf "min=%.2fs median=%.2fs max=%.2fs\n", a[1], a[int((NR+1)/2)], a[NR]}'
  ```

- [ ] **Step 3: No-face end-to-end run (user away — this MUST fail cleanly)**
  Run: `toolbox run -c dev ./auth/build/pam/biopass-helper auth -u genneth -s test-biopass; echo exit=$?`
  Expected: unified IR session opens, torch strobes, frames classify bright/dark (visible in debug log), face detection finds nothing → `only 0 usable IR face(s)` → exit 1, wall time < 30 s, no crash. Save the log to the scratchpad as no-face evidence.

- [ ] **Step 4: Write `ALMON-HANDOFF.md`** — contents: artifact list (`auth/build/pam/biopass-helper`, `auth/build/pam/libbiopass_pam.so`, model files + LFS note), config location and final content, enrollment instructions (`enroll-ir` command line), suggested PAM integration for almon to evaluate (e.g. `auth sufficient libbiopass_pam.so` in a low-risk service first, sudo before gdm; rollback = remove the line; lockout-safety notes: keep a root shell open, test with `pamtester` if available), and the explicit statement that nothing on the host was modified by this workstream beyond `~/.config/com.ticklab.biopass/` and `~/.local/share/com.ticklab.biopass/`.

- [ ] **Step 5: Commit**
  ```bash
  toolbox run -c dev git add auth/test/eval-molly.sh ALMON-HANDOFF.md
  toolbox run -c dev git -c user.email=genneth@gmail.com -c user.name="Gen Zhang" commit -m "chore: molly eval script + almon handoff doc"
  ```

---

### Task 7: QUEUED FOR USER RETURN — live-face validation

**Requires the user at the camera. Do not attempt while away.**

- [ ] **Step 1: Enroll** — `toolbox run -c dev ./auth/build/pam/biopass-helper enroll-ir -m auth/face/models/yolov8n-face.onnx` (5 poses; user follows prompts). Clear any RGB crops first: `rm -f ~/.local/share/com.ticklab.biopass/faces/face_*.png`.
- [ ] **Step 2: Eval** — `toolbox run -c dev ./auth/test/eval-molly.sh 20`. Acceptance: ≥ 18/20 pass; report min/median/max timings. If < 18/20 and failures are recognition-score misses (check debug logs), set `recognition.threshold: 0.75` in molly config and re-run (spec-sanctioned fallback).
- [ ] **Step 3: Posture variation** — 5 runs leaning back / slouching. Expect pass (area gate at 0.03).
- [ ] **Step 4: Phone-screen replay negative** — display a face photo on a phone to the IR camera; run auth 3×. Expect fail every time with 0 usable IR faces (screens emit no IR).
- [ ] **Step 5: Commit any config tuning + record results in `docs/superpowers/specs/2026-07-05-molly-ir-unlock-design.md` (Results addendum), update `ALMON-HANDOFF.md` status to "validated", and hand off.**
