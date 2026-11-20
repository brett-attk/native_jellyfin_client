#pragma once

namespace jf {

struct AppSettings {
  bool osc_enabled = true;
  int volume = 80;
  /** 0 = Auto / Direct Play preferred; otherwise max stream bitrate in bps. */
  int max_bitrate_bps = 0;
};

AppSettings load_settings();
void save_settings(const AppSettings& settings);

}  // namespace jf
