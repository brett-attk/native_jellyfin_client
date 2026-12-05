/**
 * @file system_volume.hpp
 * @brief System output volume (default sink) via libpulse.
 *
 * Works with PulseAudio and with PipeWire's pulse server. The player's volume
 * slider drives this, so it always shows and sets the same level as the
 * desktop volume control; mpv itself stays at 100%.
 *
 * Callbacks run on the libpulse thread: marshal to the GTK loop before
 * touching widgets. If no server is reachable, on_change never fires and
 * callers keep using mpv's own volume.
 */
#pragma once

#include <functional>
#include <memory>

namespace jf {

class SystemVolume {
 public:
  /** @p percent is 0–100+ (100 = 0 dB), as desktop volume controls show it. */
  using ChangeHandler = std::function<void(int percent, bool muted)>;

  SystemVolume();
  ~SystemVolume();

  SystemVolume(const SystemVolume&) = delete;
  SystemVolume& operator=(const SystemVolume&) = delete;

  /** Connect and report the default sink now and on every change. */
  void start(ChangeHandler on_change);
  /** Disconnect; no callbacks after this returns. */
  void stop();

  /** True once the default sink has been read. */
  bool ready() const;
  /** Set default-sink volume (clamped to 0–100). False if not ready. */
  bool set_volume(int percent);
  bool set_muted(bool muted);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace jf
