/**
 * @file playback_quality.hpp
 * @brief Bitrate presets and labels for Playback → Quality.
 */
#pragma once

#include <string>
#include <vector>

namespace jf {

/** Bitrate presets in bits/sec. 0 = Auto (prefer Direct Play / max quality). */
struct QualityPreset {
  const char* label;
  int max_bitrate_bps;
};

inline const std::vector<QualityPreset>& quality_presets() {
  static const std::vector<QualityPreset> kPresets = {
      {"Auto (Direct Play)", 0},
      {"40 Mbps", 40000000},
      {"20 Mbps", 20000000},
      {"10 Mbps", 10000000},
      {"8 Mbps", 8000000},
      {"4 Mbps", 4000000},
      {"2 Mbps", 2000000},
      {"1 Mbps", 1000000},
      {"720 kbps", 720000},
      {"420 kbps", 420000},
  };
  return kPresets;
}

/** Human label for a stored bitrate (known preset or formatted Mbps/kbps). */
inline std::string quality_label(int max_bitrate_bps) {
  for (const auto& p : quality_presets()) {
    if (p.max_bitrate_bps == max_bitrate_bps) {
      return p.label;
    }
  }
  if (max_bitrate_bps <= 0) {
    return "Auto (Direct Play)";
  }
  if (max_bitrate_bps >= 1000000) {
    return std::to_string(max_bitrate_bps / 1000000) + " Mbps";
  }
  return std::to_string(max_bitrate_bps / 1000) + " kbps";
}

/** Effective MaxStreamingBitrate sent to Jellyfin (Auto → 120 Mbps). */
inline int effective_max_streaming_bitrate(int max_bitrate_bps) {
  if (max_bitrate_bps <= 0) {
    return 120000000;
  }
  return max_bitrate_bps;
}

}  // namespace jf
