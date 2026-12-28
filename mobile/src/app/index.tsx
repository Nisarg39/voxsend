import {
  Alert,
  FlatList,
  PermissionsAndroid,
  Platform,
  Pressable,
  SafeAreaView,
  Text,
  View,
} from 'react-native';
import { useCallback, useEffect, useRef, useState } from 'react';
import {
  AudioBufferSourceNode,
  AudioContext,
  AudioRecorder,
  BitDepth,
  FileDirectory,
  FileFormat,
} from 'react-native-audio-api';
import { sendRecordingToPlugin } from '../services/transferService';
import {
  deleteLocalRecordingFile,
  formatFileSize,
  formatRecordingTitle,
  getLocalFileUri,
  persistRecordingFile,
} from '../storage/fileStorage';
import {
  deleteLocalRecordingRow,
  initRecordingsDb,
  insertLocalRecording,
  listLocalRecordings,
  type LocalRecording,
  type TransferStatus,
  updateRecordingTransferStatus,
} from '../storage/recordingsDb';

const STATUS_META: Record<TransferStatus, { label: string; dotClass: string; textClass: string }> = {
  local: { label: 'LOCAL', dotClass: 'bg-zinc-400', textClass: 'text-zinc-400' },
  sending: { label: 'SENDING', dotClass: 'bg-amber-400', textClass: 'text-amber-400' },
  sent: { label: 'SENT', dotClass: 'bg-teal-500', textClass: 'text-teal-400' },
  failed: { label: 'FAILED', dotClass: 'bg-red-500', textClass: 'text-red-400' },
};

export default function Index() {
  const [isRecording, setIsRecording] = useState(false);
  const [duration, setDuration] = useState(0);
  const [recordings, setRecordings] = useState<LocalRecording[]>([]);
  const [sendingIds, setSendingIds] = useState<Record<string, boolean>>({});
  const [playingId, setPlayingId] = useState<string | null>(null);
  const [statusNote, setStatusNote] = useState('Saved locally on device. Tap Send to sync.');

  const recorderRef = useRef<AudioRecorder | null>(null);
  const timerRef = useRef<ReturnType<typeof setInterval> | null>(null);
  const audioContextRef = useRef<AudioContext | null>(null);
  const activeSourceRef = useRef<AudioBufferSourceNode | null>(null);

  const stopPlayback = useCallback(() => {
    if (activeSourceRef.current) {
      try {
        activeSourceRef.current.stop();
        activeSourceRef.current.disconnect();
      } catch {
        // Ignore if source already ended
      }
      activeSourceRef.current = null;
    }
    setPlayingId(null);
  }, []);

  const loadRecordings = useCallback(async () => {
    try {
      await initRecordingsDb();
      const rows = await listLocalRecordings();
      setRecordings(rows);
    } catch (e: unknown) {
      const message = e instanceof Error ? e.message : 'Unable to load local recordings.';
      Alert.alert('Storage Error', message);
    }
  }, []);

  useEffect(() => {
    recorderRef.current = new AudioRecorder();
    recorderRef.current.enableFileOutput({
      format: FileFormat.Wav,
      directory: FileDirectory.Document,
      fileNamePrefix: 'voxsend_memo',
      channelCount: 1,
      preset: {
        sampleRate: 44100,
        bitDepth: BitDepth.Bit16,
        bitRate: 705600,
        iosQuality: 4,
        flacCompressionLevel: 0,
      },
    });

    loadRecordings();

    return () => {
      if (timerRef.current) clearInterval(timerRef.current);
      if (recorderRef.current?.isRecording()) {
        recorderRef.current.stop();
      }
      stopPlayback();
      if (audioContextRef.current) {
        audioContextRef.current.close().catch(() => undefined);
        audioContextRef.current = null;
      }
    };
  }, [loadRecordings, stopPlayback]);

  const requestPermissions = async () => {
    if (Platform.OS === 'android') {
      try {
        const granted = await PermissionsAndroid.request(
          PermissionsAndroid.PERMISSIONS.RECORD_AUDIO,
          {
            title: 'Microphone Permission',
            message: 'VoxSend needs access to your microphone to record audio.',
            buttonNeutral: 'Ask Me Later',
            buttonNegative: 'Cancel',
            buttonPositive: 'OK',
          }
        );
        return granted === PermissionsAndroid.RESULTS.GRANTED;
      } catch (err) {
        console.warn(err);
        return false;
      }
    }
    return true; // iOS handles automatically via Info.plist config
  };

  const handlePressIn = async () => {
    if (!recorderRef.current) return;
    try {
      stopPlayback();
      const hasPermission = await requestPermissions();
      if (!hasPermission) {
        Alert.alert('Permission Denied', 'Microphone permission is required.');
        return;
      }

      const result = await recorderRef.current.start();
      if (result.status === 'error') {
        Alert.alert('Recording failed to start', result.message);
        return;
      }

      setIsRecording(true);
      setDuration(0);
      setStatusNote('Capturing 16-bit / 44.1 kHz WAV...');
      timerRef.current = setInterval(() => {
        setDuration((prev) => prev + 1);
      }, 1000);
    } catch (e: unknown) {
      const message = e instanceof Error ? e.message : 'Unknown error';
      Alert.alert('Recording failed', message);
    }
  };

  const handlePressOut = async () => {
    if (!recorderRef.current || !isRecording) return;
    try {
      setIsRecording(false);
      if (timerRef.current) {
        clearInterval(timerRef.current);
        timerRef.current = null;
      }

      const result = await recorderRef.current.stop();
      if (result.status === 'success' && result.paths.length > 0) {
        const now = new Date();
        const id = `${now.getTime()}_${Math.random().toString(36).slice(2, 7)}`;
        const { localPath, fileSizeBytes } = persistRecordingFile(result.paths[0], id);

        const saved = await insertLocalRecording({
          id,
          title: formatRecordingTitle(now),
          local_path: localPath,
          duration: result.duration,
          sample_rate: 44100,
          file_size_bytes: fileSizeBytes,
          created_at: now.toISOString(),
        });

        setRecordings((prev) => [saved, ...prev]);
        setStatusNote('Saved locally on device. Tap Send to sync.');
      } else {
        throw new Error(result.status === 'error' ? result.message : 'No file generated');
      }
    } catch (e: unknown) {
      const message = e instanceof Error ? e.message : 'Unknown error';
      Alert.alert('Failed to save recording', message);
      setStatusNote('Recording save failed.');
    } finally {
      setDuration(0);
    }
  };

  const handleSend = async (item: LocalRecording) => {
    if (sendingIds[item.id]) return;

    setSendingIds((prev) => ({ ...prev, [item.id]: true }));
    setRecordings((prev) =>
      prev.map((rec) => (rec.id === item.id ? { ...rec, transfer_status: 'sending' } : rec))
    );
    setStatusNote(`Sending "${item.title}" to plugin...`);

    try {
      await updateRecordingTransferStatus(item.id, 'sending');
      await sendRecordingToPlugin(item);
      const sentAt = new Date().toISOString();
      await updateRecordingTransferStatus(item.id, 'sent', sentAt);

      setRecordings((prev) =>
        prev.map((rec) =>
          rec.id === item.id
            ? { ...rec, transfer_status: 'sent', last_sent_at: sentAt }
            : rec
        )
      );
      setStatusNote('Sent to cloud relay. Local copy kept on device.');
    } catch (e: unknown) {
      await updateRecordingTransferStatus(item.id, 'failed').catch(() => undefined);
      setRecordings((prev) =>
        prev.map((rec) => (rec.id === item.id ? { ...rec, transfer_status: 'failed' } : rec))
      );
      const message = e instanceof Error ? e.message : 'Upload failed.';
      setStatusNote('Send failed. Recording is safe on device.');
      Alert.alert('Send Failed', `${message}\n\nYour recording is safely stored locally.`);
    } finally {
      setSendingIds((prev) => {
        const next = { ...prev };
        delete next[item.id];
        return next;
      });
    }
  };

  const handleTogglePlay = async (item: LocalRecording) => {
    if (playingId === item.id) {
      stopPlayback();
      return;
    }

    try {
      stopPlayback();
      if (!audioContextRef.current) {
        audioContextRef.current = new AudioContext();
      }
      const ctx = audioContextRef.current;
      const uri = getLocalFileUri(item.local_path);
      const buffer = await ctx.decodeAudioData(uri);
      const source = ctx.createBufferSource();
      source.buffer = buffer;
      source.connect(ctx.destination);
      source.onEnded = () => {
        if (activeSourceRef.current === source) {
          activeSourceRef.current = null;
          setPlayingId(null);
        }
      };
      activeSourceRef.current = source;
      setPlayingId(item.id);
      source.start();
    } catch (e: unknown) {
      stopPlayback();
      const message = e instanceof Error ? e.message : 'Could not play audio file.';
      Alert.alert('Playback Error', message);
    }
  };

  const handleDelete = (item: LocalRecording) => {
    Alert.alert(
      'Delete Local Take',
      `Remove "${item.title}" from this device?`,
      [
        { text: 'Cancel', style: 'cancel' },
        {
          text: 'Delete',
          style: 'destructive',
          onPress: async () => {
            try {
              if (playingId === item.id) stopPlayback();
              deleteLocalRecordingFile(item.local_path);
              await deleteLocalRecordingRow(item.id);
              setRecordings((prev) => prev.filter((rec) => rec.id !== item.id));
              setStatusNote('Local take deleted.');
            } catch (e: unknown) {
              const message = e instanceof Error ? e.message : 'Delete failed.';
              Alert.alert('Delete Failed', message);
            }
          },
        },
      ]
    );
  };

  const formatTimer = (seconds: number) => {
    const mins = Math.floor(seconds / 60);
    const secs = Math.floor(seconds % 60);
    return `${mins.toString().padStart(2, '0')}:${secs.toString().padStart(2, '0')}`;
  };

  const renderRecordingRow = ({ item }: { item: LocalRecording }) => {
    const status = STATUS_META[item.transfer_status];
    const isSending = Boolean(sendingIds[item.id]);
    const isPlaying = playingId === item.id;
    const sendLabel =
      item.transfer_status === 'sending'
        ? 'Sending'
        : item.transfer_status === 'failed'
          ? 'Retry'
          : item.transfer_status === 'sent'
            ? 'Resend'
            : 'Send';

    return (
      <View className="py-4 border-b border-zinc-800/90 flex-row items-center justify-between gap-3">
        <View className="flex-1 min-w-0">
          <Text className="text-zinc-200 text-sm font-semibold" numberOfLines={1}>
            {item.title}
          </Text>
          <View className="flex-row items-center gap-3 mt-1">
            <Text className="text-zinc-400 text-xs font-mono">
              {formatTimer(item.duration)}
            </Text>
            <Text className="text-zinc-500 text-xs font-mono">
              {formatFileSize(item.file_size_bytes)}
            </Text>
            <View className="flex-row items-center gap-1.5">
              <View className={`w-1.5 h-1.5 rounded-full ${status.dotClass}`} />
              <Text className={`text-[10px] font-mono tracking-wider ${status.textClass}`}>
                {status.label}
              </Text>
            </View>
          </View>
        </View>

        <View className="flex-row items-center gap-2">
          <Pressable
            onPress={() => handleTogglePlay(item)}
            className="px-2.5 py-1.5 rounded border border-zinc-700 active:bg-zinc-800"
          >
            <Text className="text-zinc-200 text-xs font-medium">
              {isPlaying ? 'Stop' : 'Play'}
            </Text>
          </Pressable>

          <Pressable
            onPress={() => handleSend(item)}
            disabled={isSending}
            className={`px-3 py-1.5 rounded active:opacity-80 ${
              isSending
                ? 'bg-zinc-800'
                : item.transfer_status === 'sent'
                  ? 'border border-teal-500/70'
                  : 'bg-teal-500'
            }`}
          >
            <Text
              className={`text-xs font-semibold ${
                isSending
                  ? 'text-zinc-400'
                  : item.transfer_status === 'sent'
                    ? 'text-teal-400'
                    : 'text-[#121212]'
              }`}
            >
              {sendLabel}
            </Text>
          </Pressable>

          <Pressable
            onPress={() => handleDelete(item)}
            disabled={isSending}
            className="px-2 py-1.5 rounded active:bg-zinc-800"
          >
            <Text className={`text-xs ${isSending ? 'text-zinc-700' : 'text-zinc-500'}`}>
              Del
            </Text>
          </Pressable>
        </View>
      </View>
    );
  };

  return (
    <SafeAreaView className="flex-1 bg-[#121212]">
      <View className="flex-1 px-6 pt-4">
        {/* Header strip */}
        <View className="flex-row items-baseline justify-between pb-4 border-b border-zinc-800">
          <Text className="text-zinc-100 text-xl font-bold tracking-tight">VoxSend</Text>
          <Text className="text-zinc-500 text-xs font-mono">
            44.1 kHz · 16-BIT MONO
          </Text>
        </View>

        {/* Capture deck */}
        <View className="items-center py-8 border-b border-zinc-800">
          <Text className="text-zinc-200 text-4xl font-mono tracking-widest mb-6">
            {formatTimer(duration)}
          </Text>

          <Pressable
            onPressIn={handlePressIn}
            onPressOut={handlePressOut}
            className={`w-28 h-28 rounded-full items-center justify-center border-2 ${
              isRecording
                ? 'bg-red-500/20 border-red-500'
                : 'bg-teal-500/15 border-teal-500'
            }`}
          >
            <View
              className={`items-center justify-center ${
                isRecording ? 'w-10 h-10 rounded-md bg-red-500' : 'w-20 h-20 rounded-full bg-teal-500'
              }`}
            >
              {!isRecording && (
                <Text className="text-[#121212] text-xs font-bold tracking-wider uppercase">
                  Hold
                </Text>
              )}
            </View>
          </Pressable>

          <Text className="text-zinc-400 text-xs mt-5 text-center">
            {statusNote}
          </Text>
        </View>

        {/* Local library list */}
        <View className="flex-row items-center justify-between pt-5 pb-2">
          <Text className="text-zinc-400 text-xs font-mono tracking-widest uppercase">
            Local Takes
          </Text>
          <Text className="text-zinc-500 text-xs font-mono">
            {recordings.length} saved
          </Text>
        </View>

        <FlatList
          data={recordings}
          keyExtractor={(item) => item.id}
          renderItem={renderRecordingRow}
          contentContainerStyle={{ paddingBottom: 32 }}
          ListEmptyComponent={
            <View className="py-10 items-center">
              <Text className="text-zinc-500 text-sm">
                No local takes yet. Hold to capture your first hum.
              </Text>
            </View>
          }
        />
      </View>
    </SafeAreaView>
  );
}
