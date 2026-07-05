#pragma once

#include <string>

#include "auth_config.h"
#include "auth_method.h"
#include "image_utils.h"
#include "ir_camera_as.h"

struct Detection;
class FaceAntiSpoofing;
class FaceDetection;

namespace biopass {

class ICameraCaptureSession;

// ir_result_out (optional): filled with the IR task's full result (presence,
// model verdict, best face crop) when the IR liveness check ran.
bool checkAntiSpoof(const FaceMethodConfig& face_config, const std::string& username,
                    const Detection& rgb_det, const AuthConfig& config,
                    ICameraCaptureSession* ir_camera_session = nullptr,
                    FaceAntiSpoofing* rgb_as_model = nullptr, FaceDetection* ir_det_model = nullptr,
                    FaceAntiSpoofing* ir_as_model = nullptr,
                    IRLivenessResult* ir_result_out = nullptr);

}  // namespace biopass
