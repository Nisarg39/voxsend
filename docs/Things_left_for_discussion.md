Things left to plan
# VoxSend - Remaining Technical & Operational Roadmap

This document outlines the remaining architectural, technical, and operational topics required to complete the pre-development planning phase for **VoxSend**. 

---

## 1. Database Schema & Row Level Security (RLS)
*   **Table Structures:** Define the primary PostgreSQL tables (`users`, `devices`, `recordings`, `tags`) with explicit data types, foreign key constraints, and default values.
*   **Row Level Security (RLS) Policies:** Write granular SQL policies ensuring absolute multi-tenant data isolation so User A's VST cannot query or download User B's audio stems.
*   **Ephemeral Relay Cleanup & Safety TTL:** Supabase acts strictly as a transient transfer relay rather than permanent storage. The desktop plugin immediately deletes both the Storage object and `audio_memos` row once a recording is safely written to local disk. Add a lightweight scheduled Postgres/cron safety sweep (24–72 hours) to purge any *undelivered* transfers so Supabase storage costs remain minimal.

---

## 2. JUCE C++ VST Architecture
*   **Build System Configuration:** Set up the `CMakeLists.txt` / JUCE Projucer template for cross-platform compilation (VST3 and AU formats for macOS/Windows).
*   **C++ Networking Layer:** Design the native HTTP/WebSocket client using JUCE's `URL` / `WebInputStream` or `libcurl` to maintain an active Supabase Realtime subscription.
*   **DAW Drag-and-Drop Operations:** Implement JUCE's `performExternalDragDropOfFiles` API to enable seamless dragging of generated `.wav` stems and `.mid` clips directly onto Ableton Live, FL Studio, Logic Pro, and Cubase arrangement grids.

---

## 3. Authentication & Device Pairing Flow
*   **Desktop-Mobile Pairing:** Architect a frictionless pairing mechanism (e.g., 6-digit short-lived OTP or QR code scan via Next.js/Mobile) to authorize the desktop VST without requiring password entry inside a DAW.
*   **Secure Token Storage:** Plan cross-platform persistence for Supabase JWTs:
    *   *Mobile:* React Native Keychain / EncryptedSharedPreferences.
    *   *Desktop:* OS Native Credential Store (macOS Keychain / Windows Credential Manager).

---

## 4. Local-First Storage & Edge Case Handling
*   **Mobile Local-First Library & Send Retry Queue:** Save every recording locally on-device by default (`FileDirectory.Document` + `op-sqlite`) with an explicit **Send** trigger. If a user taps **Send** while offline, queue the transfer locally and auto-flush upon reconnection.
*   **VST Local Persistence & On-Demand Processing:** Save downloaded original recordings permanently into a structured local library (`~/Music/VoxSend/originals/`, `autotuned/`, `midi/`) and keep DSP strictly on-demand (`Autotune`, `Extract MIDI`, `Autotune & Extract MIDI`). Provide optional user-controlled disk cleanup so DAW project file references are never broken unexpectedly.

---

## 5. Deployment, Licensing & Distribution
*   **JUCE Framework Licensing:** Determine open-source (AGPLv3) vs. commercial JUCE license requirements.
*   **Steinberg VST3 Agreement:** Outline steps for registering under the Steinberg VST3 Developer Agreement.
*   **Code Signing & Notarization:** Configure Apple Developer certificates and macOS notarization toolchains (`gon` / `codesign`) to bypass gatekeeper warnings when users load the plugin into their DAW on Apple Silicon/Intel hardware.