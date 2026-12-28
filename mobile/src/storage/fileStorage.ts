import { Directory, File, Paths } from 'expo-file-system';

const RECORDINGS_DIR_NAME = 'recordings';

function normalizeFileUri(path: string): string {
  return path.startsWith('file://') ? path : `file://${path}`;
}

export function ensureRecordingsDirectory(): Directory {
  const dir = new Directory(Paths.document, RECORDINGS_DIR_NAME);
  if (!dir.exists) {
    dir.create({ intermediates: true, idempotent: true });
  }
  return dir;
}

export function persistRecordingFile(rawPath: string, id: string): {
  localPath: string;
  fileSizeBytes: number;
} {
  const recordingsDir = ensureRecordingsDirectory();
  const sourceUri = normalizeFileUri(rawPath);
  const sourceFile = new File(sourceUri);
  const destinationFile = new File(recordingsDir, `voxsend_${id}.wav`);

  if (!sourceFile.exists) {
    throw new Error('Recorded audio file could not be found on device.');
  }

  try {
    if (destinationFile.exists) {
      destinationFile.delete();
    }
    sourceFile.move(destinationFile);
    return {
      localPath: destinationFile.uri,
      fileSizeBytes: destinationFile.size ?? 0,
    };
  } catch {
    // Fallback if file is already in persistent document storage and cannot be moved
    return {
      localPath: sourceFile.uri,
      fileSizeBytes: sourceFile.size ?? 0,
    };
  }
}

export function deleteLocalRecordingFile(localPath: string): void {
  const file = new File(normalizeFileUri(localPath));
  if (file.exists) {
    file.delete();
  }
}

export function getLocalFileUri(localPath: string): string {
  return normalizeFileUri(localPath);
}

export function formatRecordingTitle(date: Date): string {
  const month = date.toLocaleString('en-US', { month: 'short' });
  const day = date.getDate().toString().padStart(2, '0');
  const hours = date.getHours().toString().padStart(2, '0');
  const minutes = date.getMinutes().toString().padStart(2, '0');
  const seconds = date.getSeconds().toString().padStart(2, '0');
  return `Take ${month} ${day} · ${hours}:${minutes}:${seconds}`;
}

export function formatFileSize(bytes: number): string {
  if (!bytes || bytes <= 0) return '0 KB';
  if (bytes < 1024 * 1024) {
    return `${Math.max(1, Math.round(bytes / 1024))} KB`;
  }
  return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
}
