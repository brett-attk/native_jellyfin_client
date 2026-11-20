#include "jellyfin/parse.hpp"

#include "infra/logging.hpp"

#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

namespace jf::api {
namespace {

std::string str_or(const nlohmann::json& j, const char* key) {
  try {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) {
      return {};
    }
    if (j[key].is_string()) {
      return j[key].get<std::string>();
    }
    if (j[key].is_number() || j[key].is_boolean()) {
      return j[key].dump();
    }
  } catch (const std::exception& exc) {
    JF_LOG_WARN("http", "parse_str_or", "key", key, "err", exc.what());
  }
  return {};
}

int int_or(const nlohmann::json& j, const char* key) {
  try {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) {
      return 0;
    }
    if (j[key].is_number_integer()) {
      const auto v = j[key].get<std::int64_t>();
      if (v < std::numeric_limits<int>::min() ||
          v > std::numeric_limits<int>::max()) {
        return 0;
      }
      return static_cast<int>(v);
    }
    if (j[key].is_number_float()) {
      const double v = j[key].get<double>();
      if (!std::isfinite(v)) {
        return 0;
      }
      return static_cast<int>(v);
    }
    if (j[key].is_string()) {
      return std::stoi(j[key].get<std::string>());
    }
  } catch (const std::exception&) {
    // Bad numeric / string coercion — treat as missing.
  }
  return 0;
}

int64_t int64_or(const nlohmann::json& j, const char* key) {
  try {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) {
      return 0;
    }
    if (j[key].is_number_integer()) {
      return j[key].get<std::int64_t>();
    }
    if (j[key].is_number_float()) {
      const double v = j[key].get<double>();
      if (!std::isfinite(v)) {
        return 0;
      }
      return static_cast<std::int64_t>(v);
    }
    if (j[key].is_string()) {
      return std::stoll(j[key].get<std::string>());
    }
  } catch (const std::exception&) {
  }
  return 0;
}

bool bool_or(const nlohmann::json& j, const char* key) {
  try {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) {
      return false;
    }
    if (j[key].is_boolean()) {
      return j[key].get<bool>();
    }
    if (j[key].is_number_integer()) {
      return j[key].get<std::int64_t>() != 0;
    }
    if (j[key].is_string()) {
      const auto s = j[key].get<std::string>();
      return s == "true" || s == "True" || s == "1";
    }
  } catch (const std::exception&) {
  }
  return false;
}

UserData parse_user_data(const nlohmann::json& j) {
  UserData u;
  if (!j.is_object()) {
    return u;
  }
  u.playback_position_ticks = int64_or(j, "PlaybackPositionTicks");
  u.play_count = int64_or(j, "PlayCount");
  u.played = bool_or(j, "Played");
  try {
    if (j.contains("PlayedPercentage") && j["PlayedPercentage"].is_number()) {
      const double v = j["PlayedPercentage"].get<double>();
      if (std::isfinite(v)) {
        u.played_percentage = v;
      }
    }
  } catch (const std::exception&) {
  }
  return u;
}

}  // namespace

AuthResult parse_auth_result(const nlohmann::json& j) {
  AuthResult r;
  if (!j.is_object()) {
    JF_LOG_WARN("http", "parse_auth_expected_object");
    return r;
  }
  r.access_token = str_or(j, "AccessToken");
  if (j.contains("User") && j["User"].is_object()) {
    r.user_id = str_or(j["User"], "Id");
    r.user_name = str_or(j["User"], "Name");
  }
  return r;
}

MediaItem parse_item(const nlohmann::json& j) {
  MediaItem item;
  if (!j.is_object()) {
    return item;
  }
  try {
    item.id = str_or(j, "Id");
    item.name = str_or(j, "Name");
    item.type = str_or(j, "Type");
    item.collection_type = str_or(j, "CollectionType");
    item.overview = str_or(j, "Overview");
    item.series_name = str_or(j, "SeriesName");
    item.series_id = str_or(j, "SeriesId");
    item.season_id = str_or(j, "SeasonId");
    item.production_year = int_or(j, "ProductionYear");
    item.index_number = int_or(j, "IndexNumber");
    item.parent_index_number = int_or(j, "ParentIndexNumber");
    item.run_time_ticks = int64_or(j, "RunTimeTicks");
    if (j.contains("ImageTags") && j["ImageTags"].is_object() &&
        j["ImageTags"].contains("Primary")) {
      item.has_primary_image = true;
    }
    if (j.contains("UserData")) {
      item.user_data = parse_user_data(j["UserData"]);
    }
  } catch (const std::exception& exc) {
    JF_LOG_WARN("http", "parse_item_failed", "err", exc.what());
  }
  return item;
}

std::vector<MediaItem> parse_items(const nlohmann::json& j) {
  std::vector<MediaItem> items;
  const nlohmann::json* arr = nullptr;
  if (j.is_array()) {
    arr = &j;
  } else if (j.contains("Items") && j["Items"].is_array()) {
    arr = &j["Items"];
  }
  if (!arr) {
    return items;
  }
  items.reserve(arr->size());
  for (const auto& entry : *arr) {
    items.push_back(parse_item(entry));
  }
  return items;
}

PlaybackInfo parse_playback_info(const nlohmann::json& j) {
  PlaybackInfo info;
  if (!j.is_object()) {
    JF_LOG_WARN("http", "parse_playback_info_expected_object");
    return info;
  }
  try {
    info.play_session_id = str_or(j, "PlaySessionId");
    if (!j.contains("MediaSources") || !j["MediaSources"].is_array()) {
      return info;
    }
    for (const auto& src : j["MediaSources"]) {
      if (!src.is_object()) {
        continue;
      }
      MediaSource ms;
      ms.id = str_or(src, "Id");
      ms.path = str_or(src, "Path");
      ms.container = str_or(src, "Container");
      ms.direct_stream_url = str_or(src, "DirectStreamUrl");
      ms.transcoding_url = str_or(src, "TranscodingUrl");
      ms.supports_direct_play = bool_or(src, "SupportsDirectPlay");
      ms.supports_direct_stream = bool_or(src, "SupportsDirectStream");
      ms.supports_transcoding = bool_or(src, "SupportsTranscoding");
      if (src.contains("MediaStreams") && src["MediaStreams"].is_array()) {
        for (const auto& stream : src["MediaStreams"]) {
          if (!stream.is_object()) {
            continue;
          }
          MediaStream st;
          st.index = static_cast<int>(int64_or(stream, "Index"));
          st.type = str_or(stream, "Type");
          st.codec = str_or(stream, "Codec");
          st.language = str_or(stream, "Language");
          st.display_title = str_or(stream, "DisplayTitle");
          st.delivery_method = str_or(stream, "DeliveryMethod");
          st.delivery_url = str_or(stream, "DeliveryUrl");
          st.is_external = bool_or(stream, "IsExternal");
          st.is_text_subtitle = bool_or(stream, "IsTextSubtitleStream");
          st.is_default = bool_or(stream, "IsDefault");
          st.is_forced = bool_or(stream, "IsForced");
          ms.media_streams.push_back(std::move(st));
        }
      }
      info.media_sources.push_back(std::move(ms));
    }
  } catch (const std::exception& exc) {
    JF_LOG_WARN("http", "parse_playback_info_failed", "err", exc.what());
  }
  return info;
}

std::string ticks_to_hms(int64_t ticks) {
  const int64_t total = ticks / 10'000'000;
  const int hours = static_cast<int>(total / 3600);
  const int minutes = static_cast<int>((total % 3600) / 60);
  const int seconds = static_cast<int>(total % 60);
  std::ostringstream oss;
  if (hours > 0) {
    oss << hours << ':' << std::setw(2) << std::setfill('0') << minutes << ':'
        << std::setw(2) << std::setfill('0') << seconds;
  } else {
    oss << minutes << ':' << std::setw(2) << std::setfill('0') << seconds;
  }
  return oss.str();
}

int64_t seconds_to_ticks(double seconds) {
  if (seconds < 0) {
    return 0;
  }
  return static_cast<int64_t>(seconds * 10'000'000.0);
}

double ticks_to_seconds(int64_t ticks) {
  return static_cast<double>(ticks) / 10'000'000.0;
}

}  // namespace jf::api
