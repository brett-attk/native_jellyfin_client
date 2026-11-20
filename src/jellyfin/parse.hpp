/**
 * @file parse.hpp
 * @brief JSON → model helpers and tick/time conversions for Jellyfin DTOs.
 */
#pragma once

#include "jellyfin/models.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace jf::api {

AuthResult parse_auth_result(const nlohmann::json& j);
MediaItem parse_item(const nlohmann::json& j);
/** Parse an Items / ItemsResult array (or a bare array of items). */
std::vector<MediaItem> parse_items(const nlohmann::json& j);
PlaybackInfo parse_playback_info(const nlohmann::json& j);

/** Format ticks as H:MM:SS (or M:SS when under one hour). */
std::string ticks_to_hms(int64_t ticks);
int64_t seconds_to_ticks(double seconds);
double ticks_to_seconds(int64_t ticks);

}  // namespace jf::api
