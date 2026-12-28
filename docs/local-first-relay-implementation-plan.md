# VoxSend Local-First & Ephemeral Cloud Relay Implementation Plan

> **Purpose:** Master tracking document for refactoring VoxSend from an auto-upload / auto-process POC into a **local-first, cost-optimized ephemeral cloud relay** workflow with **on-demand DSP processing modes** in the desktop plugin.

---

## 1. Summary of Workflow Changes

### Previous Flow (POC)
1. Mobile records audio -> **immediately uploads** to Supabase on release.
2. Recording stays in Supabase Storage permanently.
3. Desktop plugin downloads audio into RAM -> **automatically runs** autotune & pitch profiling.
4. Plugin exports temp files on drag-and-drop.

### New Target Flow
1. **Mobile Local-First Capture:** User records as before, and upon stopping, the `.wav` recording is **saved locally on the device by default** (zero automatic cloud upload).
2. **Explicit Send Trigger:** User selects a saved local recording and taps **Send** to transfer it to the desktop plugin via the cloud relay (Supabase).
3. **Ephemeral Cloud Relay (Zero-Bloat Storage):** Supabase acts strictly as a temporary transfer pipe. Once the plugin downloads and safely saves the recording to local disk, the plugin **immediately deletes the file from Supabase Storage and removes the transfer record from `audio_memos`**.
4. **Desktop Local Persistence (No Auto-DSP):** The plugin saves the downloaded original `.wav` file permanently to a dedicated local folder on the user's machine. **Autotune and MIDI extraction do NOT run automatically.**
5. **On-Demand 3-Mode Processing:** For any downloaded local recording, the user explicitly chooses one of three processing actions:
   - **Option 1 — Autotune:** Autotunes the original recording and saves the new autotuned `.wav` file locally (original remains intact).
   - **Option 2 — Extract MIDI:** Extracts MIDI directly from the **original (un-autotuned)** recording and saves the `.mid` file locally.
   - **Option 3 — Autotune & Extract MIDI:** First autotunes the original recording and saves the new autotuned `.wav` file locally, then runs MIDI extraction **using that newly autotuned audio** and saves the `.mid` file locally.

---

## 1.5 Core Preservation Guardrails (Do-Not-Harm Rules)

> [!IMPORTANT]
> These changes are strictly **workflow and storage orchestration** updates. The core working behavior of existing audio, DSP, and sync engines **must remain intact**—do not rewrite, retune, or break their internal logic:

| Core Mechanism | Source File | What MUST Stay Unchanged |
| :--- | :--- | :--- |
| **Audio Capture Format** | `mobile/src/app/index.tsx` | `react-native-audio-api` mono 16-bit / 44.1 kHz PCM WAV (`FileFormat.Wav`, `BitDepth.Bit16`, `channelCount: 1`, `sampleRate: 44100`) and press-and-hold UX. |
| **Supabase Upload & Realtime Sync** | `mobile/src/app/index.tsx`, `plugin/Source/PluginProcessor.cpp` | Existing `memos` bucket upload, `public.audio_memos` `INSERT` trigger, and `ixwebsocket` Phoenix Realtime WebSocket handshake (`phx_join` on `realtime:public:audio_memos`). |
| **Autotune DSP Math** | `plugin/Source/PluginProcessor.cpp` | Exact `adamski::PitchYIN` (1024-sample window, 50–2000 Hz range) + chromatic semitone snapping (`69 + 12 * log2(f / 440)`) + `SignalsmithStretch` chunk processing (`chunkSize = 1024`, `presetDefault`). |
| **MIDI Extraction Math** | `plugin/Source/PluginProcessor.cpp` | Exact RMS envelope follower (`0.1 * rms + 0.9 * prev`), `-40 dB` threshold (`0.8` hysteresis), `2205`-sample debounce, `120 BPM` / `960 TPQN` timing, and `noteOn`/`noteOff` segmentation. |
| **DAW Drag-and-Drop & Playback** | `plugin/Source/PluginEditor.cpp`, `PluginProcessor.cpp` | `performExternalDragDropOfFiles` behavior and `SpinLock`-guarded audio playback in `processBlock`. |

**Rule of thumb:** Move/wrap existing working code verbatim into callable functions triggered by the new buttons and lifecycle hooks—only change **when** they run and **which file/buffer** they read from and write to.

---

## 2. End-to-End Architecture Diagram (New Flow)

```
┌─────────────────────────────────────────┐
│        MOBILE APP (React Native)        │
│                                         │
│  1. Record Audio (16-bit / 44.1kHz WAV) │
│  2. Save Locally by Default             │
│     (Document Dir + op-sqlite index)    │
│  3. User taps [Send] on a recording     │
└───────────────────┬─────────────────────┘
                    │ Explicit Upload (HTTPS)
                    ▼
┌─────────────────────────────────────────┐
│     SUPABASE (Ephemeral Cloud Relay)    │
│                                         │
│  • Storage bucket: `memos` (transient)  │
│  • Table: `audio_memos` (transfer queue)│
│  • Realtime INSERT event -> Plugin      │
│  • Auto-deleted right after verified    │
│    plugin download (+ safety TTL sweep) │
└───────────────┬────────────▲────────────┘
                │ Download   │ Delete after
                │ (HTTPS)    │ local save verified
                ▼            │
┌─────────────────────────────────────────┐
│       DESKTOP PLUGIN (JUCE C++)         │
│                                         │
│  1. Atomic save original `.wav` locally │
│     (~/Music/VoxSend/originals/)        │
│  2. Trigger Cloud Delete (Storage + DB) │
│  3. Ready & Idle (NO Auto-DSP)          │
│                                         │
│  User chooses on-demand action:         │
│  ┌───────────────────────────────────┐  │
│  │ [1] Autotune                      │  │
│  │     original -> autotuned.wav     │  │
│  ├───────────────────────────────────┤  │
│  │ [2] Extract MIDI                  │  │
│  │     original -> original.mid      │  │
│  ├───────────────────────────────────┤  │
│  │ [3] Autotune & Extract MIDI       │  │
│  │     original -> autotuned.wav     │  │
│  │              -> autotuned.mid     │  │
│  └───────────────────────────────────┘  │
│  4. Preview & Drag-and-Drop to DAW      │
└─────────────────────────────────────────┘
```

---

## 3. Detailed Implementation Workstreams

### Workstream A: Mobile App — Local-First Storage & Explicit "Send"
**Target files:** `mobile/src/app/index.tsx`, new `mobile/src/storage/` (SQLite + file helper), `mobile/src/utils/supabase.ts`

#### A.1 Persistent Local File Storage
- [x] Switch recording destination from ephemeral `FileDirectory.Cache` to persistent app document storage (e.g., `FileDirectory.Document` or moving the recorded file via `expo-file-system` into `${documentDirectory}recordings/`).
- [x] Use clean, collision-free filenames (e.g., `voxsend_<timestamp>.wav`).
- [x] Verify recordings survive app restarts and OS cache sweeps *(verified on device)*.

#### A.2 Local Recording Index (`op-sqlite`)
- [x] Create local SQLite database & `local_recordings` table using already-installed `@op-engineering/op-sqlite`:
  - `id` (TEXT PRIMARY KEY / UUID)
  - `title` (TEXT — default timestamp label, optional rename later)
  - `local_path` (TEXT NOT NULL)
  - `duration` (REAL)
  - `sample_rate` (INTEGER DEFAULT 44100)
  - `file_size_bytes` (INTEGER)
  - `created_at` (TEXT ISO8601)
  - `transfer_status` (TEXT: `'local'` | `'sending'` | `'sent'` | `'failed'`)
  - `last_sent_at` (TEXT NULL)
- [x] On `handlePressOut` (recording stop):
  - Save the WAV file locally and insert a row into `local_recordings` with `transfer_status = 'local'`.
  - **Remove** the automatic `uploadToSupabase()` call from `handlePressOut`.

#### A.3 Mobile UI — Saved Recordings List & "Send" Action
- [x] Keep the existing Hold-to-Record capture interaction.
- [x] Display a local recordings list below/alongside the recorder showing saved takes (title/timestamp, duration, transfer status badge).
- [x] Add an explicit **Send** button on each saved recording (and/or quick-action bar for the just-recorded take):
  - Sets `transfer_status = 'sending'` and disables duplicate taps while uploading.
  - Uploads `.wav` to Supabase Storage bucket `memos` and inserts the transfer record into `public.audio_memos`.
  - On success: updates `transfer_status = 'sent'` and `last_sent_at` (local copy stays safely on device so the user can re-send later if needed).
  - On failure (e.g., offline): updates `transfer_status = 'failed'`, preserves local file, and lets the user retry.
- [x] Add basic local playback preview and local delete action (deletes local `.wav` + SQLite row) so users can manage on-device recordings cleanly.

---

### Workstream B: Supabase Cloud — Ephemeral Transfer Relay & Auto-Cleanup
**Target files:** `testing/supabase/migrations/001_create_audio_memos.sql`, `testing/supabase/migrations/002_create_storage_bucket.sql`, new `testing/supabase/migrations/003_ephemeral_relay_cleanup.sql`

#### B.1 Relay Schema & Policies Verification
- [x] Confirm `DELETE` policies are active on both `storage.objects` (`bucket_id = 'memos'`) and `public.audio_memos` so the desktop plugin can delete delivered items cleanly. *(Verified in `001_create_audio_memos.sql` and `002_create_storage_bucket.sql`, and guarded idempotently in `003_ephemeral_relay_cleanup.sql`.)*
- [x] Ensure Realtime payload includes both `id` and `storage_path` (and optionally `filename`, `duration`) so the plugin has everything needed to download and then delete both Storage object and DB row. *(Postgres Realtime sends the full inserted row including `id` and `storage_path`.)*
- [x] Update `audio_memos` table comment to reflect transient ephemeral relay behavior while keeping the existing `'uploaded'` default compatible with the mobile upload contract.

#### B.2 Safety TTL Sweep (Cost Protection Fallback)
- [x] Add a lightweight scheduled cleanup job (`pg_cron` / SQL helper documented in migration `003_ephemeral_relay_cleanup.sql`) to purge any undelivered relay files & rows older than **24–72 hours** (handles the edge case where a user taps **Send** on mobile while the desktop plugin is never opened). *(Run the migration in Supabase SQL Editor and optionally enable `pg_cron`.)*

---

### Workstream C: Desktop Plugin — Local Disk Persistence, Catch-Up Sync & Cloud Auto-Delete
**Target files:** `plugin/Source/PluginProcessor.h`, `plugin/Source/PluginProcessor.cpp`, `plugin/Source/Config.h.in`

#### C.1 Dedicated Local Storage Directory Structure
- [x] Define a persistent VoxSend local directory on the user's machine (e.g., `juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("VoxSend")` -> `~/Music/VoxSend/` on macOS, `Documents/VoxSend/` or `Music/VoxSend/` on Windows):
  ```
  ~/Music/VoxSend/
  ├── originals/     # Raw downloaded .wav recordings (never overwritten)
  ├── autotuned/     # Generated autotuned .wav outputs
  └── midi/          # Extracted .mid outputs (both raw & autotuned)
  ```
- [x] Ensure subdirectories are created automatically on plugin startup if missing.

#### C.2 Download, Atomic Local Save & Cloud Deletion Pipeline
- [x] Move download + disk I/O + cloud delete onto a **dedicated background worker thread** (`juce::ThreadPool`) so neither the WebSocket callback thread nor the audio/UI thread blocks.
- [x] In `downloadAudioMemo(memoId, storagePath)`:
  1. Download `.wav` binary from Supabase Storage (include `apikey` and `Authorization: Bearer <key>` headers so it works with private buckets as well).
  2. Validate the binary payload is a readable WAV via `juce::WavAudioFormat`.
  3. **Atomic local write:** Write to `originals/<baseName>.wav.tmp`, flush, verify file size > 0, and rename/move to `originals/<baseName>.wav`.
  4. **Load original audio into memory (`originalBuffer`)** and record `currentOriginalFile`.
  5. **Do NOT run pitch detection, autotune, or MIDI extraction here.** Reset any previous `autotunedBuffer`, `currentAutotunedFile`, and `currentMidiFile` state and set status to `"Saved locally. Ready to process."`.
  6. **Cloud Cleanup (ONLY after step 3 succeeds):**
     - Issue HTTP `DELETE` to Supabase Storage: `DELETE <ENV_SUPABASE_URL>/storage/v1/object/<BUCKET>/<storagePath>` (with `apikey` and `Authorization: Bearer <key>` headers).
     - Issue HTTP `DELETE` to Supabase PostgREST: `DELETE <ENV_SUPABASE_URL>/rest/v1/audio_memos?id=eq.<memoId>` (with `apikey` and `Authorization: Bearer <key>` headers).
     - Handle `404` gracefully (idempotent in case of duplicate notification) and log any cleanup error without losing the already-saved local file.

#### C.3 Startup Catch-Up Fetch (Offline Plugin Support)
- [x] When the plugin connects to Supabase (on WebSocket `Open` / startup), query `GET /rest/v1/audio_memos?select=id,storage_path,created_at&order=created_at.asc` to fetch any recordings sent while the plugin was closed.
- [x] Process each pending record through the exact same download -> atomic local save -> cloud delete pipeline.

---

### Workstream D: Desktop Plugin — On-Demand 3-Mode DSP Engine & UI
**Target files:** `plugin/Source/PluginProcessor.h`, `plugin/Source/PluginProcessor.cpp`, `plugin/Source/PluginEditor.h`, `plugin/Source/PluginEditor.cpp`

#### D.1 Wrap Existing DSP Logic Verbatim (Do Not Rewrite Math)
- [x] Separate processor audio state cleanly:
  - `originalBuffer` + `currentOriginalFile` (`originals/<baseName>.wav`)
  - `autotunedBuffer` + `currentAutotunedFile` (`autotuned/<baseName>_autotuned.wav`)
  - `currentMidiFile` (`midi/<baseName>_original.mid` or `midi/<baseName>_autotuned.mid`)
  - `activePlaybackSource` (`Original` vs `Autotuned`)
  - `isProcessing` (`std::atomic<bool>`) to guard concurrent DSP jobs and show UI status
- [x] Move the existing working DSP blocks verbatim into reusable helper methods (executed on a background thread without changing algorithm parameters):
  - `runAutotune(const juce::AudioBuffer<float>& source, double sampleRate) -> juce::AudioBuffer<float>`:
    - Moves the existing `adamski::PitchYIN` + chromatic semitone snapping + `SignalsmithStretch` loop as-is.
  - `saveWavBufferToFile(const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& targetFile) -> bool`:
    - Writes 16-bit WAV atomically to disk using the existing `juce::WavAudioFormat` writer logic.
  - `extractMidiFromBuffer(const juce::AudioBuffer<float>& source, double sampleRate, const juce::File& targetMidiFile) -> bool`:
    - Moves the existing RMS envelope follower (`-40 dB`, `0.8` hysteresis, `2205`-sample debounce, `120 BPM` / `960 TPQN`) as-is, running `adamski::PitchYIN` on whichever `source` buffer is passed in (original for Option 2, newly autotuned for Option 3).
    - Writes standard `.mid` file to `targetMidiFile`.

#### D.2 Implement the 3 Explicit Processing Options
- [x] **Option 1 — `processAutotuneOnly()`:**
  - Guards: requires `originalBuffer` loaded and `!isProcessing`.
  - Runs `runAutotune(originalBuffer)` -> saves to `autotuned/<baseName>_autotuned.wav`.
  - Updates `autotunedBuffer` & `currentAutotunedFile` under `bufferLock`.
  - Sets status: `"Autotuned audio saved."`
- [x] **Option 2 — `processExtractMidiOnly()`:**
  - Guards: requires `originalBuffer` loaded and `!isProcessing`.
  - Runs `extractMidiFromBuffer(originalBuffer, ..., midi/<baseName>_original.mid)` **without running autotune**.
  - Updates `currentMidiFile`.
  - Sets status: `"MIDI extracted from original recording."`
- [x] **Option 3 — `processAutotuneAndExtractMidi()`:**
  - Guards: requires `originalBuffer` loaded and `!isProcessing`.
  - Step 1: Runs `runAutotune(originalBuffer)` and saves the new autotuned `.wav` file to `autotuned/<baseName>_autotuned.wav`.
  - Step 2: Passes **that newly generated `autotunedBuffer`** into `extractMidiFromBuffer(autotunedBuffer, ..., midi/<baseName>_autotuned.mid)`.
  - Updates `autotunedBuffer`, `currentAutotunedFile`, and `currentMidiFile`.
  - Sets status: `"Autotuned audio & MIDI saved."`

#### D.3 Plugin Editor UI Updates
- [x] Update `PluginEditor` layout to reflect the new workflow clearly:
  - **Status & Active File Display:** Shows connection state, currently loaded local file name, and processing status.
  - **Local Library Selector (or Latest Received File Indicator):** Lets user see/select saved local recordings in `~/Music/VoxSend/originals/` across sessions.
  - **3 Processing Mode Buttons** (disabled while no file is loaded or while `isProcessing` is true):
    1. `Autotune`
    2. `Extract MIDI`
    3. `Autotune & Extract MIDI`
  - **Playback Controls:**
    - `Play Original` (enabled as soon as recording is saved locally)
    - `Play Autotuned` (enabled after Option 1 or Option 3 completes)
  - **DAW Drag-and-Drop Export Controls:**
    - `Drag Original Audio` -> drags `currentOriginalFile` directly (no temp regeneration needed)
    - `Drag Autotuned Audio` -> drags `currentAutotunedFile` (enabled once generated)
    - `Drag MIDI` -> drags `currentMidiFile` (enabled once generated)

---

### Workstream E: End-to-End Verification & Edge Cases

#### E.1 Functional Acceptance Tests
- [x] **Test A (Mobile Local-First):** Record a 5-second memo -> stop recording -> verify `.wav` exists in mobile persistent document storage and `op-sqlite`, and **zero** files/rows appear in Supabase.
- [x] **Test B (Explicit Send):** Tap **Send** on the saved recording -> verify `.wav` uploads to Supabase Storage and row appears in `audio_memos`.
- [x] **Test C (Plugin Download + Cloud Auto-Delete):** With plugin open, verify plugin downloads `.wav`, saves it to `~/Music/VoxSend/originals/`, and **immediately deletes** both the object in Supabase Storage `memos` and the row in `public.audio_memos`.
- [x] **Test D (No Auto-DSP):** Verify that right after download, no autotuned `.wav` and no `.mid` exist yet, and CPU stays idle until user clicks a processing option.
- [x] **Test E (Option 1 — Autotune):** Click **Autotune** -> verify `autotuned/<name>_autotuned.wav` is saved on disk, original file is untouched, no `.mid` file is generated, and autotuned audio plays/drags to DAW.
- [x] **Test F (Option 2 — Extract MIDI):** On a fresh recording, click **Extract MIDI** -> verify `midi/<name>_original.mid` is extracted directly from the un-autotuned original, no autotuned `.wav` is created, and MIDI drags to DAW.
- [x] **Test G (Option 3 — Autotune & Extract MIDI):** Click **Autotune & Extract MIDI** -> verify `autotuned/<name>_autotuned.wav` is saved first, then `midi/<name>_autotuned.mid` is extracted from the autotuned audio (comparing pitch accuracy against Option 2 on a slightly off-pitch hum), and both drag cleanly to DAW.
- [ ] **Test H (Offline Plugin Catch-Up):** Close plugin -> tap **Send** on mobile -> reopen plugin -> verify plugin fetches the pending transfer on startup, saves it locally, and deletes it from cloud. *(Code implemented; verify when convenient.)*

#### E.2 Edge Cases to Guard Against
- [ ] **Download or disk-write failure:** Never send cloud `DELETE` if download is incomplete, WAV header is invalid, or local disk write fails.
- [ ] **Multiple plugin instances open in DAW:** Handle HTTP `404` on cloud download/delete gracefully without crashing or corrupting state.
- [ ] **Mobile sends while offline:** Keep local file intact, show `"Failed — Tap to Retry"` state, never lose the recording.
- [ ] **Re-sending an already sent local recording:** Generates a new transfer filename/ID in Supabase so it transfers cleanly without colliding.
- [ ] **Re-running processing options:** Overwrites or versions the output file cleanly without blocking the audio thread (`SpinLock` / atomic swap).

---

## 4. Master Progress Tracker

- [x] **Workstream A:** Mobile Local-First Storage & Explicit Send Button *(verified on device)*
  - [x] A.1 Persistent `.wav` storage (`FileDirectory.Document` / `expo-file-system`)
  - [x] A.2 `op-sqlite` local recordings schema & CRUD layer
  - [x] A.3 Local recordings list UI + explicit **Send**, preview & local delete actions
- [x] **Workstream B:** Supabase Ephemeral Relay Configuration *(migration executed in Supabase)*
  - [x] B.1 Verify Storage & DB `DELETE` policies and Realtime payload fields
  - [x] B.2 Add safety TTL cleanup migration (`003_ephemeral_relay_cleanup.sql`)
- [x] **Workstream C:** Desktop Plugin Local Persistence & Cloud Auto-Delete *(built & verified in FL Studio)*
  - [x] C.1 Create persistent local directory structure (`originals/`, `autotuned/`, `midi/`)
  - [x] C.2 Atomic download -> save locally -> HTTP `DELETE` Storage + DB row (no auto-DSP)
  - [x] C.3 Startup catch-up fetch for pending transfers sent while plugin was closed
- [x] **Workstream D:** Desktop Plugin On-Demand 3-Mode DSP & UI *(built & verified in FL Studio)*
  - [x] D.1 Decouple reusable DSP helpers (`runAutotune`, `saveWavBufferToFile`, `extractMidiFromBuffer`)
  - [x] D.2 Wire Option 1 (`Autotune`), Option 2 (`Extract MIDI`), Option 3 (`Autotune & Extract MIDI`) on worker thread
  - [x] D.3 Update `PluginEditor` UI with 3 processing buttons, Original/Autotuned playback & drag-and-drop exports
- [x] **Workstream E:** End-to-End Verification (Tests A–G verified; Test H optional follow-up)
