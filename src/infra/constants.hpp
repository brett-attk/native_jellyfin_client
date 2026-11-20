/**
 * @file constants.hpp
 * @brief Shared timing, layout, HTTP, and cache knobs for the desktop client.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace jf::constants {

/** Resume dialog / resume playback when position exceeds this (1 second). */
inline constexpr int64_t kResumeThresholdTicks = 10'000'000;

/** Library card image size (px). Portrait only — never square. */
inline constexpr int kLibraryPosterWidth = 140;
inline constexpr int kLibraryPosterHeight = 210;

/** Inner padding inside each library card (px). */
inline constexpr int kLibraryCardPad = 4;
/** Title band under the poster (px). */
inline constexpr int kLibraryTitleHeight = 40;
/** Spacing between poster and title inside a card (px). */
inline constexpr int kLibraryCardInnerGap = 4;

/** Fixed outer card width/height — identical for every library. */
inline constexpr int kLibraryCardPitch =
    kLibraryPosterWidth + 2 * kLibraryCardPad;
inline constexpr int kLibraryCardHeight = kLibraryCardPad + kLibraryPosterHeight +
                                         kLibraryCardInnerGap +
                                         kLibraryTitleHeight + kLibraryCardPad;

/** Uniform gap between cards (row and column) (px). */
inline constexpr int kLibraryCardGap = 12;
/** Page chrome around the library grid (px). */
inline constexpr int kLibraryPageBorder = 12;
/** Upper bound for measured inter-card gap in UI tests (px). */
inline constexpr int kLibraryCardGapMax = kLibraryCardGap + 4;

/**
 * Extra rows realized above/below the viewport so scroll/resize feels instant.
 * Only these cards (plus visible) exist as widgets and request primary art.
 */
inline constexpr int kLibraryViewportOverscanRows = 2;

/** Debounce viewport sync after scroll/resize (ms). */
inline constexpr unsigned kLibraryViewportSyncMs = 16;

/** Detail page poster max width (px). */
inline constexpr int kDetailPosterWidth = 180;
inline constexpr int kDetailPosterHeight = 270;

/** Primary image request widths sent to Jellyfin. */
inline constexpr int kLibraryImageRequestWidth = 200;
inline constexpr int kDetailImageRequestWidth = 300;

/** In-memory decoded pixbuf cache (covers a large library page). */
inline constexpr std::size_t kImageMemoryCacheEntries = 384;

/** Max concurrent image download workers. */
inline constexpr int kImageDownloadWorkers = 6;

/** Reject image downloads larger than this (bytes). */
inline constexpr long kImageMaxDownloadBytes = 8L * 1024L * 1024L;

/** curl timeout for image fetches (seconds). */
inline constexpr long kImageFetchTimeoutSec = 15L;

/** Soft-subtitle attach delay after play starts (ms). */
inline constexpr unsigned kSubtitleAttachDelayMs = 750;

/** Hide mouse cursor after this much inactivity in fullscreen (ms). */
inline constexpr unsigned kFullscreenCursorHideMs = 2000;

/** How often to poll pointer position while fullscreen cursor autohide is on. */
inline constexpr unsigned kFullscreenCursorPollMs = 200;

/** Debounce window resize → mpv fit (ms). */
inline constexpr unsigned kVideoResizeDebounceMs = 50;

/** Periodic progress heartbeat while watching (ms). */
inline constexpr unsigned kProgressReportIntervalMs = 5000;

/** Skip redundant progress posts if position moved less than this. */
inline constexpr int64_t kProgressMinDeltaTicks = 5'000'000;  // 0.5s

/** Max HTTP API response body size (bytes). */
inline constexpr std::size_t kHttpMaxResponseBytes = 32u * 1024u * 1024u;

/** HTTP API timeout (seconds) for general calls. */
inline constexpr long kHttpTimeoutSec = 30L;

/** Short timeout for playback session heartbeats (playing/progress/stopped). */
inline constexpr long kSessionReportTimeoutSec = 8L;

/** Wait for mpv quit during shutdown (ms). */
inline constexpr unsigned kMpvQuitTimeoutMs = 1500;

/** UI time-bar refresh throttle (ms). */
inline constexpr unsigned kTimeUiThrottleMs = 100;

/** Max wait for background tasks on presenter teardown (ms).
 *  Must cover session-report HTTP timeout so Stopped cannot UAF client_. */
inline constexpr unsigned kAsyncDrainTimeoutMs = 10000;

}  // namespace jf::constants
