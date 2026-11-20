/**
 * @file models.hpp
 * @brief Jellyfin DTO mirrors used by the REST client and UI.
 *
 * These are intentionally lean — only fields the desktop client needs for
 * browsing, detail, and playback. Tick values use Jellyfin’s 10_000_000 ticks
 * per second convention.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jf::api {

/** Per-user progress for an item (from UserData on BaseItemDto). */
struct UserData {
  int64_t playback_position_ticks = 0;
  int64_t play_count = 0;
  bool played = false;
  double played_percentage = 0.0;
};

/**
 * Library / media item (subset of BaseItemDto).
 * @p type is Movie, Series, Season, Episode, Folder, CollectionFolder, BoxSet, …
 */
struct MediaItem {
  std::string id;
  std::string name;
  std::string type;
  std::string collection_type;  // movies, tvshows, …
  std::string overview;
  std::string series_name;
  std::string series_id;
  std::string season_id;
  int production_year = 0;
  int index_number = 0;
  int parent_index_number = 0;
  int64_t run_time_ticks = 0;
  bool has_primary_image = false;
  UserData user_data;
};

/** Result of Users/AuthenticateByName. */
struct AuthResult {
  std::string access_token;
  std::string user_id;
  std::string user_name;
  std::string server_name;
};

/** One MediaStream from a MediaSource (audio / video / subtitle). */
struct MediaStream {
  int index = -1;
  std::string type;  // Audio, Video, Subtitle
  std::string codec;
  std::string language;
  std::string display_title;
  std::string delivery_method;  // Encode, Embed, External, Hls
  std::string delivery_url;
  bool is_external = false;
  bool is_text_subtitle = false;
  bool is_default = false;
  bool is_forced = false;
};

/** One playable MediaSource from PlaybackInfo. */
struct MediaSource {
  std::string id;
  std::string path;
  std::string container;
  std::string direct_stream_url;
  std::string transcoding_url;
  bool supports_direct_play = false;
  bool supports_direct_stream = false;
  bool supports_transcoding = false;
  std::vector<MediaStream> media_streams;
};

/** Items/{id}/PlaybackInfo response (session id + sources). */
struct PlaybackInfo {
  std::string play_session_id;
  std::vector<MediaSource> media_sources;
};

/** Transport / HTTP / parse failure from Client. */
struct ClientError {
  std::string message;
  long http_status = 0;
};

}  // namespace jf::api
