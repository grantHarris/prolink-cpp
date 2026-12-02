#pragma once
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
  /// Limit for each connect and each read, in milliseconds. CDJs can be slow to render menus.
  int timeout_ms = 10000;
};

/// Queries track metadata from a player's dbserver. Blocks for up to a few timeouts: call it from a
/// worker thread, never from a render or audio thread.
///
/// device_ip: the IP of the player that holds the media, which is `StatusInfo::track_device_id`,
///   not the player that plays the track (a linked track plays from another player's USB).
/// device_number: the device number to query as. CDJ-3000s accept 7 and above; older players
///   (NXS2, XDJ) answer only numbers 1-4.
/// track_id, track_slot, track_type: from `StatusInfo`. A Beatport LINK stream (slot 9 or 14) has
///   no dbserver metadata; an unanalyzed file or audio CD uses its own request.
///
/// Returns nothing when the track has no metadata or the query fails; options.log says why.
std::optional<TrackMetadata> QueryTrackMetadata(const std::string& device_ip,
                                                uint8_t device_number, uint32_t track_id,
                                                uint8_t track_slot, uint8_t track_type,
                                                const RemoteDbOptions& options = {});

/// Queries album art (JPEG or PNG) by `TrackMetadata::artwork_id`. The same rules as
/// QueryTrackMetadata apply. Returns an empty vector on failure; options.log says why.
std::vector<uint8_t> QueryArtwork(const std::string& device_ip, uint8_t device_number,
                                  uint32_t artwork_id, uint8_t track_slot, uint8_t track_type,
                                  const RemoteDbOptions& options = {});

}  // namespace prolink
