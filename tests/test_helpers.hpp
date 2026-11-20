/**
 * @file test_helpers.hpp
 * @brief Shared helpers for unit / UI / integration tests.
 *
 * Live integration requires JELLYFIN_TEST_URL / JELLYFIN_TEST_USER /
 * JELLYFIN_TEST_PASSWORD (e.g. from a gitignored .env). Set
 * JELLYFIN_SKIP_INTEGRATION=1 to skip live tests entirely.
 */
#pragma once

#include "jellyfin/client.hpp"

#include <cstdlib>
#include <curl/curl.h>
#include <stdexcept>
#include <string>

namespace jf::test {

inline std::string env_or(const char* key, const char* fallback) {
  if (const char* v = std::getenv(key)) {
    if (v[0] != '\0') {
      return v;
    }
  }
  return fallback;
}

/**
 * Live server URL — set JELLYFIN_TEST_URL (e.g. via a local gitignored .env).
 * No credentials or LAN hosts are hardcoded in the repository.
 */
inline std::string test_server_url() {
  return env_or("JELLYFIN_TEST_URL", "");
}
/** Live server username — set JELLYFIN_TEST_USER. */
inline std::string test_username() {
  return env_or("JELLYFIN_TEST_USER", "");
}
/** Live server password — set JELLYFIN_TEST_PASSWORD (never commit this). */
inline std::string test_password() {
  return env_or("JELLYFIN_TEST_PASSWORD", "");
}

/** True when env credentials for live tests are incomplete. */
inline bool integration_credentials_missing() {
  return test_server_url().empty() || test_username().empty() ||
         test_password().empty();
}

/** True when JELLYFIN_SKIP_INTEGRATION is set to a truthy value. */
inline bool skip_integration_requested() {
  if (const char* v = std::getenv("JELLYFIN_SKIP_INTEGRATION")) {
    return v[0] == '1' || v[0] == 'y' || v[0] == 'Y' || v[0] == 't' ||
           v[0] == 'T';
  }
  return false;
}

inline size_t discard_write(char*, size_t size, size_t nmemb, void*) {
  return size * nmemb;
}

/** HEAD/GET reachability probe used to skip integration when the server is down. */
inline bool http_reachable(const std::string& url, long timeout_sec = 3) {
  CURL* curl = curl_easy_init();
  if (!curl) {
    return false;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_write);
  const CURLcode rc = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(curl);
  return rc == CURLE_OK && status > 0;
}

struct StreamProbe {
  long http_status = 0;
  CURLcode curl_code = CURLE_OK;
  std::string content_type;
  curl_off_t bytes = 0;
};

/** Range GET a few KB of a stream URL (playback URL smoke test). */
inline StreamProbe probe_stream(const std::string& url,
                                long timeout_sec = 15) {
  StreamProbe out;
  CURL* curl = curl_easy_init();
  if (!curl) {
    out.curl_code = CURLE_FAILED_INIT;
    return out;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_RANGE, "0-65535");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_write);
  out.curl_code = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.http_status);
  curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &out.bytes);
  char* ctype = nullptr;
  curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ctype);
  if (ctype) {
    out.content_type = ctype;
  }
  curl_easy_cleanup(curl);
  return out;
}

/** Full GET probe (status + content-type + bytes downloaded). */
inline StreamProbe probe_url(const std::string& url, long timeout_sec = 10) {
  StreamProbe out;
  CURL* curl = curl_easy_init();
  if (!curl) {
    out.curl_code = CURLE_FAILED_INIT;
    return out;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_write);
  out.curl_code = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.http_status);
  curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &out.bytes);
  char* ctype = nullptr;
  curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ctype);
  if (ctype) {
    out.content_type = ctype;
  }
  curl_easy_cleanup(curl);
  return out;
}

/** Authenticate @p client against the configured test server (throws on failure). */
inline void authenticate_test_client(api::Client& client) {
  api::DeviceInfo device;
  device.client = "jellyfin-cpp-tests";
  device.device = "Linux";
  device.device_id = "integration-test-device";
  device.version = JF_CPP_VERSION;
  client.set_device(device);
  client.set_base_url(test_server_url());
  auto [auth, err] = client.authenticate(test_username(), test_password());
  if (err || !auth) {
    throw std::runtime_error(err ? err->message : "authenticate failed");
  }
}

}  // namespace jf::test
