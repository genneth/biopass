#pragma once

#include <string>
#include <string_view>

namespace biopass {

enum class IrAntispoofMode {
  Balanced,
  Strict,
  // Liveness is satisfied by IR face presence alone. Presence is only confirmed
  // upstream after the bright-dark-bright illumination pulse validates, so this
  // mode still carries the anti-replay guarantee; the anti-spoofing model is
  // neither required nor consulted on the IR path.
  PulseOnly,
};

constexpr IrAntispoofMode parseIrAntispoofMode(std::string_view mode) {
  if (mode == "strict") {
    return IrAntispoofMode::Strict;
  }
  if (mode == "pulse_only") {
    return IrAntispoofMode::PulseOnly;
  }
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
  if (mode == IrAntispoofMode::PulseOnly && ir_enabled) {
    return ir_presence_confirmed;
  }
  if (ai_enabled && ir_enabled) {
    if (!ir_presence_confirmed) {
      return false;
    }
    return mode == IrAntispoofMode::Strict ? ai_passed && ir_model_passed
                                           : ai_passed || ir_model_passed;
  }
  if (ai_enabled) {
    return ai_passed;
  }
  if (ir_enabled) {
    return ir_presence_confirmed && ir_model_passed;
  }
  return true;
}

}  // namespace biopass
