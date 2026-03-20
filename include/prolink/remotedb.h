#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <optional>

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

/// Query track metadata from a CDJ's remote database.
/// device_ip: IP address of the CDJ
/// device_number: our device number (e.g. 0x07)
/// track_id: from StatusInfo::track_id
/// track_slot: from StatusInfo::track_slot (1=CD, 2=SD, 3=USB, 4=collection)
/// track_type: from StatusInfo::track_type (1=rekordbox)
std::optional<TrackMetadata> QueryTrackMetadata(
    const std::string& device_ip,
    uint8_t device_number,
    uint32_t track_id,
    uint8_t track_slot,
    uint8_t track_type);

/// Query artwork from a CDJ's remote database.
/// Returns JPEG or PNG image data, or empty vector on failure.
std::vector<uint8_t> QueryArtwork(
    const std::string& device_ip,
    uint8_t device_number,
    uint32_t artwork_id,
    uint8_t track_slot,
    uint8_t track_type);

} // namespace prolink
