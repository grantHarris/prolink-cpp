# ProLink Monitor iOS App — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build an iOS app that monitors Pioneer DJ Link networks and provides bidirectional MIDI clock bridging, inspired by Pamela's Disco.

**Architecture:** Swift Package with three targets — ProlinkBridge (C wrapper around prolink-cpp), ProlinkKit (Swift framework with session management and CoreMIDI), and ProlinkMonitor (SwiftUI app). prolink-cpp included as a git submodule.

**Tech Stack:** C++17, C bridge, Swift 5.9+, SwiftUI, CoreMIDI, iOS 17+

**Spec:** `docs/superpowers/specs/2026-03-19-prolink-monitor-ios-design.md` (in prolink-cpp repo)

---

## Task 1: Project Scaffolding

**Files:**
- Create: `prolink-monitor/Package.swift`
- Create: `prolink-monitor/.gitignore`
- Create: `prolink-monitor/Sources/ProlinkBridge/include/prolink_bridge.h` (stub)
- Create: `prolink-monitor/Sources/ProlinkBridge/prolink_bridge.cpp` (stub)
- Create: `prolink-monitor/Sources/ProlinkKit/Models.swift` (stub)
- Create: `prolink-monitor/Sources/ProlinkMonitor/App/ProlinkMonitorApp.swift` (stub)

- [ ] **Step 1: Create the repo directory**

```bash
mkdir -p ~/projects/prolink-monitor
cd ~/projects/prolink-monitor
git init
```

- [ ] **Step 2: Add prolink-cpp as a git submodule**

```bash
cd ~/projects/prolink-monitor
git submodule add ../prolink-cpp prolink-cpp
```

Note: If the submodule path doesn't work as a relative path, use the absolute path or a remote URL. The goal is to have `prolink-monitor/prolink-cpp/` containing the full prolink-cpp repo.

- [ ] **Step 3: Create `.gitignore`**

```gitignore
.DS_Store
.build/
.swiftpm/
*.xcodeproj
*.xcworkspace
DerivedData/
.superpowers/
```

- [ ] **Step 4: Create `Package.swift`**

```swift
// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "ProlinkMonitor",
    platforms: [.iOS(.v17)],
    products: [
        .library(name: "ProlinkKit", targets: ["ProlinkKit"]),
    ],
    targets: [
        // C++ library compiled from source
        .target(
            name: "ProlinkCpp",
            path: "prolink-cpp",
            sources: ["src/prolink.cpp"],
            publicHeadersPath: "include",
            cxxSettings: [
                .headerSearchPath("include"),
                .define("_POSIX_C_SOURCE", to: "200809L"),
            ]
        ),
        // C bridge between C++ and Swift
        .target(
            name: "ProlinkBridge",
            dependencies: ["ProlinkCpp"],
            path: "Sources/ProlinkBridge",
            publicHeadersPath: "include",
            cxxSettings: [
                .headerSearchPath("../../prolink-cpp/include"),
            ]
        ),
        // Swift wrapper framework
        .target(
            name: "ProlinkKit",
            dependencies: ["ProlinkBridge"],
            path: "Sources/ProlinkKit"
        ),
    ]
)
```

Note: The SwiftUI app target is NOT in Package.swift — it will be built via an Xcode project that depends on the ProlinkKit package. This is standard for iOS apps with Swift Package dependencies.

- [ ] **Step 5: Create stub bridge header**

Create `Sources/ProlinkBridge/include/prolink_bridge.h`:

```c
#ifndef PROLINK_BRIDGE_H
#define PROLINK_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Opaque session handle
typedef struct prolink_session_t prolink_session_t;

// Placeholder — will be filled in Task 2
prolink_session_t* prolink_session_create_default(void);
void prolink_session_destroy(prolink_session_t* session);

#ifdef __cplusplus
}
#endif

#endif // PROLINK_BRIDGE_H
```

- [ ] **Step 6: Create stub bridge implementation**

Create `Sources/ProlinkBridge/prolink_bridge.cpp`:

```cpp
#include "prolink_bridge.h"
#include "prolink/prolink.h"

struct prolink_session_t {
    prolink::Session* session;
    prolink::Config config;
};

prolink_session_t* prolink_session_create_default(void) {
    auto* s = new prolink_session_t();
    s->config.send_beats = false;
    s->config.send_status = false;
    s->config.send_announces = false;
    s->session = new prolink::Session(s->config);
    return s;
}

void prolink_session_destroy(prolink_session_t* session) {
    if (session) {
        delete session->session;
        delete session;
    }
}
```

- [ ] **Step 7: Create stub Swift model**

Create `Sources/ProlinkKit/Models.swift`:

```swift
import Foundation

/// Beat information from a DJ Link device.
public struct Beat: Sendable {
    public let deviceNumber: UInt8
    public let deviceName: String
    public let bpm: Double
    public let pitch: Double
    public let beatWithinBar: UInt8
    public let nextBeatMs: UInt32
    public let nextBarMs: UInt32

    public var effectiveBPM: Double {
        bpm * pitch
    }
}

/// CDJ status information.
public struct Status: Sendable {
    public let deviceNumber: UInt8
    public let deviceName: String
    public let bpm: Double?
    public let pitch: Double
    public let beat: UInt32?
    public let beatWithinBar: UInt8
    public let isMaster: Bool
    public let isSynced: Bool
    public let isPlaying: Bool

    public var effectiveBPM: Double? {
        guard let bpm else { return nil }
        return bpm * pitch
    }
}

/// Discovered device on the DJ Link network.
public struct Device: Identifiable, Sendable {
    public let deviceNumber: UInt8
    public let deviceType: UInt8
    public let deviceName: String
    public let ipAddress: String
    public var id: UInt8 { deviceNumber }

    public var isPlayer: Bool { deviceType == 0x01 }
    public var isMixer: Bool { deviceType == 0x03 }
}

/// Device lifecycle event.
public enum DeviceEventKind {
    case seen, updated, expired
}
```

- [ ] **Step 8: Create stub app entry point**

Create `Sources/ProlinkMonitor/App/ProlinkMonitorApp.swift`:

```swift
import SwiftUI

@main
struct ProlinkMonitorApp: App {
    var body: some Scene {
        WindowGroup {
            Text("ProLink Monitor")
                .foregroundStyle(.white)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(.black)
        }
    }
}
```

- [ ] **Step 9: Verify the package builds**

```bash
cd ~/projects/prolink-monitor
swift build 2>&1
```

Expected: Build succeeds (or at least the library targets compile). The app target needs Xcode.

- [ ] **Step 10: Commit**

```bash
git add -A
git commit -m "Initial project scaffolding with Package.swift and stubs"
```

---

## Task 2: C Bridge Layer — Full API

**Files:**
- Modify: `Sources/ProlinkBridge/include/prolink_bridge.h`
- Modify: `Sources/ProlinkBridge/prolink_bridge.cpp`

- [ ] **Step 1: Define C structs and full API in header**

Replace `Sources/ProlinkBridge/include/prolink_bridge.h` with:

```c
#ifndef PROLINK_BRIDGE_H
#define PROLINK_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- C structs mirroring C++ types ---

typedef struct {
    uint8_t  device_number;
    char     device_name[20];
    uint32_t bpm;            // BPM * 100
    uint32_t pitch;          // Raw pitch, neutral = 0x100000
    uint8_t  beat_within_bar;
    uint32_t next_beat_ms;
    uint32_t next_bar_ms;
} prolink_beat_info;

typedef struct {
    uint8_t  device_number;
    char     device_name[20];
    uint32_t bpm;            // BPM * 100, UINT32_MAX if unavailable
    bool     has_bpm;
    uint32_t pitch;
    uint32_t beat;           // UINT32_MAX if unavailable
    bool     has_beat;
    uint8_t  beat_within_bar;
    uint8_t  master_handoff_to;
    bool     is_master;
    bool     is_synced;
    bool     is_playing;
} prolink_status_info;

typedef struct {
    uint8_t  device_number;
    uint8_t  device_type;    // 0x01=CDJ, 0x03=Mixer, 0x04=Rekordbox
    char     device_name[20];
    uint8_t  ip_address[4];
    uint8_t  mac_address[6];
} prolink_device_info;

typedef struct {
    uint8_t  event_type;     // 0=seen, 1=updated, 2=expired
    prolink_device_info device;
} prolink_device_event;

typedef struct {
    const char* bind_address;       // NULL = "0.0.0.0"
    const char* device_ip;          // Required for master mode
    const char* broadcast_address;  // Required for master mode
    const char* announce_address;   // NULL defaults to broadcast_address
    uint8_t  mac_address[6];
    uint8_t  device_number;         // Default: 0x07
    const char* device_name;        // Default: "ProLink Monitor"
    uint32_t device_expiry_ms;      // Default: 4000
    bool     send_beats;
    bool     send_status;
    bool     send_announces;
    bool     follow_master;
    bool     playing;
    bool     master;
    double   tempo_bpm;
    void (*log_callback)(const char* message, void* context);
    void*    log_context;
} prolink_config;

// --- Opaque session handle ---
typedef struct prolink_session_t prolink_session_t;

// --- Callback types ---
typedef void (*prolink_beat_callback)(const prolink_beat_info* info, void* context);
typedef void (*prolink_status_callback)(const prolink_status_info* info, void* context);
typedef void (*prolink_device_event_callback)(const prolink_device_event* event, void* context);

// --- Lifecycle ---
prolink_session_t* prolink_session_create(const prolink_config* config);
prolink_session_t* prolink_session_create_default(void);
void prolink_session_destroy(prolink_session_t* session);
bool prolink_session_start(prolink_session_t* session);
void prolink_session_stop(prolink_session_t* session);
const char* prolink_session_get_last_error(prolink_session_t* session);

// --- Callbacks ---
void prolink_set_beat_callback(prolink_session_t* session,
                               prolink_beat_callback callback, void* context);
void prolink_set_status_callback(prolink_session_t* session,
                                 prolink_status_callback callback, void* context);
void prolink_set_device_event_callback(prolink_session_t* session,
                                       prolink_device_event_callback callback,
                                       void* context);

// --- Queries ---
int prolink_get_devices(prolink_session_t* session,
                        prolink_device_info* buffer, int max_count);
bool prolink_get_tempo_master(prolink_session_t* session,
                              prolink_status_info* out_status);

// --- State control (for master mode) ---
void prolink_set_tempo(prolink_session_t* session, double bpm);
void prolink_set_playing(prolink_session_t* session, bool playing);
void prolink_set_master(prolink_session_t* session, bool master);
void prolink_set_synced(prolink_session_t* session, bool synced);
void prolink_set_beat(prolink_session_t* session, uint32_t beat,
                      uint8_t beat_within_bar);
void prolink_send_beat(prolink_session_t* session);
void prolink_request_master_role(prolink_session_t* session);

#ifdef __cplusplus
}
#endif

#endif // PROLINK_BRIDGE_H
```

- [ ] **Step 2: Implement the full bridge**

Replace `Sources/ProlinkBridge/prolink_bridge.cpp` with the full implementation. Key patterns:

```cpp
#include "prolink_bridge.h"
#include "prolink/prolink.h"
#include <cstring>
#include <string>

struct prolink_session_t {
    prolink::Session* session = nullptr;
    prolink::Config config;
    std::string last_error;

    // Callback storage
    prolink_beat_callback beat_cb = nullptr;
    void* beat_ctx = nullptr;
    prolink_status_callback status_cb = nullptr;
    void* status_ctx = nullptr;
    prolink_device_event_callback device_event_cb = nullptr;
    void* device_event_ctx = nullptr;
};

// --- Helpers to convert C++ structs to C structs ---

static void copy_device_name(char dst[20], const std::string& src) {
    std::memset(dst, 0, 20);
    std::memcpy(dst, src.c_str(), std::min(src.size(), (size_t)19));
}

static prolink_beat_info to_c_beat(const prolink::BeatInfo& b) {
    prolink_beat_info info;
    std::memset(&info, 0, sizeof(info));
    info.device_number = b.device_number;
    copy_device_name(info.device_name, b.device_name);
    info.bpm = b.bpm;
    info.pitch = b.pitch;
    info.beat_within_bar = b.beat_within_bar;
    info.next_beat_ms = b.next_beat_ms;
    info.next_bar_ms = b.next_bar_ms;
    return info;
}

static prolink_status_info to_c_status(const prolink::StatusInfo& s) {
    prolink_status_info info;
    std::memset(&info, 0, sizeof(info));
    info.device_number = s.device_number;
    copy_device_name(info.device_name, s.device_name);
    info.has_bpm = s.bpm.has_value();
    info.bpm = s.bpm.value_or(UINT32_MAX);
    info.pitch = s.pitch;
    info.has_beat = s.beat.has_value();
    info.beat = s.beat.value_or(UINT32_MAX);
    info.beat_within_bar = s.beat_within_bar;
    info.master_handoff_to = s.master_handoff_to;
    info.is_master = s.is_master;
    info.is_synced = s.is_synced;
    info.is_playing = s.is_playing;
    return info;
}

static prolink_device_info to_c_device(const prolink::DeviceInfo& d) {
    prolink_device_info info;
    std::memset(&info, 0, sizeof(info));
    info.device_number = d.device_number;
    info.device_type = d.device_type;
    copy_device_name(info.device_name, d.device_name);
    // Parse IP string "A.B.C.D" into 4 bytes
    unsigned int a, b, c, dd;
    if (std::sscanf(d.ip_address.c_str(), "%u.%u.%u.%u", &a, &b, &c, &dd) == 4) {
        info.ip_address[0] = (uint8_t)a;
        info.ip_address[1] = (uint8_t)b;
        info.ip_address[2] = (uint8_t)c;
        info.ip_address[3] = (uint8_t)dd;
    }
    std::memcpy(info.mac_address, d.mac_address.data(), 6);
    return info;
}

// --- Lifecycle ---

static prolink::Config config_from_c(const prolink_config* c) {
    prolink::Config cfg;
    if (c->bind_address) cfg.bind_address = c->bind_address;
    if (c->device_ip) cfg.device_ip = c->device_ip;
    if (c->broadcast_address) cfg.broadcast_address = c->broadcast_address;
    if (c->announce_address) cfg.announce_address = c->announce_address;
    else if (c->broadcast_address) cfg.announce_address = c->broadcast_address;
    std::memcpy(cfg.mac_address.data(), c->mac_address, 6);
    cfg.device_number = c->device_number ? c->device_number : 0x07;
    if (c->device_name) cfg.device_name = c->device_name;
    else cfg.device_name = "ProLink Monitor";
    cfg.device_timeout = std::chrono::milliseconds(
        c->device_expiry_ms ? c->device_expiry_ms : 4000);
    cfg.send_beats = c->send_beats;
    cfg.send_status = c->send_status;
    cfg.send_announces = c->send_announces;
    cfg.follow_master = c->follow_master;
    cfg.playing = c->playing;
    cfg.master = c->master;
    cfg.tempo_bpm = c->tempo_bpm > 0 ? c->tempo_bpm : 120.0;
    if (c->log_callback) {
        auto log_cb = c->log_callback;
        auto log_ctx = c->log_context;
        cfg.log_callback = [log_cb, log_ctx](const std::string& msg) {
            log_cb(msg.c_str(), log_ctx);
        };
    }
    return cfg;
}

prolink_session_t* prolink_session_create(const prolink_config* config) {
    auto* s = new prolink_session_t();
    s->config = config_from_c(config);
    s->session = new prolink::Session(s->config);
    return s;
}

prolink_session_t* prolink_session_create_default(void) {
    auto* s = new prolink_session_t();
    s->config.send_beats = false;
    s->config.send_status = false;
    s->config.send_announces = false;
    s->session = new prolink::Session(s->config);
    return s;
}

void prolink_session_destroy(prolink_session_t* session) {
    if (session) {
        if (session->session) {
            session->session->Stop();
            delete session->session;
        }
        delete session;
    }
}

bool prolink_session_start(prolink_session_t* session) {
    if (!session || !session->session) return false;
    bool ok = session->session->Start();
    if (!ok) {
        session->last_error = session->session->GetLastError();
    }
    return ok;
}

void prolink_session_stop(prolink_session_t* session) {
    if (session && session->session) {
        session->session->Stop();
    }
}

const char* prolink_session_get_last_error(prolink_session_t* session) {
    if (!session) return "";
    return session->last_error.c_str();
}

// --- Callbacks ---

void prolink_set_beat_callback(prolink_session_t* session,
                               prolink_beat_callback callback, void* context) {
    if (!session || !session->session) return;
    session->beat_cb = callback;
    session->beat_ctx = context;
    if (callback) {
        auto cb = callback;
        auto ctx = context;
        session->session->SetBeatCallback([cb, ctx](const prolink::BeatInfo& beat) {
            auto info = to_c_beat(beat);
            cb(&info, ctx);
        });
    } else {
        session->session->SetBeatCallback(nullptr);
    }
}

void prolink_set_status_callback(prolink_session_t* session,
                                 prolink_status_callback callback, void* context) {
    if (!session || !session->session) return;
    session->status_cb = callback;
    session->status_ctx = context;
    if (callback) {
        auto cb = callback;
        auto ctx = context;
        session->session->SetStatusCallback(
            [cb, ctx](const prolink::StatusInfo& status) {
                auto info = to_c_status(status);
                cb(&info, ctx);
            });
    } else {
        session->session->SetStatusCallback(nullptr);
    }
}

void prolink_set_device_event_callback(prolink_session_t* session,
                                       prolink_device_event_callback callback,
                                       void* context) {
    if (!session || !session->session) return;
    session->device_event_cb = callback;
    session->device_event_ctx = context;
    if (callback) {
        auto cb = callback;
        auto ctx = context;
        session->session->SetDeviceEventCallback(
            [cb, ctx](const prolink::DeviceEvent& event) {
                prolink_device_event e;
                std::memset(&e, 0, sizeof(e));
                e.event_type = static_cast<uint8_t>(event.type);
                e.device = to_c_device(event.device);
                cb(&e, ctx);
            });
    } else {
        session->session->SetDeviceEventCallback(nullptr);
    }
}

// --- Queries ---

int prolink_get_devices(prolink_session_t* session,
                        prolink_device_info* buffer, int max_count) {
    if (!session || !session->session || !buffer || max_count <= 0) return 0;
    auto devices = session->session->GetDevices();
    int count = std::min((int)devices.size(), max_count);
    for (int i = 0; i < count; i++) {
        buffer[i] = to_c_device(devices[i]);
    }
    return count;
}

bool prolink_get_tempo_master(prolink_session_t* session,
                              prolink_status_info* out_status) {
    if (!session || !session->session || !out_status) return false;
    auto master = session->session->GetTempoMaster();
    if (!master.has_value()) return false;
    *out_status = to_c_status(master.value());
    return true;
}

// --- State control ---

void prolink_set_tempo(prolink_session_t* session, double bpm) {
    if (session && session->session) session->session->SetTempo(bpm);
}

void prolink_set_playing(prolink_session_t* session, bool playing) {
    if (session && session->session) session->session->SetPlaying(playing);
}

void prolink_set_master(prolink_session_t* session, bool master) {
    if (session && session->session) session->session->SetMaster(master);
}

void prolink_set_synced(prolink_session_t* session, bool synced) {
    if (session && session->session) session->session->SetSynced(synced);
}

void prolink_set_beat(prolink_session_t* session, uint32_t beat,
                      uint8_t beat_within_bar) {
    if (session && session->session) session->session->SetBeat(beat, beat_within_bar);
}

void prolink_send_beat(prolink_session_t* session) {
    if (session && session->session) session->session->SendBeat();
}

void prolink_request_master_role(prolink_session_t* session) {
    if (session && session->session) session->session->RequestMasterRole();
}
```

- [ ] **Step 3: Build and verify**

```bash
cd ~/projects/prolink-monitor
swift build 2>&1
```

Expected: Compiles successfully.

- [ ] **Step 4: Commit**

```bash
git add -A
git commit -m "feat: complete C bridge layer wrapping prolink-cpp API"
```

---

## Task 3: ProlinkKit — Swift Session Wrapper

**Files:**
- Modify: `Sources/ProlinkKit/Models.swift`
- Create: `Sources/ProlinkKit/ProlinkSession.swift`

- [ ] **Step 1: Update Models.swift with complete types**

Add `ConnectionState`, `DeviceState`, and `ClockRate`:

```swift
/// Connection state for the monitor.
public enum ConnectionState: Sendable {
    case noNetwork
    case listening
    case connected
}

/// Clock rate for MIDI output.
public enum ClockRate: String, CaseIterable, Sendable {
    case ppqn24 = "24ppqn"
    case ppqn12 = "12ppqn"
    case quarter = "1/4"
    case eighth = "1/8"
    case sixteenth = "1/16"
    case thirtySecond = "1/32"

    /// Number of MIDI clock pulses per beat at this rate.
    public var pulsesPerBeat: Int {
        switch self {
        case .ppqn24: return 24
        case .ppqn12: return 12
        case .quarter: return 1
        case .eighth: return 2
        case .sixteenth: return 4
        case .thirtySecond: return 8
        }
    }
}

/// Combined device state for UI display.
public struct DeviceState: Identifiable, Sendable {
    public let device: Device
    public var status: Status?
    public var lastBeat: Beat?
    public var isOnline: Bool = true
    public var id: UInt8 { device.deviceNumber }
}

/// Device color palette.
public enum DeviceColor {
    public static func color(for deviceNumber: UInt8, deviceType: UInt8) -> (red: Double, green: Double, blue: Double) {
        if deviceType == 0x03 { return (0.37, 0.36, 0.90) } // purple for mixers
        switch deviceNumber {
        case 1: return (1.0, 0.23, 0.19)   // red
        case 2: return (1.0, 0.62, 0.04)   // orange
        case 3: return (0.19, 0.82, 0.35)  // green
        case 4: return (0.37, 0.36, 0.90)  // purple
        default:
            let colors: [(Double, Double, Double)] = [
                (1.0, 0.23, 0.19), (1.0, 0.62, 0.04),
                (0.19, 0.82, 0.35), (0.37, 0.36, 0.90),
            ]
            return colors[Int(deviceNumber - 1) % colors.count]
        }
    }
}
```

- [ ] **Step 2: Create ProlinkSession.swift**

```swift
import Foundation
import ProlinkBridge

/// Manages the prolink-cpp session and exposes state to SwiftUI via @Observable.
@Observable
public final class ProlinkSession {
    // MARK: - Published state
    public private(set) var devices: [UInt8: DeviceState] = [:]
    public private(set) var masterBPM: Double?
    public private(set) var masterDeviceNumber: UInt8?
    public private(set) var masterBeatWithinBar: UInt8 = 0
    public private(set) var connectionState: ConnectionState = .noNetwork
    public private(set) var lastError: String?

    // Beat callback for MIDI clock
    public var onBeat: ((Beat) -> Void)?

    // MARK: - Private
    private var session: OpaquePointer? // prolink_session_t*
    private var isRunning = false
    private var lastUIUpdate = DispatchTime.now()
    private let minUpdateInterval: UInt64 = 16_666_666 // ~60fps in nanoseconds

    public init() {}

    deinit {
        stop()
    }

    /// Start a passive monitor session.
    public func startMonitor() {
        guard !isRunning else { return }

        session = prolink_session_create_default()
        guard let session else {
            lastError = "Failed to create session"
            return
        }

        setupCallbacks(session)

        if prolink_session_start(session) {
            isRunning = true
            connectionState = .listening
        } else {
            lastError = String(cString: prolink_session_get_last_error(session))
            connectionState = .noNetwork
        }
    }

    /// Start an active master session for MIDI input → DJ Link.
    public func startMaster(deviceIP: String, broadcastAddress: String,
                            macAddress: [UInt8], tempo: Double) {
        guard !isRunning else { return }

        var config = prolink_config()
        memset(&config, 0, MemoryLayout<prolink_config>.size)

        let ipCStr = strdup(deviceIP)
        let bcCStr = strdup(broadcastAddress)
        let nameCStr = strdup("ProLink Monitor")

        config.device_ip = UnsafePointer(ipCStr)
        config.broadcast_address = UnsafePointer(bcCStr)
        config.device_name = UnsafePointer(nameCStr)
        config.device_number = 0x07
        config.device_expiry_ms = 4000
        config.send_beats = true
        config.send_status = true
        config.send_announces = true
        config.follow_master = false
        config.tempo_bpm = tempo

        if macAddress.count == 6 {
            for i in 0..<6 {
                config.mac_address.0 = macAddress[0]  // Tuple access varies
            }
            withUnsafeMutablePointer(to: &config.mac_address) { ptr in
                let raw = UnsafeMutableRawPointer(ptr)
                macAddress.withUnsafeBufferPointer { buf in
                    raw.copyMemory(from: buf.baseAddress!, byteCount: 6)
                }
            }
        }

        session = prolink_session_create(&config)

        // Free strdup'd strings
        free(UnsafeMutablePointer(mutating: ipCStr))
        free(UnsafeMutablePointer(mutating: bcCStr))
        free(UnsafeMutablePointer(mutating: nameCStr))

        guard let session else {
            lastError = "Failed to create session"
            return
        }

        setupCallbacks(session)

        if prolink_session_start(session) {
            isRunning = true
            connectionState = .listening
        } else {
            lastError = String(cString: prolink_session_get_last_error(session))
            connectionState = .noNetwork
        }
    }

    /// Stop the session.
    public func stop() {
        guard isRunning, let session else { return }
        prolink_session_stop(session)
        prolink_session_destroy(session)
        self.session = nil
        isRunning = false
        connectionState = .noNetwork
        devices = [:]
        masterBPM = nil
        masterDeviceNumber = nil
    }

    /// Set tempo (for master mode).
    public func setTempo(_ bpm: Double) {
        guard let session else { return }
        prolink_set_tempo(session, bpm)
    }

    /// Set playing state (for master mode).
    public func setPlaying(_ playing: Bool) {
        guard let session else { return }
        prolink_set_playing(session, playing)
    }

    /// Set beat position (for master mode).
    public func setBeat(_ beat: UInt32, beatWithinBar: UInt8) {
        guard let session else { return }
        prolink_set_beat(session, beat, beatWithinBar)
    }

    // MARK: - Callback Setup

    private func setupCallbacks(_ session: OpaquePointer) {
        let selfPtr = Unmanaged.passUnretained(self).toOpaque()

        prolink_set_beat_callback(session, { info, ctx in
            guard let info, let ctx else { return }
            let s = Unmanaged<ProlinkSession>.fromOpaque(ctx).takeUnretainedValue()
            let beat = Beat(
                deviceNumber: info.pointee.device_number,
                deviceName: String(cString: &info.pointee.device_name.0),
                bpm: Double(info.pointee.bpm) / 100.0,
                pitch: Double(info.pointee.pitch) / Double(0x100000),
                beatWithinBar: info.pointee.beat_within_bar,
                nextBeatMs: info.pointee.next_beat_ms,
                nextBarMs: info.pointee.next_bar_ms
            )
            s.onBeat?(beat)
            DispatchQueue.main.async {
                s.handleBeat(beat)
            }
        }, selfPtr)

        prolink_set_status_callback(session, { info, ctx in
            guard let info, let ctx else { return }
            let s = Unmanaged<ProlinkSession>.fromOpaque(ctx).takeUnretainedValue()
            let status = Status(
                deviceNumber: info.pointee.device_number,
                deviceName: String(cString: &info.pointee.device_name.0),
                bpm: info.pointee.has_bpm ? Double(info.pointee.bpm) / 100.0 : nil,
                pitch: Double(info.pointee.pitch) / Double(0x100000),
                beat: info.pointee.has_beat ? info.pointee.beat : nil,
                beatWithinBar: info.pointee.beat_within_bar,
                isMaster: info.pointee.is_master,
                isSynced: info.pointee.is_synced,
                isPlaying: info.pointee.is_playing
            )
            DispatchQueue.main.async {
                s.handleStatus(status)
            }
        }, selfPtr)

        prolink_set_device_event_callback(session, { event, ctx in
            guard let event, let ctx else { return }
            let s = Unmanaged<ProlinkSession>.fromOpaque(ctx).takeUnretainedValue()
            let d = event.pointee.device
            let device = Device(
                deviceNumber: d.device_number,
                deviceType: d.device_type,
                deviceName: String(cString: &d.device_name.0),
                ipAddress: "\(d.ip_address.0).\(d.ip_address.1).\(d.ip_address.2).\(d.ip_address.3)"
            )
            let kind: DeviceEventKind = switch event.pointee.event_type {
                case 0: .seen
                case 1: .updated
                case 2: .expired
                default: .seen
            }
            DispatchQueue.main.async {
                s.handleDeviceEvent(kind: kind, device: device)
            }
        }, selfPtr)
    }

    // MARK: - Event Handlers (main thread)

    private func handleBeat(_ beat: Beat) {
        if var state = devices[beat.deviceNumber] {
            state.lastBeat = beat
            devices[beat.deviceNumber] = state
        }
        // Update master beat indicator
        if beat.deviceNumber == masterDeviceNumber {
            masterBeatWithinBar = beat.beatWithinBar
        }
    }

    private func handleStatus(_ status: Status) {
        connectionState = .connected

        if var state = devices[status.deviceNumber] {
            state.status = status
            devices[status.deviceNumber] = state
        }

        // Track master
        if status.isMaster {
            masterDeviceNumber = status.deviceNumber
            masterBPM = status.effectiveBPM
        } else if masterDeviceNumber == status.deviceNumber {
            // Was master, no longer
            masterDeviceNumber = nil
            masterBPM = nil
        }
    }

    private func handleDeviceEvent(kind: DeviceEventKind, device: Device) {
        connectionState = .connected
        switch kind {
        case .seen:
            devices[device.deviceNumber] = DeviceState(device: device)
        case .updated:
            if var state = devices[device.deviceNumber] {
                // Keep status/beat, update device info
                state = DeviceState(device: device, status: state.status,
                                    lastBeat: state.lastBeat, isOnline: true)
                devices[device.deviceNumber] = state
            }
        case .expired:
            devices.removeValue(forKey: device.deviceNumber)
        }

        if devices.isEmpty {
            connectionState = .listening
        }
    }
}
```

Note: The callback C function pointer access pattern with tuples (`device_name.0`, `ip_address.0`) is how Swift accesses C fixed-size arrays imported as tuples. The exact syntax may need adjustment based on how Swift imports the C bridge header — this should be validated at build time.

- [ ] **Step 3: Build and verify**

```bash
cd ~/projects/prolink-monitor
swift build 2>&1
```

- [ ] **Step 4: Commit**

```bash
git add -A
git commit -m "feat: add ProlinkSession Swift wrapper with @Observable state"
```

---

## Task 4: Xcode Project & App Shell

**Files:**
- Create: Xcode project via `xcodegen` or manual creation
- Create: `Sources/ProlinkMonitor/App/ProlinkMonitorApp.swift`
- Create: `Sources/ProlinkMonitor/App/ContentView.swift`

Note: Since the SwiftUI app needs to target iOS and use an Xcode project, this task involves creating the Xcode project. The simplest approach is to generate it manually or use `xcodegen`.

- [ ] **Step 1: Create Xcode project**

Open Xcode → File → New → Project → iOS App → "ProlinkMonitor"
- Interface: SwiftUI
- Language: Swift
- Minimum Deployments: iOS 17.0
- Save to `~/projects/prolink-monitor/`

Then: File → Add Package Dependencies → Add Local → select the `~/projects/prolink-monitor` directory to add ProlinkKit as a local package dependency.

**Important:** In the target's Info tab, add `NSLocalNetworkUsageDescription` with value "ProLink Monitor connects to Pioneer DJ equipment on your local network".

Alternative (command-line): Use the `xcodegen` tool if installed:

Create `project.yml`:
```yaml
name: ProlinkMonitor
options:
  bundleIdPrefix: com.prolink
  deploymentTarget:
    iOS: "17.0"
targets:
  ProlinkMonitor:
    type: application
    platform: iOS
    sources:
      - Sources/ProlinkMonitor
    dependencies:
      - package: ProlinkKit
    settings:
      INFOPLIST_KEY_NSLocalNetworkUsageDescription: "ProLink Monitor connects to Pioneer DJ equipment on your local network"
      INFOPLIST_KEY_UIApplicationSupportsIndirectInputEvents: true
      ASSETCATALOG_COMPILER_APPICON_NAME: AppIcon
    info:
      path: Sources/ProlinkMonitor/Info.plist
packages:
  ProlinkKit:
    path: .
```

```bash
xcodegen generate
```

- [ ] **Step 2: Update app entry point**

Replace `Sources/ProlinkMonitor/App/ProlinkMonitorApp.swift`:

```swift
import SwiftUI
import ProlinkKit

@main
struct ProlinkMonitorApp: App {
    @State private var session = ProlinkSession()
    @State private var midiOutput = MIDIClockOutput()
    @State private var midiSourcesVM: MIDISourcesViewModel?

    var body: some Scene {
        WindowGroup {
            ContentView(session: session, midiOutput: midiOutput,
                        midiSourcesVM: midiSourcesVM ?? MIDISourcesViewModel(session: session))
                .preferredColorScheme(.dark)
                .onAppear {
                    UIApplication.shared.isIdleTimerDisabled = true
                    midiOutput.setup()
                    session.onBeat = { [midiOutput] beat in
                        midiOutput.onBeat(
                            bpm: beat.effectiveBPM,
                            beatWithinBar: beat.beatWithinBar,
                            isPlaying: true
                        )
                    }
                    if midiSourcesVM == nil {
                        midiSourcesVM = MIDISourcesViewModel(session: session)
                    }
                    session.startMonitor()
                }
                .onDisappear {
                    session.stop()
                    UIApplication.shared.isIdleTimerDisabled = false
                }
        }
    }
}
```

- [ ] **Step 3: Create ContentView with tab bar**

Create `Sources/ProlinkMonitor/App/ContentView.swift`:

```swift
import SwiftUI
import ProlinkKit

struct ContentView: View {
    let session: ProlinkSession
    let midiOutput: MIDIClockOutput
    let midiSourcesVM: MIDISourcesViewModel

    var body: some View {
        TabView {
            DashboardView(session: session, midiOutput: midiOutput)
                .tabItem {
                    Label("Monitor", systemImage: "waveform")
                }

            MIDISourcesView(viewModel: midiSourcesVM)
                .tabItem {
                    Label("MIDI Sources", systemImage: "pianokeys")
                }
        }
        .tint(.white)
    }
}
```

- [ ] **Step 4: Create placeholder views**

Create `Sources/ProlinkMonitor/Views/DashboardView.swift`:

```swift
import SwiftUI
import ProlinkKit

struct DashboardView: View {
    let session: ProlinkSession
    var midiOutput: MIDIClockOutput?

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            if session.devices.isEmpty {
                VStack(spacing: 16) {
                    ProgressView()
                        .tint(.gray)
                    Text("Listening for devices...")
                        .foregroundStyle(.secondary)
                }
            } else {
                Text("Dashboard — \(session.devices.count) devices")
                    .foregroundStyle(.white)
            }
        }
    }
}
```

Create `Sources/ProlinkMonitor/Views/MIDISourcesView.swift`:

```swift
import SwiftUI

struct MIDISourcesView: View {
    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            Text("MIDI Sources")
                .foregroundStyle(.secondary)
        }
    }
}
```

- [ ] **Step 5: Build in Xcode for iOS Simulator**

Open `ProlinkMonitor.xcodeproj`, select an iOS 17 simulator, build (Cmd+B).

Expected: Builds and launches showing "Listening for devices..." on the Monitor tab.

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "feat: add Xcode project and app shell with tab bar"
```

---

## Task 5: Monitor Dashboard — BPM Hero & Beat Indicator

**Files:**
- Create: `Sources/ProlinkMonitor/Views/BPMDisplayView.swift`
- Create: `Sources/ProlinkMonitor/Views/BeatIndicatorView.swift`
- Modify: `Sources/ProlinkMonitor/Views/DashboardView.swift`

- [ ] **Step 1: Create BPMDisplayView**

```swift
import SwiftUI
import ProlinkKit

struct BPMDisplayView: View {
    let bpm: Double?
    let masterDeviceName: String?
    let pitchPercent: Double?

    var body: some View {
        VStack(spacing: 4) {
            if let masterDeviceName {
                Text("MASTER · \(masterDeviceName)")
                    .font(.caption2)
                    .fontWeight(.bold)
                    .tracking(1)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 2)
                    .background(Color(red: 1, green: 0.23, blue: 0.19))
                    .clipShape(RoundedRectangle(cornerRadius: 4))
            }

            if let bpm {
                Text(String(format: "%.2f", bpm))
                    .font(.system(size: 56, weight: .ultraLight))
                    .monospacedDigit()
            } else {
                Text("—")
                    .font(.system(size: 56, weight: .ultraLight))
            }

            HStack(spacing: 4) {
                Text("BPM")
                    .font(.caption2)
                    .tracking(2)
                    .foregroundStyle(.secondary)
                if let pitchPercent, abs(pitchPercent) > 0.005 {
                    Text(String(format: "%+.2f%%", pitchPercent))
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                }
            }
        }
        .foregroundStyle(.white)
    }
}
```

- [ ] **Step 2: Create BeatIndicatorView**

```swift
import SwiftUI
import ProlinkKit

struct BeatIndicatorView: View {
    let beatWithinBar: UInt8
    let color: Color
    let dotSize: CGFloat

    init(beatWithinBar: UInt8, color: Color = .red, dotSize: CGFloat = 16) {
        self.beatWithinBar = beatWithinBar
        self.color = color
        self.dotSize = dotSize
    }

    var body: some View {
        HStack(spacing: dotSize * 0.75) {
            ForEach(1...4, id: \.self) { beat in
                Circle()
                    .fill(beat == Int(beatWithinBar) ? color : Color(white: 0.2))
                    .frame(width: dotSize, height: dotSize)
                    .shadow(color: beat == Int(beatWithinBar) ? color.opacity(0.8) : .clear,
                            radius: dotSize * 0.5)
            }
        }
    }
}
```

- [ ] **Step 3: Update DashboardView with hero section**

```swift
import SwiftUI
import ProlinkKit

struct DashboardView: View {
    let session: ProlinkSession
    let midiOutput: MIDIClockOutput

    private var masterDevice: DeviceState? {
        guard let num = session.masterDeviceNumber else { return nil }
        return session.devices[num]
    }

    private var masterColor: Color {
        guard let dev = masterDevice else { return .red }
        let c = DeviceColor.color(for: dev.device.deviceNumber,
                                   deviceType: dev.device.deviceType)
        return Color(red: c.red, green: c.green, blue: c.blue)
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            switch session.connectionState {
            case .noNetwork:
                VStack(spacing: 12) {
                    Image(systemName: "wifi.slash")
                        .font(.largeTitle)
                        .foregroundStyle(.secondary)
                    Text("Connect to a network with Pioneer gear")
                        .foregroundStyle(.secondary)
                }

            case .listening:
                VStack(spacing: 16) {
                    ProgressView()
                        .tint(.gray)
                    Text("Listening for devices...")
                        .foregroundStyle(.secondary)
                }

            case .connected:
                ScrollView {
                    VStack(spacing: 20) {
                        // Master BPM hero
                        VStack(spacing: 12) {
                            BPMDisplayView(
                                bpm: session.masterBPM,
                                masterDeviceName: masterDevice?.device.deviceName,
                                pitchPercent: nil
                            )
                            BeatIndicatorView(
                                beatWithinBar: session.masterBeatWithinBar,
                                color: masterColor
                            )
                        }
                        .padding(.top, 20)

                        // Device cards go here (Task 6)
                        Text("Device cards placeholder")
                            .foregroundStyle(.secondary)
                    }
                    .padding(.horizontal, 16)
                }
            }
        }
    }
}
```

- [ ] **Step 4: Build in Xcode**

Expected: Builds, shows "Listening for devices..." state.

- [ ] **Step 5: Commit**

```bash
git add -A
git commit -m "feat: add BPM hero display and beat indicator views"
```

---

## Task 6: Device Card View

**Files:**
- Create: `Sources/ProlinkMonitor/Views/DeviceCardView.swift`
- Modify: `Sources/ProlinkMonitor/Views/DashboardView.swift`

- [ ] **Step 1: Create DeviceCardView**

```swift
import SwiftUI
import ProlinkKit

struct DeviceCardView: View {
    let state: DeviceState

    private var deviceColor: Color {
        let c = DeviceColor.color(for: state.device.deviceNumber,
                                   deviceType: state.device.deviceType)
        return Color(red: c.red, green: c.green, blue: c.blue)
    }

    private var bpmString: String {
        if let bpm = state.status?.effectiveBPM {
            return String(format: "%.2f", bpm)
        }
        return "—"
    }

    var body: some View {
        HStack(spacing: 10) {
            // Artwork placeholder
            ZStack {
                RoundedRectangle(cornerRadius: 6)
                    .fill(Color(white: 0.07))
                    .frame(width: 56, height: 56)
                Image(systemName: "opticaldisc")
                    .font(.title2)
                    .foregroundStyle(Color(white: 0.2))
            }

            VStack(alignment: .leading, spacing: 4) {
                // Device name + badges
                HStack {
                    Text(state.device.deviceName.trimmingCharacters(in: .whitespaces.union(.controlCharacters)))
                        .font(.subheadline)
                        .fontWeight(.semibold)
                        .foregroundStyle(.white)

                    Spacer()

                    HStack(spacing: 3) {
                        if state.status?.isMaster == true {
                            StatusBadge(text: "M", color: .red)
                        }
                        if state.status?.isSynced == true {
                            StatusBadge(text: "SYNC", color: .green)
                        }
                        if state.status?.isPlaying == true {
                            StatusBadge(text: "PLAY", color: .blue)
                        }
                        if state.status?.isPlaying != true {
                            StatusBadge(text: "IDLE", color: .clear,
                                        borderColor: Color(white: 0.3))
                        }
                    }
                }

                // Track info placeholder
                Text("Track info coming soon")
                    .font(.caption2)
                    .foregroundStyle(Color(white: 0.33))
                    .italic()
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)

        // Bottom row: beat dots + BPM
        HStack {
            BeatIndicatorView(
                beatWithinBar: state.lastBeat?.beatWithinBar ?? state.status?.beatWithinBar ?? 0,
                color: deviceColor,
                dotSize: 10
            )
            Spacer()
            Text(bpmString)
                .font(.system(size: 22, weight: .ultraLight))
                .monospacedDigit()
                .foregroundStyle(.white)
        }
    }
}

struct StatusBadge: View {
    let text: String
    let color: Color
    var borderColor: Color? = nil

    var body: some View {
        Text(text)
            .font(.system(size: 8, weight: .semibold))
            .foregroundStyle(borderColor != nil ? Color(white: 0.5) : .white)
            .padding(.horizontal, 4)
            .padding(.vertical, 1)
            .background(color.opacity(color == .clear ? 0 : 1))
            .overlay(
                RoundedRectangle(cornerRadius: 2)
                    .strokeBorder(borderColor ?? .clear, lineWidth: 1)
            )
            .clipShape(RoundedRectangle(cornerRadius: 2))
    }
}
```

- [ ] **Step 2: Create the full card container with colored border**

Wrap DeviceCardView in a card container. Add to `DeviceCardView.swift`:

```swift
struct DeviceCard: View {
    let state: DeviceState

    private var deviceColor: Color {
        let c = DeviceColor.color(for: state.device.deviceNumber,
                                   deviceType: state.device.deviceType)
        return Color(red: c.red, green: c.green, blue: c.blue)
    }

    var body: some View {
        VStack(spacing: 10) {
            DeviceCardView(state: state)
        }
        .padding(12)
        .background(Color(white: 0.1))
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .overlay(alignment: .leading) {
            RoundedRectangle(cornerRadius: 12)
                .fill(deviceColor)
                .frame(width: 3)
        }
        .opacity(state.isOnline ? 1.0 : 0.4)
    }
}
```

- [ ] **Step 3: Update DashboardView to show device cards**

Replace the "Device cards placeholder" in DashboardView with:

```swift
// Device cards
let sortedDevices = session.devices.values
    .sorted { $0.device.deviceNumber < $1.device.deviceNumber }

ForEach(sortedDevices) { device in
    DeviceCard(state: device)
        .transition(.opacity.combined(with: .move(edge: .bottom)))
}
```

For iPad, use a 2-column grid:

```swift
// Replace the ForEach above with adaptive layout:
let columns = [GridItem(.adaptive(minimum: 280), spacing: 10)]
LazyVGrid(columns: columns, spacing: 10) {
    ForEach(sortedDevices) { device in
        DeviceCard(state: device)
            .transition(.opacity.combined(with: .move(edge: .bottom)))
    }
}
```

- [ ] **Step 4: Build in Xcode**

Expected: Builds. On the simulator, shows "Listening for devices..." (no real CDJs). The layout is ready for data.

- [ ] **Step 5: Commit**

```bash
git add -A
git commit -m "feat: add device card view with status badges and beat dots"
```

---

## Task 7: MIDI Clock Output

**Files:**
- Create: `Sources/ProlinkKit/MIDIClockOutput.swift`
- Modify: `Sources/ProlinkMonitor/Views/DashboardView.swift` (MIDI toggle)
- Modify: `Sources/ProlinkMonitor/App/ProlinkMonitorApp.swift` (wire up)

- [ ] **Step 1: Create MIDIClockOutput.swift**

```swift
import Foundation
import CoreMIDI

/// Generates MIDI clock, beat triggers, and bar triggers from DJ Link beat data.
public final class MIDIClockOutput: @unchecked Sendable {
    // MARK: - Configuration
    public var clockRate: ClockRate = .ppqn24
    public var beatTriggerNote: UInt8 = 36  // C1
    public var beatTriggerChannel: UInt8 = 0
    public var beatTriggerEnabled: Bool = true
    public var barTriggerNote: UInt8 = 48   // C2
    public var barTriggerChannel: UInt8 = 0
    public var barTriggerEnabled: Bool = true

    // MARK: - State
    public private(set) var isEnabled = false
    public private(set) var clientCount = 0

    // MARK: - CoreMIDI
    private var midiClient = MIDIClientRef()
    private var midiSource = MIDIEndpointRef()
    private var isSetup = false

    // MARK: - Clock interpolation
    private let clockQueue = DispatchQueue(label: "com.prolink.midi.clock",
                                           qos: .userInteractive)
    private var clockTimer: DispatchSourceTimer?
    private var currentBPM: Double = 0
    private var isPlaying = false

    public init() {}

    deinit {
        disable()
        if isSetup {
            MIDIEndpointDispose(midiSource)
            MIDIClientDispose(midiClient)
        }
    }

    /// Set up CoreMIDI client and virtual source.
    public func setup() {
        guard !isSetup else { return }

        var status = MIDIClientCreateWithBlock("ProLink Monitor" as CFString, &midiClient) { [weak self] notification in
            self?.handleMIDINotification(notification)
        }
        guard status == noErr else { return }

        status = MIDISourceCreateWithProtocol(
            midiClient,
            "ProLink Monitor Clock" as CFString,
            ._1_0,
            &midiSource
        )
        guard status == noErr else { return }

        isSetup = true
    }

    /// Enable MIDI clock output.
    public func enable() {
        guard isSetup else {
            setup()
            guard isSetup else { return }
        }
        isEnabled = true
    }

    /// Disable MIDI clock output.
    public func disable() {
        isEnabled = false
        stopClock()
    }

    /// Called on each beat from ProlinkSession.
    public func onBeat(bpm: Double, beatWithinBar: UInt8, isPlaying: Bool) {
        guard isEnabled else { return }

        self.currentBPM = bpm
        let wasPlaying = self.isPlaying
        self.isPlaying = isPlaying

        if isPlaying && !wasPlaying {
            sendMIDIStart()
        } else if !isPlaying && wasPlaying {
            sendMIDIStop()
            stopClock()
            return
        }

        guard isPlaying, bpm > 0 else { return }

        // Beat trigger
        if beatTriggerEnabled {
            sendNoteOn(note: beatTriggerNote, channel: beatTriggerChannel)
        }

        // Bar trigger (beat 1 of bar)
        if barTriggerEnabled && beatWithinBar == 1 {
            sendNoteOn(note: barTriggerNote, channel: barTriggerChannel)
        }

        // Start clock interpolation for this beat period
        startClockForBeat(bpm: bpm)
    }

    /// Resync: realign to next downbeat.
    public func resync() {
        stopClock()
        // Send song position pointer to beat 0
        sendSongPositionPointer(position: 0)
    }

    // MARK: - Clock Interpolation

    private func startClockForBeat(bpm: Double) {
        stopClock()

        let pulsesPerBeat = clockRate.pulsesPerBeat
        guard pulsesPerBeat > 0 else { return }

        let beatDurationNs = UInt64(60.0 / bpm * 1_000_000_000)
        let pulseInterval = beatDurationNs / UInt64(pulsesPerBeat)

        var pulseCount = 0
        let timer = DispatchSource.makeTimerSource(queue: clockQueue)
        timer.schedule(deadline: .now(), repeating: .nanoseconds(Int(pulseInterval)))
        timer.setEventHandler { [weak self] in
            guard let self, pulseCount < pulsesPerBeat else {
                return
            }
            self.sendMIDIClock()
            pulseCount += 1
            if pulseCount >= pulsesPerBeat {
                timer.cancel()
            }
        }
        timer.resume()
        clockTimer = timer
    }

    private func stopClock() {
        clockTimer?.cancel()
        clockTimer = nil
    }

    // MARK: - MIDI Message Sending

    private func sendMIDIClock() {
        sendSystemMessage(0xF8)
    }

    private func sendMIDIStart() {
        sendSystemMessage(0xFA)
    }

    private func sendMIDIStop() {
        sendSystemMessage(0xFC)
    }

    private func sendSongPositionPointer(position: UInt16) {
        let lsb = UInt8(position & 0x7F)
        let msb = UInt8((position >> 7) & 0x7F)
        var packet = MIDIEventList()
        var builder = MIDIEventListInit(&packet, ._1_0)
        let words: [UInt32] = [0x20F20000 | (UInt32(lsb) << 8) | UInt32(msb)]
        words.withUnsafeBufferPointer { buf in
            MIDIEventListAdd(&packet, 256, &builder, 0, buf.count, buf.baseAddress!)
        }
        MIDIReceived(midiSource, &packet)
    }

    private func sendNoteOn(note: UInt8, channel: UInt8) {
        let statusByte = 0x90 | (channel & 0x0F)
        var packet = MIDIEventList()
        var builder = MIDIEventListInit(&packet, ._1_0)
        let word: UInt32 = 0x20000000 | (UInt32(statusByte) << 16) | (UInt32(note) << 8) | 100
        withUnsafePointer(to: word) { ptr in
            MIDIEventListAdd(&packet, 256, &builder, 0, 1, ptr)
        }
        MIDIReceived(midiSource, &packet)

        // Schedule note off after 50ms
        clockQueue.asyncAfter(deadline: .now() + .milliseconds(50)) { [weak self] in
            self?.sendNoteOff(note: note, channel: channel)
        }
    }

    private func sendNoteOff(note: UInt8, channel: UInt8) {
        let statusByte = 0x80 | (channel & 0x0F)
        var packet = MIDIEventList()
        var builder = MIDIEventListInit(&packet, ._1_0)
        let word: UInt32 = 0x20000000 | (UInt32(statusByte) << 16) | (UInt32(note) << 8) | 0
        withUnsafePointer(to: word) { ptr in
            MIDIEventListAdd(&packet, 256, &builder, 0, 1, ptr)
        }
        MIDIReceived(midiSource, &packet)
    }

    private func sendSystemMessage(_ byte: UInt8) {
        var packet = MIDIEventList()
        var builder = MIDIEventListInit(&packet, ._1_0)
        let word: UInt32 = 0x10000000 | (UInt32(byte) << 16)
        withUnsafePointer(to: word) { ptr in
            MIDIEventListAdd(&packet, 256, &builder, 0, 1, ptr)
        }
        MIDIReceived(midiSource, &packet)
    }

    private func handleMIDINotification(_ notification: UnsafePointer<MIDINotification>) {
        // Could track client connections here
    }
}
```

Note: The CoreMIDI MIDI 1.0 protocol UMP word encoding may need adjustment — the exact encoding of system real-time messages and note messages as UMP words should be validated against Apple's documentation during implementation. The general pattern is correct.

- [ ] **Step 2: Wire MIDIClockOutput to ProlinkSession**

In `ProlinkMonitorApp.swift`, create the MIDI output and connect it:

```swift
@State private var midiOutput = MIDIClockOutput()

// In .onAppear:
midiOutput.setup()
session.onBeat = { beat in
    midiOutput.onBeat(
        bpm: beat.effectiveBPM,
        beatWithinBar: beat.beatWithinBar,
        isPlaying: true
    )
}
```

- [ ] **Step 3: Add MIDI toggle to DashboardView**

Add to the master hero section in DashboardView:

```swift
// MIDI toggle button
Button {
    if midiOutput.isEnabled {
        midiOutput.disable()
    } else {
        midiOutput.enable()
    }
} label: {
    HStack(spacing: 4) {
        Image(systemName: "pianokeys")
            .font(.caption)
        Text("MIDI")
            .font(.caption2)
            .fontWeight(.semibold)
    }
    .foregroundStyle(midiOutput.isEnabled ? .white : .secondary)
    .padding(.horizontal, 8)
    .padding(.vertical, 4)
    .background(midiOutput.isEnabled ? Color.blue : Color(white: 0.15))
    .clipShape(Capsule())
}
```

- [ ] **Step 4: Add resync button and clock rate picker**

Add below the MIDI toggle (visible when MIDI is enabled):

```swift
if midiOutput.isEnabled {
    HStack(spacing: 12) {
        // Resync button
        Button("Resync") {
            midiOutput.resync()
        }
        .font(.caption)
        .foregroundStyle(.white)
        .padding(.horizontal, 8)
        .padding(.vertical, 4)
        .background(Color(white: 0.15))
        .clipShape(Capsule())

        // Clock rate picker
        Menu {
            ForEach(ClockRate.allCases, id: \.self) { rate in
                Button(rate.rawValue) {
                    midiOutput.clockRate = rate
                }
            }
        } label: {
            Text(midiOutput.clockRate.rawValue)
                .font(.caption)
                .foregroundStyle(.white)
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color(white: 0.15))
                .clipShape(Capsule())
        }
    }
}
```

- [ ] **Step 5: Build in Xcode**

Expected: Builds for iOS simulator. MIDI functionality requires a real device to test with CoreMIDI.

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "feat: add MIDI clock output with beat/bar triggers and resync"
```

---

## Task 8: MIDI Clock Input

**Files:**
- Create: `Sources/ProlinkKit/MIDIClockInput.swift`
- Modify: `Sources/ProlinkMonitor/Views/MIDISourcesView.swift`
- Create: `Sources/ProlinkMonitor/ViewModels/MIDISourcesViewModel.swift`

- [ ] **Step 1: Create MIDIClockInput.swift**

```swift
import Foundation
import CoreMIDI

/// MIDI source info for display.
public struct MIDISourceInfo: Identifiable, Sendable {
    public let name: String
    public let uniqueID: MIDIUniqueID
    public let endpointRef: MIDIEndpointRef
    public var id: MIDIUniqueID { uniqueID }
}

/// Receives MIDI clock from an external source and derives BPM.
@Observable
public final class MIDIClockInput: @unchecked Sendable {
    // MARK: - Published state
    public private(set) var availableSources: [MIDISourceInfo] = []
    public private(set) var selectedSource: MIDISourceInfo?
    public private(set) var derivedBPM: Double?
    public private(set) var isReceivingClock: Bool = false
    public private(set) var beatWithinBar: UInt8 = 0

    // MARK: - Callbacks
    public var onTempoChange: ((Double) -> Void)?
    public var onPlayStateChange: ((Bool) -> Void)?
    public var onBeat: ((UInt8) -> Void)?

    // MARK: - Private
    private var midiClient = MIDIClientRef()
    private var inputPort = MIDIEndpointRef()
    private var isSetup = false

    // Clock timing
    private var clockIntervals: [TimeInterval] = []
    private var lastClockTime: TimeInterval = 0
    private var clockCount: Int = 0
    private var absoluteBeat: UInt32 = 0
    private let maxIntervals = 24

    public init() {}

    deinit {
        disconnect()
        if isSetup {
            MIDIPortDispose(inputPort)
            MIDIClientDispose(midiClient)
        }
    }

    /// Set up CoreMIDI client and input port.
    public func setup() {
        guard !isSetup else { return }

        var status = MIDIClientCreateWithBlock("ProLink MIDI In" as CFString, &midiClient) { [weak self] _ in
            DispatchQueue.main.async {
                self?.refreshSources()
            }
        }
        guard status == noErr else { return }

        status = MIDIInputPortCreateWithProtocol(
            midiClient,
            "ProLink MIDI Input" as CFString,
            ._1_0,
            &inputPort
        ) { [weak self] eventList, _ in
            self?.handleMIDIEvents(eventList)
        }
        guard status == noErr else { return }

        isSetup = true
        refreshSources()
    }

    /// Refresh list of available MIDI sources.
    public func refreshSources() {
        var sources: [MIDISourceInfo] = []
        let count = MIDIGetNumberOfSources()
        for i in 0..<count {
            let endpoint = MIDIGetSource(i)
            var name: Unmanaged<CFString>?
            MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &name)
            var uniqueID: MIDIUniqueID = 0
            MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyUniqueID, &uniqueID)

            sources.append(MIDISourceInfo(
                name: (name?.takeRetainedValue() as String?) ?? "Unknown",
                uniqueID: uniqueID,
                endpointRef: endpoint
            ))
        }
        availableSources = sources
    }

    /// Connect to a MIDI source.
    public func connect(to source: MIDISourceInfo) {
        disconnect()
        let status = MIDIPortConnectSource(inputPort, source.endpointRef, nil)
        if status == noErr {
            selectedSource = source
            clockIntervals = []
            clockCount = 0
            absoluteBeat = 0
            beatWithinBar = 0
        }
    }

    /// Disconnect from current source.
    public func disconnect() {
        if let source = selectedSource {
            MIDIPortDisconnectSource(inputPort, source.endpointRef)
        }
        selectedSource = nil
        derivedBPM = nil
        isReceivingClock = false
        clockIntervals = []
    }

    // MARK: - MIDI Event Handling

    private func handleMIDIEvents(_ eventListPtr: UnsafePointer<MIDIEventList>) {
        let eventList = eventListPtr.pointee
        // Walk through UMP packets
        withUnsafePointer(to: eventList.packet) { firstPacket in
            var packet = firstPacket
            for _ in 0..<eventList.numPackets {
                let p = packet.pointee
                // Extract MIDI 1.0 message from UMP
                let word = p.words.0
                let messageType = (word >> 28) & 0x0F

                if messageType == 0x1 { // System message
                    let status = UInt8((word >> 16) & 0xFF)
                    handleSystemMessage(status)
                }

                packet = UnsafeRawPointer(packet)
                    .advanced(by: MemoryLayout<MIDIEventPacket>.offset(of: \.words)!
                              + Int(p.wordCount) * 4)
                    .assumingMemoryBound(to: MIDIEventPacket.self)
            }
        }
    }

    private func handleSystemMessage(_ status: UInt8) {
        switch status {
        case 0xF8: // MIDI Clock
            handleClock()
        case 0xFA: // Start
            clockCount = 0
            absoluteBeat = 0
            beatWithinBar = 1
            DispatchQueue.main.async { [weak self] in
                self?.isReceivingClock = true
                self?.onPlayStateChange?(true)
            }
        case 0xFC: // Stop
            DispatchQueue.main.async { [weak self] in
                self?.isReceivingClock = false
                self?.onPlayStateChange?(false)
            }
        default:
            break
        }
    }

    private func handleClock() {
        let now = ProcessInfo.processInfo.systemUptime

        if lastClockTime > 0 {
            let interval = now - lastClockTime
            clockIntervals.append(interval)
            if clockIntervals.count > maxIntervals {
                clockIntervals.removeFirst()
            }

            // Derive BPM from average interval
            if clockIntervals.count >= 2 {
                let avgInterval = clockIntervals.reduce(0, +) / Double(clockIntervals.count)
                let bpm = 60.0 / (avgInterval * 24.0)
                DispatchQueue.main.async { [weak self] in
                    self?.derivedBPM = bpm
                    self?.isReceivingClock = true
                    self?.onTempoChange?(bpm)
                }
            }
        }

        lastClockTime = now
        clockCount += 1

        // Every 24 clocks = 1 beat
        if clockCount >= 24 {
            clockCount = 0
            absoluteBeat += 1
            beatWithinBar = UInt8((absoluteBeat % 4) + 1)
            let bwb = beatWithinBar
            let ab = absoluteBeat
            DispatchQueue.main.async { [weak self] in
                self?.onBeat?(bwb)
            }
        }
    }
}
```

- [ ] **Step 2: Create MIDISourcesViewModel**

Create `Sources/ProlinkMonitor/ViewModels/MIDISourcesViewModel.swift`:

```swift
import SwiftUI
import ProlinkKit

@Observable
final class MIDISourcesViewModel {
    let midiInput = MIDIClockInput()
    let session: ProlinkSession
    var isMasterMode = false

    init(session: ProlinkSession) {
        self.session = session
        midiInput.setup()

        // Wire MIDI input to session for master mode
        midiInput.onTempoChange = { [weak self] bpm in
            guard let self, isMasterMode else { return }
            session.setTempo(bpm)
        }
        midiInput.onPlayStateChange = { [weak self] playing in
            guard let self, isMasterMode else { return }
            session.setPlaying(playing)
        }
        midiInput.onBeat = { [weak self] beatWithinBar in
            guard let self, isMasterMode else { return }
            // beatWithinBar is 1-4 from MIDIClockInput
        }
    }
}
```

- [ ] **Step 3: Create MIDISourcesView**

Replace `Sources/ProlinkMonitor/Views/MIDISourcesView.swift`:

```swift
import SwiftUI
import ProlinkKit

struct MIDISourcesView: View {
    @State var viewModel: MIDISourcesViewModel

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            ScrollView {
                VStack(spacing: 20) {
                    // Header
                    Text("MIDI Sources")
                        .font(.title2)
                        .fontWeight(.semibold)
                        .foregroundStyle(.white)
                        .frame(maxWidth: .infinity, alignment: .leading)

                    // Source list
                    if viewModel.midiInput.availableSources.isEmpty {
                        VStack(spacing: 8) {
                            Image(systemName: "pianokeys")
                                .font(.largeTitle)
                                .foregroundStyle(.secondary)
                            Text("No MIDI sources found")
                                .foregroundStyle(.secondary)
                            Text("Open a MIDI app to see it here")
                                .font(.caption)
                                .foregroundStyle(.tertiary)
                        }
                        .padding(.vertical, 40)
                    } else {
                        ForEach(viewModel.midiInput.availableSources) { source in
                            Button {
                                if viewModel.midiInput.selectedSource?.uniqueID == source.uniqueID {
                                    viewModel.midiInput.disconnect()
                                } else {
                                    viewModel.midiInput.connect(to: source)
                                }
                            } label: {
                                HStack {
                                    Image(systemName: "pianokeys")
                                        .foregroundStyle(.secondary)
                                    Text(source.name)
                                        .foregroundStyle(.white)
                                    Spacer()
                                    if viewModel.midiInput.selectedSource?.uniqueID == source.uniqueID {
                                        Image(systemName: "checkmark.circle.fill")
                                            .foregroundStyle(.green)
                                    }
                                }
                                .padding(12)
                                .background(Color(white: 0.1))
                                .clipShape(RoundedRectangle(cornerRadius: 8))
                            }
                        }
                    }

                    // Status section (when connected)
                    if viewModel.midiInput.selectedSource != nil {
                        VStack(spacing: 12) {
                            HStack {
                                Text("Incoming Clock")
                                    .font(.subheadline)
                                    .foregroundStyle(.secondary)
                                Spacer()
                                Circle()
                                    .fill(viewModel.midiInput.isReceivingClock ? .green : .gray)
                                    .frame(width: 8, height: 8)
                            }

                            if let bpm = viewModel.midiInput.derivedBPM {
                                Text(String(format: "%.2f BPM", bpm))
                                    .font(.system(size: 36, weight: .ultraLight))
                                    .monospacedDigit()
                                    .foregroundStyle(.white)
                            }

                            BeatIndicatorView(
                                beatWithinBar: viewModel.midiInput.beatWithinBar,
                                color: .blue,
                                dotSize: 12
                            )
                        }
                        .padding(16)
                        .background(Color(white: 0.1))
                        .clipShape(RoundedRectangle(cornerRadius: 12))

                        // Master mode toggle
                        VStack(spacing: 8) {
                            Toggle("Broadcast as DJ Link Master", isOn: $viewModel.isMasterMode)
                                .tint(.red)
                                .foregroundStyle(.white)

                            if viewModel.isMasterMode {
                                Text("Your device is visible as a CDJ on the network")
                                    .font(.caption)
                                    .foregroundStyle(.orange)
                            }
                        }
                        .padding(16)
                        .background(Color(white: 0.1))
                        .clipShape(RoundedRectangle(cornerRadius: 12))
                    }

                    // Refresh button
                    Button {
                        viewModel.midiInput.refreshSources()
                    } label: {
                        Label("Refresh Sources", systemImage: "arrow.clockwise")
                            .font(.subheadline)
                            .foregroundStyle(.blue)
                    }
                }
                .padding(16)
            }
        }
    }
}
```

- [ ] **Step 4: Verify ContentView wiring**

`MIDISourcesView` receives its `MIDISourcesViewModel` from `ContentView`, which receives it from `ProlinkMonitorApp` where it's stored as `@State`. This ensures the CoreMIDI client is created once and persists across view updates. Already wired in Task 4.

- [ ] **Step 5: Build in Xcode**

Expected: Builds. MIDI sources list appears (may be empty on simulator).

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "feat: add MIDI clock input with source picker and master mode"
```

---

## Task 9: Polish & Integration Testing

**Files:**
- Modify: Various view files for animations and transitions
- Create: `Sources/ProlinkMonitor/Assets.xcassets/AccentColor.colorset/Contents.json`

- [ ] **Step 1: Add device card animations**

In DashboardView, wrap the ForEach/LazyVGrid content in:

```swift
.animation(.easeInOut(duration: 0.3), value: session.devices.count)
```

- [ ] **Step 2: Add beat flash animation to BeatIndicatorView**

Update the active dot with a scale animation:

```swift
.scaleEffect(beat == Int(beatWithinBar) ? 1.2 : 1.0)
.animation(.easeOut(duration: 0.15), value: beatWithinBar)
```

- [ ] **Step 3: Set app accent color and icons**

Create the accent color asset for the dark theme. Set the app icon if desired (can be a simple waveform icon).

- [ ] **Step 4: Test on iOS Simulator**

1. Build and run on iPhone 15 Pro simulator — verify layout, tab bar, dark theme
2. Build and run on iPad simulator — verify 2-column grid layout
3. Verify "Listening for devices..." state displays correctly
4. Verify MIDI Sources tab shows empty state

- [ ] **Step 5: Test on physical device (if available)**

1. Connect iPhone to same network as CDJs
2. Launch app — verify devices appear
3. Verify BPM, beat dots, status badges update in real time
4. Toggle MIDI output — verify clock appears in other MIDI apps (e.g., GarageBand)
5. Test MIDI Sources tab — connect to a MIDI source, verify BPM derivation

- [ ] **Step 6: Final commit**

```bash
git add -A
git commit -m "feat: add animations and polish for v1 release"
```

---

## Summary

| Task | Description | Key Files |
|------|-------------|-----------|
| 1 | Project scaffolding | Package.swift, stubs |
| 2 | C bridge layer | prolink_bridge.h/.cpp |
| 3 | Swift session wrapper | ProlinkSession.swift, Models.swift |
| 4 | Xcode project & app shell | App, ContentView, tab bar |
| 5 | BPM hero & beat indicator | BPMDisplayView, BeatIndicatorView |
| 6 | Device cards | DeviceCardView |
| 7 | MIDI clock output | MIDIClockOutput.swift |
| 8 | MIDI clock input | MIDIClockInput.swift, MIDISourcesView |
| 9 | Polish & testing | Animations, integration test |
