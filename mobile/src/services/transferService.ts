import { File } from 'expo-file-system';
import { getLocalFileUri } from '../storage/fileStorage';
import { type LocalRecording } from '../storage/recordingsDb';
import { supabase } from '../utils/supabase';

/**
 * Transfers a locally saved recording to the desktop plugin via the
 * ephemeral Supabase relay (same storage bucket & table insert contract).
 * Generates a unique storage filename per send so re-sending works cleanly.
 */
export async function sendRecordingToPlugin(recording: LocalRecording): Promise<void> {
  const fileUri = getLocalFileUri(recording.local_path);
  const localFile = new File(fileUri);

  if (!localFile.exists) {
    throw new Error('Local audio file is missing on this device.');
  }

  const nonce = Math.random().toString(36).slice(2, 7);
  const fileName = `memo_${Date.now()}_${nonce}.wav`;

  const formData = new FormData();
  formData.append('file', {
    uri: fileUri,
    type: 'audio/wav',
    name: fileName,
  } as unknown as Blob);

  const { data, error } = await supabase.storage
    .from('memos')
    .upload(fileName, formData);

  if (error) throw error;

  const { error: dbError } = await supabase
    .from('audio_memos')
    .insert({
      storage_path: data.path,
      duration: recording.duration,
    });

  if (dbError) throw dbError;
}
