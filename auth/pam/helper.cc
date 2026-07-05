#include <pwd.h>
#include <spdlog/sinks/ansicolor_sink.h>
#include <spdlog/spdlog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <CLI/CLI.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "auth_config.h"
#include "auth_manager.h"
#include "common/camera_capture.h"
#include "detection/face_detection.h"
#include "face_auth.h"
#include "fingerprint_auth.h"
#include "image_utils.h"
#include "ir_liveness_analyzer.h"
#include "stb_image_write.h"

namespace {

void appendJpegToBuffer(void* context, void* data, int size) {
  auto* buf = static_cast<std::vector<uint8_t>*>(context);
  buf->insert(buf->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
}

bool encodeJpeg(const ImageRGB& img, int quality, std::vector<uint8_t>& out) {
  out.clear();
  return stbi_write_jpg_to_func(&appendJpegToBuffer, &out, img.width, img.height, 3, img.ptr(),
                                quality) != 0;
}

}  // namespace

int cropFace(const std::string& inputPath, const std::string& outputPath,
             const std::string& modelPath) {
  ImageRGB image = readImage(inputPath);
  if (image.empty()) {
    spdlog::error("Could not read input image: {}", inputPath);
    return 1;
  }

  std::unique_ptr<FaceDetection> faceDetector;
  try {
    faceDetector = std::make_unique<FaceDetection>(modelPath);
  } catch (const std::exception& e) {
    spdlog::error("Failed to load detection model: {}", e.what());
    return 1;
  }

  std::vector<Detection> detectedFaces = faceDetector->inference(image);
  if (detectedFaces.empty()) {
    spdlog::error("No face detected in the image");
    return 2;  // Special exit code for "no face detected"
  }

  ImageRGB faceCrop = detectedFaces[0].image;
  if (!saveImage(outputPath, faceCrop)) {
    spdlog::error("Could not save cropped image to: {}", outputPath);
    return 1;
  }

  spdlog::info("Successfully cropped face and saved to: {}", outputPath);
  return 0;
}

// Long-running session that streams JPEG frames to stdout and accepts
// commands on stdin. Protocol (line-based for commands, length-prefixed for
// frame payloads):
//
//   FRAME              -> server captures a frame, encodes JPEG, and writes:
//                         OK <byte_count>\n<bytes>
//                         or  ERR <message>\n
//   CAPTURE <path>     -> server captures, runs face detection + crop, saves
//                         to <path>. Writes OK\n / NO_FACE\n / ERR <msg>\n
//   QUIT               -> server cleans up and exits
//
// The session keeps the camera open across commands so streaming preview and
// user-triggered capture share the same V4L2 handle (cameras are usually
// single-consumer).
int previewSession(const std::string& cameraPath, const std::string& modelPath, int jpegQuality) {
  std::optional<std::string> deviceOpt;
  if (!cameraPath.empty()) {
    deviceOpt = cameraPath;
  }

  // Silence openpnp-capture's frame-size warnings while we set up.
  spdlog::set_level(spdlog::level::err);
  auto session = biopass::openCameraSession(deviceOpt);
  spdlog::set_level(spdlog::level::info);
  if (!session || !session->isOpen()) {
    std::cout << "ERR failed to open camera\n" << std::flush;
    return 1;
  }

  std::unique_ptr<FaceDetection> faceDetector;
  if (!modelPath.empty()) {
    try {
      faceDetector = std::make_unique<FaceDetection>(modelPath);
    } catch (const std::exception& e) {
      std::cout << "ERR failed to load detection model: " << e.what() << "\n" << std::flush;
      return 1;
    }
  }

  std::cout << "READY\n" << std::flush;

  std::vector<uint8_t> jpegBuf;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line == "QUIT") {
      break;
    }

    if (line == "FRAME") {
      ImageRGB img = session->capture();
      if (img.empty()) {
        std::cout << "ERR capture failed\n" << std::flush;
        continue;
      }
      if (!encodeJpeg(img, jpegQuality, jpegBuf)) {
        std::cout << "ERR jpeg encode failed\n" << std::flush;
        continue;
      }
      std::cout << "OK " << jpegBuf.size() << "\n";
      std::cout.write(reinterpret_cast<const char*>(jpegBuf.data()),
                      static_cast<std::streamsize>(jpegBuf.size()));
      std::cout.flush();
      continue;
    }

    if (line.rfind("CAPTURE ", 0) == 0) {
      if (!faceDetector) {
        std::cout << "ERR detection model not loaded\n" << std::flush;
        continue;
      }
      std::string outPath = line.substr(8);
      ImageRGB img = session->capture();
      if (img.empty()) {
        std::cout << "ERR capture failed\n" << std::flush;
        continue;
      }
      auto faces = faceDetector->inference(img);
      if (faces.empty()) {
        std::cout << "NO_FACE\n" << std::flush;
        continue;
      }
      if (!saveImage(outPath, faces[0].image)) {
        std::cout << "ERR save failed\n" << std::flush;
        continue;
      }
      std::cout << "OK\n" << std::flush;
      continue;
    }

    std::cout << "ERR unknown command\n" << std::flush;
  }

  return 0;
}

int captureAndCropFace(const std::string& cameraPath, const std::string& outputPath,
                       const std::string& modelPath) {
  std::optional<std::string> deviceOpt;
  if (!cameraPath.empty()) {
    deviceOpt = cameraPath;
  }

  // Suppress openpnp-capture's noisy "queryFrameSize returned non-discrete..."
  // warnings during enumeration; errors still propagate.
  spdlog::set_level(spdlog::level::err);
  ImageRGB image = biopass::captureImage(deviceOpt);
  spdlog::set_level(spdlog::level::info);
  if (image.empty()) {
    spdlog::error("Failed to capture image from camera: {}",
                  cameraPath.empty() ? "<auto>" : cameraPath);
    return 1;
  }

  std::unique_ptr<FaceDetection> faceDetector;
  try {
    faceDetector = std::make_unique<FaceDetection>(modelPath);
  } catch (const std::exception& e) {
    spdlog::error("Failed to load detection model: {}", e.what());
    return 1;
  }

  std::vector<Detection> detectedFaces = faceDetector->inference(image);
  if (detectedFaces.empty()) {
    spdlog::error("No face detected in the captured frame");
    return 2;
  }

  ImageRGB faceCrop = detectedFaces[0].image;
  if (!saveImage(outputPath, faceCrop)) {
    spdlog::error("Could not save cropped image to: {}", outputPath);
    return 1;
  }

  spdlog::info("Successfully captured + cropped face and saved to: {}", outputPath);
  return 0;
}

int authenticate(const std::string& username, const std::string& service) {
  const char* pUsername = username.c_str();

  // Load configuration from file
  if (!biopass::configExists(pUsername)) {
    // User has not configured biopass — skip this module transparently
    return 2;  // PAM_IGNORE
  }
  biopass::BiopassConfig config = biopass::readConfig(pUsername);

  if (!service.empty() &&
      std::find(config.strategy.ignore_services.begin(), config.strategy.ignore_services.end(),
                service) != config.strategy.ignore_services.end()) {
    return 2;  // PAM_IGNORE
  }

  auto stderr_sink = std::make_shared<spdlog::sinks::ansicolor_stderr_sink_mt>();
  spdlog::set_default_logger(std::make_shared<spdlog::logger>("biopass", stderr_sink));
  if (config.strategy.debug) {
    spdlog::set_level(spdlog::level::debug);
  } else {
    spdlog::set_level(spdlog::level::off);
  }

  biopass::AuthConfig runtime_config;
  runtime_config.debug = config.strategy.debug;
  runtime_config.antispoof = config.methods.face.anti_spoofing.enable ||
                             (config.methods.face.anti_spoofing.ir_camera.has_value() &&
                              !config.methods.face.anti_spoofing.ir_camera->empty());

  // Create and configure AuthManager
  biopass::AuthManager manager;
  manager.setMode(config.strategy.execution_mode == "sequential"
                      ? biopass::ExecutionMode::Sequential
                      : biopass::ExecutionMode::Parallel);
  manager.setConfig(runtime_config);

  // Add requested authentication methods
  int numOfMethods = 0;
  for (const auto& method_name : config.strategy.order) {
    if (method_name == "face" && config.methods.face.enable) {
      manager.addMethod(std::make_unique<biopass::FaceAuth>(config.methods.face));
      numOfMethods++;
    } else if (method_name == "fingerprint" && config.methods.fingerprint.enable) {
      manager.addMethod(std::make_unique<biopass::FingerprintAuth>(config.methods.fingerprint));
      numOfMethods++;
    }
  }

  // If no methods are enabled, ignore this module and let PAM jump to the next one
  if (numOfMethods == 0) {
    return 2;  // PAM_IGNORE
  }

  // Authenticate
  int retval = manager.authenticate(pUsername);

  if (retval == 0 /* PAM_SUCCESS is usually 0 */) {
    return 0;  // PAM_SUCCESS
  } else {
    return 1;  // PAM_AUTH_ERR
  }
}

int migrateConfig(const std::string& username) {
  if (getpwnam(username.c_str()) == nullptr) {
    spdlog::error("User '{}' not found", username);
    return 1;
  }

  std::string error;
  if (!biopass::migrateConfigSchema(username, &error)) {
    spdlog::error("Failed to migrate config schema: {}", error);
    return 1;
  }

  spdlog::info("Biopass: Config migration completed for user '{}'", username);
  return 0;
}

// Capture multi-pose IR face reference crops for enrollment. Uses the same
// illuminated-frame selection as the IR liveness path so references are
// captured under torch illumination only.
int enrollIr(const std::string& cameraPath, const std::string& modelPath, int count,
             std::string outputDir, float minAreaRatio, const std::string& username) {
  namespace irl = biopass::ir_liveness;
  if (outputDir.empty()) {
    // Resolve like the auth path does (getpwnam), not via $HOME: under sudo,
    // $HOME is root's and the crops would land where auth never looks.
    std::string home;
    if (!username.empty()) {
      const struct passwd* pw = getpwnam(username.c_str());
      if (!pw) {
        spdlog::error("Unknown user '{}'", username);
        return 1;
      }
      home = pw->pw_dir;
    } else if (const char* env_home = getenv("HOME")) {
      home = env_home;
    } else {
      spdlog::error("HOME not set; pass --username or --output-dir");
      return 1;
    }
    outputDir = home + "/.local/share/com.ticklab.biopass/faces";
  }
  std::filesystem::create_directories(outputDir);
  spdlog::info("Enrolling IR references to {}", outputDir);

  // Anything already in the faces dir stays enrolled and matchable — surface it.
  for (const auto& entry : std::filesystem::directory_iterator(outputDir)) {
    if (!entry.is_regular_file()) {
      continue;
    }
    const std::string name = entry.path().filename().string();
    bool will_overwrite = false;
    for (int i = 0; i < count; ++i) {
      if (name == "ir_" + std::to_string(i) + ".png") {
        will_overwrite = true;
        break;
      }
    }
    if (!will_overwrite) {
      spdlog::warn("Pre-existing reference '{}' stays enrolled and matchable — remove it manually "
                   "if unwanted",
                   name);
    }
  }

  auto session = biopass::openCameraSession(cameraPath, biopass::CameraCaptureFormat::V4L2Grey,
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
      if (frame.empty()) {
        // Don't busy-loop if the device stops delivering frames mid-pose.
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        continue;
      }
      const irl::FrameStats stats = irl::calculateFrameStats(frame);
      if (!stats.empty) {
        dark_baseline_mean = std::min(dark_baseline_mean, stats.mean_val);
      }
      if (!irl::isIlluminatedFrame(stats, dark_baseline_mean)) {
        continue;
      }

      const std::vector<Detection> detections = detector->inference(frame);
      const Detection* best = nullptr;
      for (const auto& d : detections) {
        if (d.conf >= kFaceConfMin && (!best || d.conf > best->conf)) {
          best = &d;
        }
      }
      if (!best) {
        continue;
      }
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
      std::cout << "  captured (conf=" << best->conf << ", area=" << area_ratio << ") -> " << path
                << std::endl;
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

int main(int argc, char** argv) {
  CLI::App app{"Biopass Helper Tool"};
  app.require_subcommand(1, 1);

  auto crop_cmd = app.add_subcommand("crop-face", "Crop a face from an image");
  std::string inputPath, outputPath, modelPath;
  crop_cmd->add_option("--input,-i", inputPath, "Input image path")->required();
  crop_cmd->add_option("--output,-o", outputPath, "Output image path")->required();
  crop_cmd->add_option("--model,-m", modelPath, "Detection model path")->required();

  auto capture_cmd = app.add_subcommand("capture-face",
                                        "Capture a frame from a camera and crop the detected face");
  std::string capCameraPath, capOutputPath, capModelPath;
  capture_cmd->add_option("--camera,-c", capCameraPath,
                          "Camera device path (e.g. /dev/video0). Empty = auto-select first.");
  capture_cmd->add_option("--output,-o", capOutputPath, "Output image path")->required();
  capture_cmd->add_option("--model,-m", capModelPath, "Detection model path")->required();

  auto preview_cmd = app.add_subcommand(
      "preview-session",
      "Long-running camera session: streams JPEG frames + handles capture via stdin/stdout");
  std::string previewCameraPath, previewModelPath;
  int previewQuality = 70;
  preview_cmd->add_option("--camera,-c", previewCameraPath,
                          "Camera device path (e.g. /dev/video0). Empty = auto-select first.");
  preview_cmd->add_option("--model,-m", previewModelPath,
                          "Detection model path (required for CAPTURE command)");
  preview_cmd->add_option("--quality,-q", previewQuality,
                          "JPEG encoding quality 1-100 (default 70)");

  std::string username;
  std::string pamService;
  auto auth_cmd = app.add_subcommand("auth", "Authenticate a user with Biopass");
  auth_cmd->add_option("--username,-u", username, "Username for authentication")->required();
  auth_cmd->add_option("--service,-s", pamService, "PAM service name");

  std::string migrateUsername;
  auto migrate_cmd = app.add_subcommand(
      "migrate", "Migration tool for applying schema changes (run once after updates)");
  migrate_cmd->add_option("--username,-u", migrateUsername, "Username to migrate")->required();
  migrate_cmd->group("");

  std::string enrollCamera = "/dev/video2", enrollModel, enrollOut, enrollUser;
  int enrollCount = 5;
  float enrollMinArea = 0.03f;
  auto enroll_cmd =
      app.add_subcommand("enroll-ir", "Capture IR face reference crops for enrollment");
  enroll_cmd->add_option("--camera,-c", enrollCamera, "IR camera device path");
  enroll_cmd->add_option("--model,-m", enrollModel, "Detection model path")->required();
  enroll_cmd->add_option("--count,-n", enrollCount, "Number of poses to capture");
  enroll_cmd->add_option("--output-dir,-o", enrollOut, "Faces output dir (default: user faces dir)");
  enroll_cmd->add_option("--min-area-ratio", enrollMinArea, "Minimum face bbox area ratio");
  enroll_cmd->add_option("--username,-u", enrollUser,
                         "User whose faces dir receives the crops (default: $HOME's)");

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError& e) {
    return app.exit(e);
  }

  if (app.got_subcommand(crop_cmd)) {
    return cropFace(inputPath, outputPath, modelPath);
  }

  if (app.got_subcommand(capture_cmd)) {
    return captureAndCropFace(capCameraPath, capOutputPath, capModelPath);
  }

  if (app.got_subcommand(preview_cmd)) {
    return previewSession(previewCameraPath, previewModelPath, previewQuality);
  }

  if (app.got_subcommand(auth_cmd)) {
    if (username.empty()) {
      spdlog::info("{}", app.help());
      return 2;  // PAM_IGNORE logic / error
    }
    return authenticate(username, pamService);
  }

  if (app.got_subcommand(migrate_cmd)) {
    if (migrateUsername.empty()) {
      spdlog::info("{}", app.help());
      return 1;
    }
    return migrateConfig(migrateUsername);
  }

  if (app.got_subcommand(enroll_cmd)) {
    return enrollIr(enrollCamera, enrollModel, enrollCount, enrollOut, enrollMinArea, enrollUser);
  }

  spdlog::error("No valid subcommand provided");
  return 1;
}
