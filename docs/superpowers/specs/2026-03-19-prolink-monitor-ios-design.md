# ProLink Monitor — iOS App Design Spec

## Overview

An iOS app for bridging Pioneer DJ Link networks and MIDI — inspired by [Pamela's Disco](https://busycircuits.com/pages/alm049) (Eurorack DJ Link clock module), but for iOS MIDI devices. Monitors real-time beat, BPM, and device status from CDJs and mixers. Provides bidirectional MIDI: outputs MIDI clock, beat triggers, and bar triggers synced to DJ master, and accepts MIDI clock input from iOS sources to drive a virtual CDJ as tempo master on the DJ Link network.

**Target:** iPhone + iPad (universal), iOS 17+, SwiftUI
**Repo:** Separate repository (`prolink-monitor`), references `prolink-cpp` as a git submodule
**Modes:**
- **Monitor** — passive read-only, no network broadcast
- **MIDI Out** — sends MIDI clock derived from DJ Link master
- **MIDI In → DJ Master** — receives MIDI clock from iOS sources, becomes tempo master on DJ Link network (requires network broadcast)

## Use Cases

- **Stage/lighting tech** — glanceable BPM and beat phase for syncing lighting rigs
- **DJ booth companion** — second screen showing all deck states next to the mixer
- **VJ/visual artist** — tempo and beat tracking + MIDI output to drive synths and visuals
- **Synth/DAW integration** — use an iOS synth or DAW as tempo master, sync CDJs to it

## Architecture

### Approach: Swift Package wrapping C++ via C bridge

```
prolink-monitor/
├── Package.swift
├── Sources/
│   ├── ProlinkBridge/              # C bridging layer
│   │   ├── include/
│   │   │   └── prolink_bridge.h    # C API (~50 functions)
│   │   └── prolink_bridge.cpp      # C++ → C wrappers
│   ├── ProlinkKit/                 # Swift wrapper framework
│   │   ├── ProlinkSession.swift    # Main session manager
│   │   ├── Models.swift            # Swift structs (Beat, Status, Device)
│   │   ├── MIDIClockOutput.swift   # CoreMIDI virtual source (DJ→MIDI)
│   │   └── MIDIClockInput.swift    # CoreMIDI source listener (MIDI→DJ)
│   └── ProlinkMonitor/            # SwiftUI app
│       ├── App/
│       │   └── ProlinkMonitorApp.swift
│       ├── Views/
│       │   ├── DashboardView.swift       # Main monitor screen
│       │   ├── MIDISourcesView.swift     # MIDI input source picker
│       │   ├── DeviceCardView.swift
│       │   ├── BeatIndicatorView.swift
│       │   ├── BPMDisplayView.swift
│       │   └── DeviceListView.swift
│       ├── ViewModels/
│       │   ├── MonitorViewModel.swift
│       │   └── MIDISourcesViewModel.swift
│       └── Assets.xcassets
├── prolink-cpp/                    # Git submodule
└── README.md
```

### Data Flow

**DJ Link → MIDI Out (monitor mode):**
```
CDJ Network → UDP (ports 50000-50002) → prolink-cpp Session (C++)
  → C bridge callbacks → ProlinkKit Swift closures
  → Main thread dispatch + 60fps throttle → SwiftUI views
  → MIDIClockOutput → CoreMIDI virtual source → iOS synth apps
```

**MIDI In → DJ Link (master mode):**
```
iOS synth/DAW → CoreMIDI → MIDIClockInput
  → Derives BPM from clock interval (24 ppqn)
  → ProlinkSession.SetTempo() / SetPlaying() / SetBeat() via C bridge
  → prolink-cpp BeatLoop/StatusLoop/AnnounceLoop send packets (send_beats=true, send_status=true, send_announces=true)
  → CDJs see virtual CDJ as tempo master
```
Master mode relies on prolink-cpp's built-in BeatLoop for sending beats at the correct tempo. MIDIClockInput calls `SetTempo()` when BPM changes, `SetPlaying()` on Start/Stop, and `SetBeat()` every 24 clocks to keep `beat_within_bar` aligned. The absolute beat number is a rolling counter starting from 0. `send_beats` is true so BeatLoop handles timing; `SendBeat()` is NOT called manually (avoids double-sends).

### C Bridge Layer

The C bridge exposes prolink-cpp's Session API as plain C functions callable from Swift.

**Lifecycle:**
- `prolink_session_create(config)` → `prolink_session_t*`
- `prolink_session_destroy(session)`
- `prolink_session_start(session)` → `bool`
- `prolink_session_stop(session)`
- `prolink_session_get_last_error(session)` → `const char*`

**Callbacks:**
- `prolink_set_beat_callback(session, callback, context)`
- `prolink_set_status_callback(session, callback, context)`
- `prolink_set_device_event_callback(session, callback, context)`

**Queries:**
- `prolink_get_devices(session, buffer, max_count)` → `int` (actual count)
- `prolink_get_tempo_master(session, out_status)` → `bool` (false if no master)

**State control (for MIDI In → master mode):**
- `prolink_set_tempo(session, bpm)`
- `prolink_set_playing(session, playing)`
- `prolink_set_master(session, master)`
- `prolink_set_synced(session, synced)`
- `prolink_set_beat(session, beat, beat_within_bar)`
- `prolink_send_beat(session)`
- `prolink_request_master_role(session)`

**C structs** mirror C++ structs with plain C types:

```c
typedef struct {
    uint8_t  device_number;
    char     device_name[20];
    uint32_t bpm;           // BPM * 100, matches C++ uint32_t
    uint32_t pitch;         // Raw pitch value, neutral = 0x100000
    uint8_t  beat_within_bar;
    uint32_t next_beat_ms;
    uint32_t next_bar_ms;
} prolink_beat_info;

typedef struct {
    uint8_t  device_number;
    char     device_name[20];
    uint32_t bpm;           // BPM * 100, UINT32_MAX if no track
    bool     has_bpm;       // false when C++ optional is nullopt
    uint32_t pitch;
    uint32_t beat;          // Absolute beat number, UINT32_MAX if unknown
    bool     has_beat;      // false when C++ optional is nullopt
    uint8_t  beat_within_bar;
    uint8_t  master_handoff_to;
    bool     is_master;
    bool     is_synced;
    bool     is_playing;
} prolink_status_info;

typedef struct {
    uint8_t  device_number;
    uint8_t  device_type;   // 0x01=CDJ, 0x03=Mixer, 0x04=Rekordbox
    char     device_name[20];
    uint8_t  ip_address[4];
    uint8_t  mac_address[6];
} prolink_device_info;

typedef struct {
    const char* bind_address;       // NULL for default (0.0.0.0)
    const char* device_ip;          // Required for master mode
    const char* broadcast_address;  // Required for master mode
    const char* announce_address;   // NULL defaults to broadcast_address
    uint8_t  mac_address[6];        // Required for master mode
    uint8_t  device_number;         // Default: 0x07
    const char* device_name;        // Default: "ProLink Monitor"
    uint32_t device_expiry_ms;      // Default: 4000
    bool     send_beats;            // false for monitor, true for master mode
    bool     send_status;           // false for monitor, true for master mode
    bool     send_announces;        // false for monitor, true for master mode
    bool     follow_master;         // false in both modes (monitor reads passively; master IS the master)
    double   tempo_bpm;             // Initial tempo for master mode
    void (*log_callback)(const char* message, void* context);
    void*    log_context;
} prolink_config;
```

### ProlinkKit (Swift Wrapper)

`ProlinkSession` class:
- Creates and manages the C bridge session
- Converts C structs to Swift value types (checks `has_bpm`/`has_beat` for optionals)
- Dispatches callbacks to main thread
- Coalesces updates to 60fps maximum
- Exposes state via `@Observable` for SwiftUI
- Supports two modes: monitor (passive) and master (active, for MIDI In)

`MIDIClockOutput` class (DJ → MIDI):
- Creates a virtual MIDI source via `MIDISourceCreate` named "ProLink Monitor"
- On each beat callback, starts a high-resolution timer (`mach_absolute_time`)
- Interpolates 24 evenly-spaced MIDI Clock (0xF8) messages between beats
- Sends MIDI Start (0xFA) when master starts playing
- Sends MIDI Stop (0xFC) when master stops playing
- Sends MIDI Song Position Pointer (0xF2) mapping beat position
- **Beat trigger:** sends configurable MIDI note (default: C1) on each beat
- **Bar trigger:** sends configurable MIDI note (default: C2) on beat 1 of each bar (downbeat)
- **Clock rate:** configurable pulse rate for the clock output, labeled in musical terms:
  - 24ppqn (default) — standard MIDI clock, 24 pulses per quarter note
  - 1/4 — one pulse per beat (quarter notes)
  - 1/8 — two pulses per beat (eighth notes)
  - 1/16 — four pulses per beat (sixteenths)
  - 1/32 — eight pulses per beat (32nds)
  - 12ppqn — half-resolution clock
- **Resync:** method to realign clock phase to the next DJ Link downbeat. Resets the interpolation timer and sends a Song Position Pointer to snap MIDI clients back to the correct bar position.
- Runs on a high-priority dispatch queue for timing accuracy
- Toggle on/off from UI

`MIDIClockInput` class (MIDI → DJ):
- Listens for available MIDI sources via `MIDIClientCreate` + notification callbacks
- User selects a source from the MIDI Sources screen
- Connects to selected source via `MIDIPortConnectSource`
- Receives MIDI Clock (0xF8) messages — measures interval between clocks
- Derives BPM: `60.0 / (avg_interval_seconds * 24.0)`
- Tracks MIDI Start/Stop for play state
- Feeds derived BPM and beat position to ProlinkSession in master mode
- Uses rolling average of up to 24 intervals for stable BPM

### MonitorViewModel (@Observable)

Published properties:
- `devices: [DeviceState]` — all discovered devices with current status
- `masterBPM: Double?` — current master tempo
- `masterDeviceNumber: UInt8?` — which device is master
- `masterBeatWithinBar: UInt8` — current beat position (1-4)
- `isMIDIOutEnabled: Bool` — MIDI clock output toggle
- `midiClientCount: Int` — number of connected MIDI destinations
- `clockRate: ClockRate` — .quarter, .eighth, .sixteenth, .thirtySecond, .ppqn12, .ppqn24
- `connectionState: ConnectionState` — .noNetwork, .listening, .connected
- Methods: `resync()` — realigns MIDI clock to next downbeat

### MIDISourcesViewModel (@Observable)

Published properties:
- `availableSources: [MIDISourceInfo]` — name, ID, connected status
- `selectedSource: MIDISourceInfo?` — currently connected source
- `derivedBPM: Double?` — BPM calculated from incoming MIDI clock
- `isReceivingClock: Bool` — true when clock messages are flowing
- `isMasterMode: Bool` — whether we're broadcasting as DJ Link master

## UI Design

### Visual Style
- **Dark/club-ready** — pure black background (#000), high contrast
- Cards: #1A1A1A with colored left borders
- Typography: SF Pro, light weight for numbers, tabular-nums for BPM
- Device colors: stable per device number (red=#FF3B30, orange=#FF9F0A, green=#30D158, purple=#5E5CE6)
- Status badges: Master (red), Sync (green), Play (blue), Idle (grey outline)
- Beat indicators: colored dots with glow on active beat

### Navigation

**Tab bar** with two tabs:
1. **Monitor** — the main dashboard (default)
2. **MIDI Sources** — MIDI input source picker and master mode

### Screen 1: Monitor Dashboard (iPhone — Stacked Cards)
1. **Master BPM hero** — large BPM readout, master device label, MIDI Out toggle
2. **Beat indicator** — 4 dots, active beat glows in master's color
3. **Device cards** — vertical scrollable list, each card shows:
   - Artwork placeholder (56×56, vinyl icon for v1)
   - Device name + model
   - Status badges (M/SYNC/PLAY)
   - Per-device beat dots
   - BPM readout

### Screen 1: Monitor Dashboard (iPad — 2-Column Grid)
- Master hero spans full width
- Device cards in 2-column grid
- Same card design as iPhone, more room for info

### Screen 2: MIDI Sources
- **Header:** "MIDI Sources" with connection status
- **Source list:** all available CoreMIDI sources on the device
  - Each row: source name, app name, connection indicator
  - Tap to connect/disconnect
- **Status section** (when connected):
  - Derived BPM from incoming clock
  - Clock activity indicator (pulsing when receiving)
  - Beat position dots
- **Master mode toggle:**
  - "Broadcast as DJ Link Master" switch
  - When enabled: requires network config (device IP, broadcast address)
  - Warning: "This will make your device visible as a CDJ on the network"
  - Shows status: "Broadcasting at 125.00 BPM" when active

### Screen States
1. **No network** — "Connect to a network with Pioneer gear"
2. **Listening** — "Listening for devices..." with pulsing dot animation
3. **Devices found** — Full dashboard
4. **Device offline** — Card dims, removed after expiry timeout

### MIDI Out UI (on Monitor tab)
- Small MIDI icon/toggle on master hero section
- When enabled: "MIDI" badge + connected client count
- When disabled: greyed out icon
- **Resync button** — tap to realign MIDI clock to next DJ downbeat. Visible when MIDI out is enabled. Brief flash animation on tap.
- **Clock rate picker** — compact segmented control or menu: x1 / x2 / x4 / x8 / x12 / x24. Defaults to x24. Visible when MIDI out is enabled.
- **Beat/bar trigger config** — accessible via long-press or settings sheet on MIDI icon:
  - Beat trigger note (default C1) and MIDI channel
  - Bar trigger note (default C2) and MIDI channel
  - Enable/disable each independently

## Data Handling

### BPM Display
- C++ stores BPM as `uint32_t` (value × 100)
- C bridge uses `uint32_t` with `has_bpm` bool for optional fields
- Swift converts: `Double(bpm) / 100.0`, nil when `has_bpm == false`
- Display: `%.2f` format, "—" when nil
- Effective BPM: `(bpm / 100.0) * (pitch / 1048576.0)`
- Show pitch percentage only when != 0.00%

### Device Lifecycle
- New device: card animates in (fade + slide)
- Device expires (4s no packets): card dims, then removes
- Device updates: in-place update, BPM change gets brief highlight flash

### Device Colors
Stable assignment by device number:
- 1 → red (#FF3B30)
- 2 → orange (#FF9F0A)
- 3 → green (#30D158)
- 4 → purple (#5E5CE6)
- 5+ → cycling through palette
- Mixers → purple (#5E5CE6)

### Threading
- prolink-cpp callbacks arrive on C++ worker threads
- ProlinkKit dispatches to main thread once
- 60fps coalescing prevents UI overload
- MIDIClockOutput: high-priority dispatch queue, uses `mach_absolute_time` for interpolating 24 ppqn between beat callbacks
- MIDIClockInput: CoreMIDI callback thread → derives BPM → calls C bridge setters

## Error Handling

- **UDP bind failure** — banner: "Unable to listen — another app may be using the DJ Link ports". Consider `SO_REUSEPORT` to coexist with other DJ Link apps.
- **No retry loop** — user resolves, app tries again on next launch
- **iOS Local Network permission** — `NSLocalNetworkUsageDescription` in Info.plist, system handles prompt
- **iOS UDP broadcast reception** — validate in prototype that passive UDP listening works reliably on iOS Wi-Fi. May need `NWPathMonitor` to detect network state changes.
- **Beat within bar = 0** — no beat dot highlighted
- **Device name padding** — trim null bytes and whitespace in Swift conversion
- **MIDI In master mode** — if network config is incomplete (no device_ip), disable the master toggle with explanation

## Performance

- **Max 8 tracked devices** (practical DJ Link limit)
- **60fps UI throttle** — coalesce intermediate beats
- **Keep screen awake** — `UIApplication.shared.isIdleTimerDisabled = true` while session active
- **MIDI clock output timing** — high-priority queue, `mach_absolute_time` based timer interpolates 24 pulses per beat. Beat callback provides the anchor; timer handles the subdivision.
- **MIDI clock input BPM** — rolling average of up to 24 inter-clock intervals for stable readout

## Future Enhancements (Not in v1)

- **Track info + artwork** — requires remotedb protocol implementation in prolink-cpp
- **Device detail screen** — tap card for full-screen view
- **Settings screen** — manual network config, display preferences
- **Background audio session** — keep MIDI clock running when app backgrounded
- **Network MIDI** — expose MIDI clock to other devices on the network

## Dependencies

- **prolink-cpp** — git submodule, compiled as Swift Package C++ target
- **CoreMIDI** — iOS framework, no external dependency
- **No third-party packages** in v1

## iOS Configuration

**Info.plist entries:**
- `NSLocalNetworkUsageDescription` — "ProLink Monitor connects to Pioneer DJ equipment on your local network"

**Capabilities:**
- Background Modes: none in v1 (foreground only)
- No special entitlements needed for passive UDP listening
- Master mode (active broadcast) may require multicast entitlement from Apple — validate during development; if needed, file entitlement request with "DJ Link protocol interoperability" justification

**Minimum deployment:** iOS 17.0

## Open Questions / Prototype Spikes

1. **iOS UDP broadcast reception** — validate that `SO_BROADCAST` + `bind()` on ports 50000-50002 works reliably on iOS for passive listening without special entitlements
2. **Multicast entitlement** — confirm whether master mode (sending UDP broadcasts) requires the `com.apple.developer.networking.multicast` entitlement, or if subnet-directed broadcast is sufficient
3. **MIDI clock jitter** — prototype the `mach_absolute_time` interpolation approach and measure jitter under UI load to confirm it stays within acceptable bounds for musical sync
