# VoxSend Master Implementation Roadmap & AI Execution Plan

> **Note for AI Assistant / Developer:** This document is the primary master execution plan for building **VoxSend**. Follow these phases sequentially. Do not move to peripheral features (e.g., UI polish, admin web pages, authentication pairing, device presets) until **Phase 1 (The Vertical Slice / Proof of Concept)** is completely built and validated.

---

## Executive Context & Index of Reference Files

This execution plan synthesizes all architectural and technical specifications established for VoxSend:
1. `MVP.md` - Direct-to-Database architecture, Supabase (Mumbai ap-south-1) + Cloudflare Worker proxy, Next.js admin, React Native (Expo), JUCE C++ VST3/AU.
2. `End-to-End.md` - Workflow from mobile WAV capture -> Supabase DB/Storage -> Realtime WebSocket trigger -> JUCE VST -> YIN pitch detection, Signalsmith Stretch autotune, envelope pitch-to-MIDI -> DAW Drag-and-Drop.
3. `Mobile_app.md` - Audio configuration suite (Vocal Register bounds, Enhanced vs. Raw mode, HPF 80/120 Hz, Onset Sensitivity, Gain metering, Device Presets).
4. `Best_libraries.md` - Recommended libraries (`react-native-audio-api`, `op-sqlite`, `pitch_detector`, `Signalsmith Stretch`, `wavesurfer.js`, `@tonejs/midi`).
5. `End-to-End-Verification-Validation.md` - Systematic test suites (Audio purity, Latency benchmarks, $F_0$ pitch accuracy, Phase integrity, RLS isolation).
6. `Things_left_for_discussion.md` - Database SQL schema, CMake builds, pairing mechanics, offline queueing, code signing/licensing.
7. `Design_system.md` - Design system for the project.
8. `Multi_agent.md` - Multi-agent system directive for the project.
9. `End-to-End-audio-pipeline-specifications.md` - End-to-end audio pipeline specifications for the project.
10. `local-first-relay-implementation-plan.md` - Dedicated implementation tracker for local-first mobile storage, explicit Send button, ephemeral Supabase cloud relay (auto-delete on verified download), local plugin file persistence, and 3-mode on-demand DSP processing.

---

## Implementation Strategy: "Vertical Slice First"

To validate early whether the core idea works without wasting time on secondary infrastructure, the implementation is structured into **5 Sequential Phases**:

```
+-----------------------------------------------------------------------------------+
| PHASE 1: Vertical Slice / Core Proof-of-Concept (POC)                             |
| (Mobile WAV Capture -> Cloud Transfer -> VST Fetch -> Core DSP -> DAW Export)     |
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼ (PASS POC Gate)
+-----------------------------------------------------------------------------------+
| PHASE 1B: Local-First Storage, Ephemeral Cloud Relay & On-Demand Plugin DSP       |
| (Mobile Local Save + Send Button -> Cloud Auto-Delete -> Local Disk + 3 DSP Modes)|
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼
+-----------------------------------------------------------------------------------+
| PHASE 1.5: Multi-Tenant Auth Foundation (Ghost / Anonymous Auth)                  |
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼
+-----------------------------------------------------------------------------------+
| PHASE 2: Mobile Audio Configuration & Preset Engine                               |
| (Enhanced/Raw Modes, Register Bounding, HPF, Level Metering, Retry Queue)         |
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼
+-----------------------------------------------------------------------------------+
| PHASE 3: JUCE C++ VST Engine Polish & DAW Drag-and-Drop                           |
| (Studio Dark Mode UI, 3-Mode DSP Panel, Dual Export Zones, Local Library Manager) |
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼
+-----------------------------------------------------------------------------------+
| PHASE 4: Authentication, Device Pairing & Security Isolation                      |
| (Postgres RLS Policies, 6-digit OTP / QR Code Pairing, Keychain Token Storage)   |
+-----------------------------------------------------------------------------------+
                                         │
                                         ▼
+-----------------------------------------------------------------------------------+
| PHASE 5: Web Admin Dashboard & Production Distribution                            |
| (Next.js Dashboard, Relay Safety TTL Sweep, macOS Code Signing, VST3 Licensing)   |
+-----------------------------------------------------------------------------------+
```

---

## Phase 1: Core Proof-of-Concept (The Vertical Slice)
> **Goal:** Validate core technical feasibility within 1–2 weeks. Prove that raw hummed audio recorded on mobile reaches the DAW, gets pitch-corrected, and extracts clean MIDI with sub-250ms latency.

### Step 1.1: Database & Storage Infrastructure (Supabase) ✅ [COMPLETED]
* **Tasks:**
  1. Provision Supabase project in `ap-south-1` (Mumbai).
  2. Deploy a lightweight Cloudflare Worker reverse proxy to bypass Indian ISP DNS blocks (`*.supabase.co`).
  3. Create `audio_memos` table (`id`, `user_id`, `storage_path`, `duration`, `scale`, `created_at`).
  4. Create a private storage bucket named `memos`.
* **Verification / Test Criteria:**
  * Execute test SQL `INSERT` and `SELECT` via PostgREST through the Cloudflare Worker proxy.
  * Upload a dummy `.wav` file to Supabase Storage via cURL / SDK.

### Step 1.2: Barebones Mobile Capture Terminal (React Native Expo) ✅ [COMPLETED]
* **Tasks:**
  1. Initialize React Native Expo project and install audio capture libraries.
  2. Build a minimal single-screen UI with a single "Hold to Record" button.
  3. Configure capture to uncompressed 16-bit / 44.1 kHz PCM WAV (`pcm_s16le`).
  4. Implement direct post-recording upload to Supabase Storage bucket using `@supabase/supabase-js`.
* **Verification / Test Criteria (Validation Test 1.1):**
  * Export the generated `.wav` file and inspect via `ffprobe` / Audacity.
  * **Acceptance Criteria:** Codec = `pcm_s16le`, Sample Rate = `44100 Hz`, Channels = `1` (Mono), Bitrate = `705.6 kbps`.

### Step 1.3: Barebones JUCE VST Receiver & Realtime Handshake ✅ [COMPLETED]
* **Tasks:**
  1. Set up a minimal JUCE 8 project targeting VST3 and AU formats via `CMake`.
  2. Integrate `juce::URL` / `WebInputStream` or a lightweight C++ WebSocket client (`ixwebsocket` / `WebSocket++`).
  3. Connect the plugin to the Supabase Realtime channel listening for `INSERT` events on `audio_memos`.
  4. Upon receiving a payload, fire a background HTTP GET to download the `.wav` file directly into local memory / temp buffer.
* **Verification / Test Criteria (Validation Test 2.2):**
  * Measure total latency from hitting "Stop" on mobile to the WAV file loading into the VST memory buffer.
  * **Acceptance Criteria:** Total notification + download time is `< 2000 ms`.

### Step 1.4: Core C++ DSP Core (Pitch Detection, Autotune, Pitch-to-MIDI) ✅ [COMPLETED]
* **Tasks:**
  1. Integrate `pitch_detector` (Adamski's YIN wrapper) or `aubio` into the JUCE project.
  2. Integrate `Signalsmith Stretch` (header-only C++ pitch shifter) for scale snapping (PSOLA/Phase Vocoder).
  3. Implement monophonic pitch detection and snap detected fundamentals ($F_0$) to the nearest scale semitone.
  4. Implement basic amplitude envelope tracking to convert pitch contours into standard MIDI `NoteOn` / `NoteOff` events.
* **Verification / Test Criteria (Validation Tests 3.1, 3.2, 3.3):**
  * **Pitch Detection Calibration:** Pass reference test WAV files (A2 = 110Hz, A3 = 220Hz, A4 = 440Hz). $F_0$ error must be within $\pm 1.5	ext{ cents}$.
  * **Autotune Phase Test:** Verify pitch-corrected vocal output has zero phase tearing or metallic ringing.
  * **MIDI Onset Test:** Feed a 3-note staccato hum (C3 -> E3 -> G3). Verify exactly 3 MIDI notes are generated with start timing within $\pm 15	ext{ ms}$ of attack.

---

### 🛑 POC MILESTONE GATE: EVALUATION DECISION POINT
* **Question:** Does the raw hum sound clean, snap accurately to scale, and convert to clean MIDI inside the DAW without noticeable latency or phase corruption?
* **Action:**
  * **If YES:** Proceed to Phase 1B (Local-First & Ephemeral Relay Architecture Refactor) and then Phase 2.
  * **If NO:** Tune the YIN/Signalsmith C++ parameters or adjust capture settings before touching any UI/admin code.

---

## Phase 1B: Local-First Storage, Ephemeral Cloud Relay & On-Demand Plugin DSP
> **Detailed Tracker:** See `docs/local-first-relay-implementation-plan.md` for full file-level tasks, edge cases, and acceptance tests.

* **Tasks:**
  1. **Mobile Local-First Capture & Explicit Send:** Save every stopped recording locally on device by default (`FileDirectory.Document` + `op-sqlite` index). Remove auto-upload on stop and add an explicit **Send** button per recording to trigger cloud transfer on demand.
  2. **Ephemeral Cloud Relay (Cost Optimization):** Treat Supabase Storage (`memos`) and `audio_memos` strictly as a transient transfer pipe. Once the desktop plugin verifies that a downloaded `.wav` has been safely saved locally, immediately delete both the Storage object and the database row from Supabase.
  3. **Desktop Local Persistence (No Auto-DSP):** Persist downloaded original recordings locally on the user's machine (`~/Music/VoxSend/originals/`) and add startup catch-up sync for memos sent while the plugin was closed. Disable automatic autotune/MIDI extraction on download.
  4. **3 Explicit On-Demand Plugin DSP Modes:**
     * **Option 1 — Autotune:** Autotunes the original recording and saves the new autotuned `.wav` file locally (`autotuned/`).
     * **Option 2 — Extract MIDI:** Extracts MIDI directly from the **original** recording without running autotune (`midi/`).
     * **Option 3 — Autotune & Extract MIDI:** First autotunes the original recording and saves the new autotuned `.wav`, then uses **that autotuned recording** as input for MIDI extraction (`midi/`).

---

## Phase 1.5: Foundation for Multi-Tenant Architecture (Hybrid Auth)

### Step 1.5.1: Ghost / Anonymous Authentication Foundation
* **Tasks:**
  1. Update Supabase schema to ensure `audio_memos` and `memos` storage bucket rely on a `user_id` column.
  2. Implement Supabase Anonymous Sign-ins on the Mobile App (so users silently receive a real JWT upon opening the app without needing to log in).
  3. Update the Mobile App and VST to connect via dynamically generated WebSocket channels (e.g., `user_[id]_channel`) rather than a hardcoded global room.
* **Why this is here:** This ensures all database queries, inserts, and WebSocket listeners built in Phases 2 and 3 are fundamentally multi-tenant from the start. We avoid massive architecture rewrites later, while still skipping the tedious login UI for now.

---

## Phase 2: Mobile Audio Configuration & Preset Suite

### Step 2.1: Advanced OS Audio Controls
* **Tasks:**
  1. Implement **Enhanced Mode** vs. **Raw Mode** native toggles:
     * *iOS:* Set `AVAudioSessionModeVoiceChat` (Enhanced) vs. `AVAudioSessionModeMeasurement` (Raw).
     * *Android:* Set `AudioSource.VOICE_COMMUNICATION` (Enhanced) vs. `AudioSource.UNPROCESSED` (Raw).
  2. Implement **Vocal Register Bounding** metadata flags: Bass ($80-300	ext{ Hz}$), Tenor ($150-600	ext{ Hz}$), Soprano ($300-1200	ext{ Hz}$).
  3. Implement **Low-Cut High-Pass Filter (HPF)** at $80	ext{ Hz}$ / $120	ext{ Hz}$.
  4. Implement **Onset & MIDI Sensitivity Threshold** slider ($0-100\%$).
* **Verification / Test Criteria (Validation Test 1.3):**
  * Spectral analysis in DAW showing background noise attenuation in Enhanced Mode and $100\%$ phase preservation in Raw Mode.

### Step 2.2: Real-Time Level Metering & Visual Guidance
* **Tasks:**
  1. Wire decibel callbacks from `react-native-audio-api` / `react-native-sound-level` to a 60 FPS visual meter.
  2. Implement target "Sweet Spot" highlights ($-18	ext{ dBFS}$ to $-6	ext{ dBFS}$).
  3. Add clipping alerts ($>0	ext{ dBFS}$) and low-level warnings ($<-24	ext{ dBFS}$).
* **Verification / Test Criteria (Validation Test 1.2):**
  * Meter updates smoothly at $\ge 30	ext{ FPS}$ with sub-50ms visual response latency.

### Step 2.3: Device Route Listener & Preset Engine
* **Tasks:**
  1. Add native listeners for audio route changes (`AVAudioSession.routeChangeNotification` on iOS / `AudioDeviceCallback` on Android).
  2. Build JSON preset store auto-loading Factory Presets (*Phone Mic - Vocal Hum*, *Headset - On-The-Go*, *Clean Studio Stem*, *Rhythmic / Beatbox*).
* **Verification / Test Criteria (Validation Test 1.4):**
  * Plugging in a USB interface or connecting AirPods triggers an auto-preset switch within $500	ext{ ms}$.

### Step 2.4: Local Library Management & Offline Send Queue (`op-sqlite`)
* **Tasks:**
  1. Extend the `op-sqlite` local recording store (introduced in Phase 1B) with search, rename, tags, and local cleanup controls.
  2. If the user taps **Send** while offline, queue the transfer request locally and auto-flush it to the Supabase relay when network connectivity restores.
* **Verification / Test Criteria (Validation Test 1.5):**
  * Enable Airplane Mode -> Record 3 memos (saved locally by default) -> Tap **Send** on selected memos -> Disable Airplane Mode -> Confirm queued transfers upload sequentially without data loss.

---

## Phase 3: JUCE C++ VST Polish & DAW Drag-and-Drop

### Step 3.1: Studio Dark Mode UI Implementation
* **Tasks:**
  1. Override JUCE `LookAndFeel` class with exact Studio Dark Mode hex tokens:
     * App Background: `#121212`
     * Surface/Cards: `#1E1E24`
     * Primary Accent: `#14B8A6` (Electric Teal)
     * Text: `#E4E4E7`
  2. Render active horizontal audio waveform with glowing teal gradient.

### Step 3.2: On-Demand Processing Panel & Multi-Export Drag-and-Drop Engine
* **Tasks:**
  1. Polish the 3 on-demand DSP controls (`Autotune`, `Extract MIDI`, `Autotune & Extract MIDI`) with background progress feedback and key/scale selection.
  2. Implement JUCE's `performExternalDragDropOfFiles` API backed by the saved local files (`originals/`, `autotuned/`, `midi/`):
     * **Audio Export Zone:** Drags original or autotuned `.wav` stem directly onto DAW audio track.
     * **MIDI Export Zone:** Drags extracted `.mid` clip (from raw original or autotuned audio) directly onto DAW synth track.
* **Verification / Test Criteria:**
  * Test dragging into Ableton Live, FL Studio, Logic Pro, and REAPER. Verify both audio and MIDI clips place accurately on arrangement grids.

### Step 3.3: VST Local Library & Storage Manager
* **Tasks:**
  1. Build a local library browser and optional user-configurable disk management tool for `~/Music/VoxSend/` (`originals/`, `autotuned/`, `midi/`) so users can manage or archive saved takes without breaking active DAW project references.

---

## Phase 4: Authentication UI, Pairing Flow & Strict Security Polish

*(Note: The database and WebSockets are already multi-tenant thanks to Phase 1.5. This phase focuses on the user-facing login/pairing experience and locking down the security rules.)*

### Step 4.1: PostgreSQL Row-Level Security (RLS)
* **Tasks:**
  1. Write explicit RLS policies for `audio_memos` and `memos` storage bucket:
     ```sql
     CREATE POLICY "Users can only access their own audio ideas"
     ON public.audio_memos
     FOR ALL USING (auth.uid() = user_id);
     ```
  2. Write private Realtime WebSocket authorization rules on `realtime.messages`.
* **Verification / Test Criteria (Validation Test 2.1):**
  * Authenticate User A and User B. Attempt to fetch User A's memo using User B's JWT. Must return HTTP `403 Forbidden` / 0 rows.

### Step 4.2: Mobile-to-Desktop Pairing Flow
* **Tasks:**
  1. Implement 6-digit OTP or QR code pairing flow.
  2. Store Supabase Session JWTs securely:
     * *Mobile:* React Native Keychain / EncryptedSharedPreferences.
     * *Desktop:* OS Native Credential Store (macOS Keychain / Windows Credential Manager).

---

## Phase 5: Next.js Admin Panel & Production Distribution

### Step 5.1: Next.js Web Admin Dashboard
* **Tasks:**
  1. Set up Next.js 15+ App Router with `@supabase/ssr`.
  2. Build admin dashboard displaying user memos, audio waveform inspection via `wavesurfer.js`, and browser MIDI auditioning via `@tonejs/midi` + `tone.js`.
* **Verification / Test Criteria (Validation Tests 4.1, 4.2):**
  * Waveform playback runs at 60 FPS in sync with Web Audio API. Tone.js synth accurately auditions extracted MIDI notes.

### Step 5.2: Ephemeral Relay Safety TTL Maintenance
* **Tasks:**
  1. Although delivered files are deleted immediately by the desktop plugin upon verified local save, create Postgres PL/pgSQL triggers / `pg_cron` jobs to automatically purge any *undelivered* relay `.wav` files and `audio_memos` rows older than 24–72 hours so Supabase Storage stays near zero usage and avoids extra storage costs.

### Step 5.3: Cross-Platform Build & Distribution Setup
* **Tasks:**
  1. Configure `CMakeLists.txt` for dual macOS (Universal ARM64/Intel) and Windows (MSVC) compilation.
  2. Setup macOS Apple Developer code signing and notarization toolchain (`gon` / `codesign`).
  3. Register under Steinberg VST3 Developer Agreement.

---

## Master Checklist for AI Assistant

Use this checklist to track development progress:

- [x] **Phase 1: Vertical Slice / POC**
  - [x] 1.1 Supabase DB + Storage (Cloudflare Proxy deferred — not needed currently)
  - [x] 1.2 Minimal React Native (Expo) WAV Capture App
  - [x] 1.3 Barebones JUCE VST Receiver & WebSocket Sync
  - [x] 1.4 Core C++ DSP (YIN Pitch Detection + Signalsmith Autotune + MIDI)
  - [x] **POC Milestone Gate Validation**
- [x] **Phase 1B: Local-First Storage, Ephemeral Cloud Relay & On-Demand DSP** *(see `docs/local-first-relay-implementation-plan.md`)*
  - [x] 1B.1 Mobile local-first save by default (`FileDirectory.Document` + `op-sqlite`) & explicit **Send** button
  - [x] 1B.2 Ephemeral Supabase relay: verified plugin local save -> immediate cloud Storage & DB delete + safety TTL sweep (`003_ephemeral_relay_cleanup.sql` executed)
  - [x] 1B.3 Desktop local persistence (`~/Music/VoxSend/originals/`) + disable auto-DSP on download + startup catch-up fetch
  - [x] 1B.4 On-demand 3-mode DSP (`Autotune`, `Extract MIDI` from original, `Autotune & Extract MIDI` from autotuned audio) — built & verified in FL Studio
- [ ] **Phase 2: Mobile Audio Suite**
  - [ ] 2.1 OS Audio Controls (Enhanced/Raw, HPF, Register Bounding)
  - [ ] 2.2 Real-time Level Meter UI (-18 to -6 dBFS)
  - [ ] 2.3 Device Route Listener & Auto-Presets
  - [ ] 2.4 Local Library Management & Offline Send Retry Queue in `op-sqlite`
- [ ] **Phase 3: JUCE VST Polish**
  - [ ] 3.1 Studio Dark Mode GUI (`#121212`, `#1E1E24`, `#14B8A6`)
  - [ ] 3.2 On-Demand 3-Mode DSP Panel & Multi-Export Drag-and-Drop (Original/Autotuned Audio + MIDI)
  - [ ] 3.3 Persistent Local Library & Disk Storage Manager
- [ ] **Phase 4: Security & Pairing**
  - [ ] 4.1 Postgres RLS Policies & Realtime Security
  - [ ] 4.2 OTP / QR Device Pairing & Token Keychain Storage
- [ ] **Phase 5: Web Admin & Distribution**
  - [ ] 5.1 Next.js Web Dashboard (`wavesurfer.js`, `tone.js`)
  - [ ] 5.2 Ephemeral Relay Safety TTL Sweep (24–72h undelivered cleanup)
  - [ ] 5.3 CMake Build, macOS Notarization & VST3 Distribution
