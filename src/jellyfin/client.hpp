/**
 * @file client.hpp
 * @brief Thread-safe Jellyfin REST client (libcurl + nlohmann/json).
 *
 * All public methods may be called from worker threads. UI code must marshal
 * results back to the GTK main loop (see MainPresenter::run_async).
 */
#pragma once

#include "jellyfin/auth.hpp"
#include "jellyfin/models.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace jf::api {

class Client {
 public:
  Client();
  ~Client();

  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  void set_base_url(std::string url);
  void set_device(DeviceInfo device);
  void set_token(std::string token, std::string user_id);

  std::string base_url() const;
  std::string access_token() const;
  std::string user_id() const;
  DeviceInfo device() const;

  std::pair<std::optional<AuthResult>, std::optional<ClientError>> authenticate(
      const std::string& username, const std::string& password);

  /** Lightweight System/Info/Public (or similar) reachability check. */
  std::pair<std::optional<std::string>, std::optional<ClientError>> ping();

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_views();

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_resume(int limit = 24);

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_latest(const std::string& parent_id, int limit = 24);

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_items(const std::string& parent_id, const std::string& include_types = "",
            int start = 0, int limit = 100);

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  search(const std::string& query, int limit = 50);

  std::pair<std::optional<MediaItem>, std::optional<ClientError>> get_item(
      const std::string& item_id);

  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_seasons(const std::string& series_id);

  /**
   * List episodes for a season. When @p series_id is empty, falls back to
   * children of @p season_id (ParentId).
   */
  std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
  get_episodes(const std::string& series_id, const std::string& season_id);

  /**
   * @param max_bitrate_bps 0 = Auto (prefer Direct Play, high cap).
   *        Otherwise MaxStreamingBitrate for the server (may force transcode).
   */
  std::pair<std::optional<PlaybackInfo>, std::optional<ClientError>>
  get_playback_info(const std::string& item_id, int64_t start_ticks = 0,
                    int max_bitrate_bps = 0);

  std::optional<ClientError> report_playing(const std::string& item_id,
                                            const std::string& media_source_id,
                                            const std::string& play_session_id,
                                            int64_t position_ticks,
                                            bool can_seek = true);

  std::optional<ClientError> report_progress(
      const std::string& item_id, const std::string& media_source_id,
      const std::string& play_session_id, int64_t position_ticks, bool is_paused);

  std::optional<ClientError> report_stopped(const std::string& item_id,
                                            const std::string& media_source_id,
                                            const std::string& play_session_id,
                                            int64_t position_ticks);

  std::string image_url(const std::string& item_id, int max_width = 300) const;
  /** Build an mpv-playable URL (includes api_key; no Authorization header needed). */
  std::string resolve_stream_url(const std::string& item_id,
                                 const PlaybackInfo& info) const;
  /** Soft-subtitle stream URL for mpv sub-add (vtt/srt via Jellyfin). */
  std::string subtitle_stream_url(const std::string& item_id,
                                  const std::string& media_source_id,
                                  const MediaStream& stream) const;

 private:
  std::pair<std::optional<nlohmann::json>, std::optional<ClientError>> request(
      const std::string& method, const std::string& path,
      const std::string& body = {}, bool authed = true,
      long timeout_sec = 0);

  std::string base_url_;
  std::string token_;
  std::string user_id_;
  DeviceInfo device_;
  mutable std::mutex mutex_;
};

}  // namespace jf::api
