#pragma once
#include "prolink/prolink.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace prolink {

struct TrackMetadata {
  std::string title;
  std::string artist;
  std::string album;
  std::string genre;
  std::string key;
  uint32_t duration_seconds = 0;
  uint32_t artwork_id = 0;
};

struct RemoteDbOptions {
  /// Gets one line for each failed query, with the reason. Never called on success.
  std::function<void(const std::string&)> log;
  /// Limit for each connect and each wait for data, in milliseconds. CDJs can be slow to render
  /// menus. 0 or less: the default, 10000. A player that sends a little data before each limit
  /// ends is not stopped by it; use total_timeout_ms for that.
  int timeout_ms = 10000;
  /// One limit for the whole query, from port discovery to the last byte, in milliseconds.
  /// 0 or less: no overall limit, so a player that keeps sending a little data can hold the query
  /// for as long as it does.
  int total_timeout_ms = 30000;
};

/// Queries track metadata from a player's dbserver. Blocks until the reply is read or a limit
/// stops the query: at most options.total_timeout_ms (30 s by default) for the whole query, and
/// at most options.timeout_ms for each connect and each wait for data. Call it from a worker
/// thread, never from a render or audio thread.
///
/// device_ip: the IP of the player that holds the media, which is `StatusInfo::track_device_id`,
///   not the player that plays the track (a linked track plays from another player's USB).
/// device_number: the device number to query as, from QueryNumber. A CDJ-3000 accepts the
///   connection from any number but hangs up on the query from 7 and above; 1-6 work (tested on
///   two CDJ-3000s). Older players (NXS2, XDJ) answer only numbers 1-4, so QueryNumber
///   prefers low numbers.
/// track_id, track_slot, track_type: from `StatusInfo`. A Beatport LINK stream (slot 9 or 14) has
///   no dbserver metadata; an unanalyzed file or audio CD uses its own request.
///
/// Returns nothing when the track has no metadata or the query fails; options.log says why.
std::optional<TrackMetadata> QueryTrackMetadata(const std::string& device_ip,
                                                uint8_t device_number, uint32_t track_id,
                                                uint8_t track_slot, uint8_t track_type,
                                                const RemoteDbOptions& options = {});

/// A device number to query as: the lowest of 1-6 that no device on the network uses. A listener
/// can announce as 7 or above and still query with it. Nothing when 1-6 are all in use: a query
/// with a real player's number got an answer in a test, but whether that player keeps working is
/// not tested, so skip the query.
std::optional<uint8_t> QueryNumber(const std::vector<DeviceInfo>& devices);

/// Queries album art (JPEG or PNG) by `TrackMetadata::artwork_id`. The same rules as
/// QueryTrackMetadata apply. Returns an empty vector on failure; options.log says why.
std::vector<uint8_t> QueryArtwork(const std::string& device_ip, uint8_t device_number,
                                  uint32_t artwork_id, uint8_t track_slot, uint8_t track_type,
                                  const RemoteDbOptions& options = {});

}  // namespace prolink
