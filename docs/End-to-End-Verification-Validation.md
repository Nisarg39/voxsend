End-to-End Validation & Verification Specification
# VoxSend End-to-End Validation & Verification Specification

This specification provides a systematic checklist, testing procedure, and acceptance criteria suite for verifying every layer of the **VoxSend** stack. Follow these test suites sequentially to ensure that your mobile capture terminal, Supabase backend, JUCE C++ VST plugin, and Next.js web dashboard perform reliably under production conditions.

---

## 1. Mobile Audio Capture & Hardware Presets (React Native Expo)

### Test 1.1: Audio Binary & Signal Purity Verification
*   **Objective:** Confirm that recorded audio is uncompressed, correctly formatted, and free of sample rate conversion artifacts.
*   **Procedure:**
    1. Record a 10-second reference tone (e.g., $440\text{ Hz}$ sine wave played from studio monitors) inside the app.
    2. Export the generated `.wav` file from local storage to a desktop machine.
    3. Open the file in an audio editor (Audacity / iZotope RX / DAW) or inspect via `ffprobe`.
*   **Acceptance Criteria:**
    *   **Codec:** `pcm_s16le` (16-bit Signed Integer PCM).
    *   **Sample Rate:** $44,100\text{ Hz}$ (Zero downsampling to $16\text{ kHz}$ or $22.05\text{ kHz}$).
    *   **Channels:** $1$ (Mono).
    *   **Bitrate:** $705.6\text{ kbps}$ constant bitrate.

### Test 1.2: Real-Time Metering & Sweet-Spot Calibration
*   **Objective:** Validate that the decibel meter accurately reflects input gain and triggers clipping/low-level warnings.
*   **Procedure:**
    1. Hum softly (low gain) $\rightarrow$ check if meter reads below $-24\text{ dBFS}$ (Orange / Dim status).
    2. Hum at normal studio volume $\rightarrow$ check if meter falls squarely inside the green sweet spot ($-18\text{ dBFS}$ to $-6\text{ dBFS}$).
    3. Shout or place phone directly in front of a loud speaker $\rightarrow$ check if meter hits $0\text{ dBFS}$ and triggers the red clipping warning.
*   **Acceptance Criteria:** Meter UI updates smoothly at $\ge 30\text{ FPS}$ with sub-50ms visual response latency.

### Test 1.3: OS Hardware DSP Mode Isolation
*   **Objective:** Verify that **Raw Mode** bypasses OS noise gates while **Enhanced Mode** engages hardware suppression.
*   **Procedure:**
    1. Turn on a room fan or background pink noise.
    2. **Run Enhanced Mode Test:** Record a 5-second vocal hum using `VOICE_COMMUNICATION` (Android) / `AVAudioSessionModeVoiceChat` (iOS).
    3. **Run Raw Mode Test:** Record the same hum using `UNPROCESSED` (Android) / `AVAudioSessionModeMeasurement` (iOS).
    4. Inspect spectral noise floors in DAW.
*   **Acceptance Criteria:**
    *   Enhanced Mode shows visible attenuation of steady background noise in the $0\text{ Hz} - 500\text{ Hz}$ spectrum.
    *   Raw Mode preserves $100\%$ of natural acoustic room harmonics and phase alignment.

### Test 1.4: Hardware Route Detection & Auto-Preset Loading
*   **Objective:** Ensure connecting external hardware auto-loads the correct audio preset.
*   **Procedure:**
    1. Launch the app with built-in phone mic active $\rightarrow$ confirm "Phone Mic - Vocal Hum" preset is active.
    2. Plug in a USB Audio Interface or pair AirPods $\rightarrow$ observe state change.
*   **Acceptance Criteria:**
    *   App catches route change event within $500\text{ ms}$.
    *   UI displays toast notification (e.g., *"Loaded Preset: Studio USB Mic"*).
    *   Active preset JSON automatically updates gain and mode flags.

### Test 1.5: Local-First Default Save, Explicit Send & Offline Retry
*   **Objective:** Guarantee that recordings save locally by default (zero unintended cloud uploads) and never lose data when tapping **Send** offline.
*   **Procedure:**
    1. Record a vocal memo while online and stop recording -> verify `.wav` is saved in local persistent storage + `op-sqlite` and **zero** files/rows appear in Supabase.
    2. Turn on Airplane Mode, record 3 additional memos, and tap **Send** on 2 of them.
    3. Turn off Airplane Mode.
*   **Acceptance Criteria:**
    *   No recording is uploaded until the user explicitly taps **Send**.
    *   App auto-detects network restoration and uploads only the 2 explicitly queued memos sequentially to Supabase Storage without dropping data, leaving unsent local memos strictly on device.

---

## 2. Supabase Cloud Pipeline & Realtime Sync

### Test 2.1: Row-Level Security (RLS) & Multi-Tenant Isolation
*   **Objective:** Verify that users can only read and write their own audio memos and devices.
*   **Procedure:**
    1. Authenticate User A and User B.
    2. User A uploads audio memo `memo_A.wav`.
    3. Attempt to fetch `memo_A.wav` using User B's auth token.
*   **Acceptance Criteria:** Supabase returns HTTP `403 Forbidden` / $0$ rows returned.

### Test 2.2: Realtime Sync Latency Benchmark
*   **Objective:** Test the speed from explicit mobile **Send** upload completion to VST notification.
*   **Procedure:**
    1. Connect JUCE VST plugin to Supabase Realtime channel (`device_pairing_id`).
    2. Tap **Send** on a locally saved mobile memo.
    3. Measure timestamp delta between mobile `upload_complete` event and VST WebSocket payload arrival.
*   **Acceptance Criteria:** Total notification latency is $< 250\text{ ms}$ over standard 4G/5G/Wi-Fi connection.

### Test 2.3: Ephemeral Cloud Relay & Verified Auto-Deletion
*   **Objective:** Confirm Supabase Storage and `audio_memos` act purely as a clean transfer pipe with zero leftover files after delivery.
*   **Procedure:**
    1. Tap **Send** on a saved mobile memo while the desktop plugin is running.
    2. Confirm the plugin saves the original `.wav` to local disk (`~/Music/VoxSend/originals/`).
    3. Query Supabase Storage bucket `memos` and table `public.audio_memos`.
    4. Repeat with a simulated local disk write failure to verify cloud deletion is skipped on failure.
*   **Acceptance Criteria:**
    *   Upon verified local save, both the `.wav` object in Supabase Storage and the row in `public.audio_memos` are deleted automatically (`0` residual cloud objects/rows).
    *   If local save fails, the cloud object remains intact for retry.
    *   If the plugin was closed during **Send**, reopening it downloads the pending memo, saves it locally, and deletes it from cloud.

---

## 3. Desktop VST DSP Engine (JUCE C++)

### Test 3.1: Fundamental Frequency ($F_0$) Pitch Detection Calibration
*   **Objective:** Test YIN/MPM algorithm precision against known pure reference frequencies.
*   **Procedure:**
    1. Pass pure test WAV files through the DSP engine:
       *   $110.00\text{ Hz}$ (A2)
       *   $220.00\text{ Hz}$ (A3)
       *   $440.00\text{ Hz}$ (A4)
       *   $880.00\text{ Hz}$ (A5)
*   **Acceptance Criteria:**
    *   Detected $F_0$ error is within $\pm 1.5\text{ cents}$ ($<0.1\text{ Hz}$ variance at $440\text{ Hz}$).
    *   Applying Vocal Register bounding ($150\text{ Hz} - 600\text{ Hz}$) successfully ignores a $50\text{ Hz}$ hum or $2000\text{ Hz}$ overtone spike.

### Test 3.2: Pitch-to-MIDI Note Segmentation & Onsets
*   **Objective:** Verify accurate conversion of vocal hums into clean MIDI `NoteOn` / `NoteOff` events.
*   **Procedure:**
    1. Feed a 3-note staccato vocal hum (e.g., C3 $\rightarrow$ E3 $\rightarrow$ G3) into the VST engine.
    2. Export generated MIDI file into DAW track.
*   **Acceptance Criteria:**
    *   Exactly 3 distinct MIDI notes are generated.
    *   No spurious 16th-note "glitch" notes between transitions.
    *   Note start timing ($T_{\text{start}}$) aligns within $\pm 15\text{ ms}$ of audio envelope attack.

### Test 3.3: Autotune Phase Integrity & Formant Check
*   **Objective:** Ensure *Signalsmith Stretch* pitch shifting introduces zero phase tearing or metallic ringing.
*   **Procedure:**
    1. Record a vocal hum off-pitch by $+40\text{ cents}$.
    2. Pass through VST autotune module with snap scale set to $100\%$ chromatic.
    3. Perform null-test / spectral analysis against original vocal.
*   **Acceptance Criteria:**
    *   Output audio pitch is centered exactly at $0.00\text{ cents}$ offset from target scale note.
    *   Formant structure remains stable without "chipmunk" or "robot" artifacts on shifts up to $\pm 300\text{ cents}$.

### Test 3.4: Local Persistence & 3-Mode On-Demand DSP Verification
*   **Objective:** Verify that downloaded recordings persist locally without triggering automatic DSP, and that all 3 manual processing modes produce the exact expected outputs.
*   **Procedure:**
    1. Send a new recording from mobile to plugin. Immediately inspect `~/Music/VoxSend/` before clicking any processing button.
    2. Click **Option 1 — Autotune** -> inspect saved files.
    3. On a fresh downloaded recording, click **Option 2 — Extract MIDI** -> inspect saved files.
    4. Click **Option 3 — Autotune & Extract MIDI** -> inspect saved files and compare MIDI pitch consistency against Option 2 using a slightly detuned hum.
*   **Acceptance Criteria:**
    *   Right after download: only `originals/<name>.wav` exists; **no** autotuned `.wav` and **no** `.mid` are generated automatically.
    *   **Option 1:** Creates `autotuned/<name>_autotuned.wav` while leaving the original untouched; creates no `.mid`.
    *   **Option 2:** Creates `midi/<name>_original.mid` directly from the original un-autotuned recording; creates no autotuned `.wav`.
    *   **Option 3:** Creates `autotuned/<name>_autotuned.wav` first, then extracts `midi/<name>_autotuned.mid` from the newly autotuned audio.

---

## 4. Next.js Web Admin & Audio Visualizer

### Test 4.1: Waveform & Pitch Overlay Accuracy
*   **Objective:** Verify `wavesurfer.js` canvas correctly renders peak audio data and pitch overlays.
*   **Procedure:**
    1. Load recorded `.wav` file in Next.js dashboard.
    2. Check waveform zoom, playhead tracking, and pitch curve alignment.
*   **Acceptance Criteria:** Audio playhead moves in perfect lockstep with Web Audio API playback without visual stutters ($60\text{ FPS}$).

### Test 4.2: In-Browser MIDI Auditioning
*   **Objective:** Test `@tonejs/midi` parsing and browser playback.
*   **Procedure:**
    1. Click "Audition MIDI" on any processed audio memo card.
*   **Acceptance Criteria:** `Tone.js` synth triggers correct pitch and duration matching the visual pitch graph.

---

## 5. End-to-End System Integration Matrix

| Step | Component | Action | Verification Standard |
| :--- | :--- | :--- | :--- |
| **1** | Mobile App | Record 5s vocal hum & stop | Valid 16-bit 44.1kHz WAV saved locally by default (zero cloud upload) |
| **2** | Mobile App | User taps **Send** on saved take | Supabase Storage `memos` receives `.wav` + `audio_memos` row inserted |
| **3** | Supabase | Postgres trigger / Realtime WS | VST plugin receives JSON payload within 250ms (or via startup catch-up) |
| **4** | Desktop VST | Background WAV fetch & local save | Original `.wav` atomically saved to `~/Music/VoxSend/originals/`; **no auto-DSP** |
| **5** | Desktop VST | Post-download cloud cleanup | Both Supabase Storage object and `audio_memos` row are deleted (`0` cloud bloat) |
| **6** | Desktop VST | User selects Option 1 / 2 / 3 | Option 1 saves autotuned `.wav`; Option 2 extracts MIDI from raw original; Option 3 autotunes & saves `.wav` then extracts MIDI from the autotuned file |
| **7** | Desktop VST | Drag-and-Drop to DAW | Saved `.wav` (original or autotuned) and/or `.mid` drop cleanly onto DAW tracks |