End-to-End workflow details
# VoxSend End-to-End Audio Pipeline Specification

## Overview
This document outlines the complete technical workflow for **VoxSend**, from local-first mobile voice capture and explicit ephemeral cloud transfer to local desktop storage and on-demand VST pitch-correction / MIDI extraction.

The architecture leverages a **Local-First + Ephemeral Cloud Relay** model: the mobile client records and saves audio locally by default and uploads only when the user taps **Send**; Supabase serves strictly as a zero-bloat transfer pipe (auto-deleting files right after the plugin downloads and saves them locally); and the desktop VST stores recordings locally and executes heavy Digital Signal Processing (DSP) strictly on demand via three user-selected processing modes.

---

## Architecture Blueprint

```
+-------------------+   Explicit [Send] Upload  +-----------------------+
| React Native Expo | ------------------------> | Supabase Cloud Relay  |
| (Local-First App) |   (On-demand HTTPS)       | (Ephemeral Storage &  |
| • Saves WAV on    |                           |  audio_memos queue)   |
|   device by       |                           +-----------+-----------+
|   default         |                                       |         ^
+-------------------+           Realtime INSERT / Download  |         | HTTP DELETE
                                (or startup catch-up fetch) v         | after local
                                               +----------------------+ save verified
                                               |   JUCE C++ VST3/AU   |
                                               | (Saves original WAV  |
                                               |  locally; NO auto-DSP|
                                               +-----------+----------+
                                                           |
                     +-------------------------------------+-------------------------------------+
                     |                                     |                                     |
                     v                                     v                                     v
           +--------------------+                +--------------------+               +-----------------------+
           | [1] Autotune       |                | [2] Extract MIDI   |               | [3] Autotune &        |
           | original.wav       |                | original.wav       |               |     Extract MIDI      |
           | -> autotuned.wav   |                | -> original.mid    |               | original.wav          |
           | (saved locally)    |                | (no autotune)      |               | -> autotuned.wav      |
           +--------------------+                +--------------------+               | -> autotuned.mid      |
                                                                                      | (from autotuned file) |
                                                                                      +-----------------------+
```

---

## 1. Mobile Capture Phase (React Native Expo)

### Goal
Capture low-noise, high-fidelity voice memos with zero processing lag on the device.

*   **Audio Source Configuration:**
    *   **Android:** Set native audio source to `VOICE_COMMUNICATION` or `VOICE_RECOGNITION` to activate OS-level Acoustic Echo Cancellation (AEC) and Noise Suppression (NS).
    *   **iOS:** Configure `AVAudioSession` mode to `AVAudioSessionModeVoiceChat`.
*   **Recording Format:** Uncompressed 16-bit / 44.1kHz WAV (or high-bitrate AAC/M4A to save storage).
*   **Local-First Persistence (Default):** Immediately upon recording termination, the app saves the `.wav` file into persistent on-device storage (`Document` directory) and records its metadata in local `op-sqlite`. **Nothing is uploaded to the cloud automatically.**
*   **Explicit Sync Execution (`Send` Button):** When the user wants to transfer a saved recording to the desktop plugin, they tap the **Send** button on that recording. Only then does the app upload the `.wav` file to the Supabase `memos` bucket and insert a transfer row into `public.audio_memos`.

---

## 2. Ephemeral Cloud Relay Phase (Supabase)

### Goal
Provide instantaneous, zero-cost-bloat file delivery from mobile to desktop without permanent cloud storage accumulation.

*   **Database Trigger:** When the user taps **Send**, a row is inserted into `public.audio_memos` and Supabase RLS policies validate tenant ownership.
*   **VST Detection & Catch-Up:** The JUCE VST maintains an active `Supabase Realtime` WebSocket connection (plus a startup catch-up query for transfers sent while the plugin was closed).
*   **Local Disk Persistence:** Upon receiving the payload, the VST downloads the `.wav` binary and writes it atomically to a persistent local folder on the user's machine (`~/Music/VoxSend/originals/`).
*   **Immediate Cloud Auto-Delete:** Immediately **after** confirming the local file is written and valid on disk, the VST issues HTTP `DELETE` requests to remove the audio object from the Supabase Storage `memos` bucket and delete the transfer row from `public.audio_memos`. A safety TTL cleanup (24–72h) sweeps any undelivered transfers if the plugin is never opened.

---

## 3. Desktop Processing Engine (JUCE C++)

### Goal
Keep downloaded recordings untouched on disk until the user explicitly chooses how to process them, leveraging desktop CPU resources on demand.

*   **No Automatic Processing on Download:** Downloading a recording only saves the original `.wav` locally and loads it for preview/export. Neither autotune nor MIDI extraction starts automatically.
*   **Three Explicit On-Demand Processing Modes:**
    1.  **Option 1 — Autotune:** Runs monophonic YIN pitch detection (`adamski::PitchYIN`), scale snapping, and `Signalsmith Stretch` pitch shifting on the **original recording**, then saves the resulting pitch-corrected audio as a **new local `.wav` file** (`autotuned/<name>_autotuned.wav`), keeping the original intact.
    2.  **Option 2 — Extract MIDI:** Runs YIN pitch detection and RMS amplitude envelope note segmentation **directly on the original (un-autotuned) recording**, saving the extracted `.mid` file locally (`midi/<name>_original.mid`).
    3.  **Option 3 — Autotune & Extract MIDI:** First autotunes the original recording and saves the new autotuned `.wav` file locally (`autotuned/<name>_autotuned.wav`), and **then runs MIDI extraction on that newly saved autotuned recording** to produce clean, pitch-corrected MIDI (`midi/<name>_autotuned.mid`).

---

## 4. User Experience & VST Interface (DAW Workflow)

### Interface Features
1.  **Local Recording Library & Status:** Displays saved local recordings on the machine and transfer connection status.
2.  **Three Processing Action Controls:** Dedicated buttons for **Autotune**, **Extract MIDI**, and **Autotune & Extract MIDI** (executed asynchronously on a worker thread).
3.  **Audio Preview:** Audition either the **Original** or **Autotuned** vocal snippet directly inside the plugin window.
4.  **Key / Scale Selector:** Dropdown to configure the target snapping scale before running Autotune or Autotune & Extract MIDI.
5.  **Drag-and-Drop:**
    *   **Original / Autotuned Audio Drag:** Drags the saved local `.wav` stem straight into an Audio Track on the DAW arrangement grid.
    *   **MIDI Drag:** Drags the saved local `.mid` clip (from Option 2 or Option 3) straight into a DAW MIDI/Instrument track.

---

## 5. Technology Stack Summary

*   **Mobile App:** React Native (Expo), `react-native-audio-api`, `expo-file-system`, `op-sqlite`
*   **Backend / Ephemeral Relay:** Supabase (PostgreSQL, Storage, Realtime, Row Level Security)
*   **Desktop VST:** C++20, JUCE Framework, `pitch_detector` (YIN), `Signalsmith Stretch`, `ixwebsocket`
*   **Target DAWs:** Ableton Live, FL Studio, Logic Pro, Cubase