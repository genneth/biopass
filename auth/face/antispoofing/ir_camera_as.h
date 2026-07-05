#pragma once

#include <string>
#include <vector>

#include "image_utils.h"

class FaceDetection;
class FaceAntiSpoofing;

namespace biopass {

class ICameraCaptureSession;

struct IRLivenessResult {
  bool face_presence_confirmed = false;
  bool model_passed = false;
  // Highest-confidence accepted IR face crop; the recognition probe in unified IR mode.
  ImageRGB best_face;
  float best_face_conf = 0.0f;
};

// IR face liveness classification.
// Captures frames from the IR camera, validates pulsed illumination, detects
// faces in illuminated frames, filters by size, and scores them using the
// anti-spoofing model. ir_as_model may be null (pulse_only mode): model scoring
// is skipped and model_passed stays false.
IRLivenessResult checkAntispoofByIRCamera(ICameraCaptureSession* ir_camera_session,
                                          const std::string& ir_camera_path,
                                          FaceDetection* ir_det_model,
                                          FaceAntiSpoofing* ir_as_model, int warmup_delay_ms,
                                          float min_face_area_ratio, const std::string& username,
                                          bool debug_enabled);

// IR face liveness classification for faces that have already been detected and cropped.
bool checkAntispoofByIRCrops(const std::vector<ImageRGB>& ir_faces, FaceAntiSpoofing* face_as,
                             const std::string& username, bool debug);

}  // namespace biopass
