import { open, type DB } from '@op-engineering/op-sqlite';

export type TransferStatus = 'local' | 'sending' | 'sent' | 'failed';

export interface LocalRecording {
  id: string;
  title: string;
  local_path: string;
  duration: number;
  sample_rate: number;
  file_size_bytes: number;
  created_at: string;
  transfer_status: TransferStatus;
  last_sent_at: string | null;
}

export interface NewLocalRecordingInput {
  id: string;
  title: string;
  local_path: string;
  duration: number;
  sample_rate?: number;
  file_size_bytes: number;
  created_at: string;
}

const DB_NAME = 'voxsend.db';

let dbInstance: DB | null = null;
let initialized = false;

function getDb(): DB {
  if (!dbInstance) {
    dbInstance = open({ name: DB_NAME });
  }
  return dbInstance;
}

export async function initRecordingsDb(): Promise<void> {
  if (initialized) return;
  const db = getDb();

  await db.execute(`
    CREATE TABLE IF NOT EXISTS local_recordings (
      id TEXT PRIMARY KEY NOT NULL,
      title TEXT NOT NULL,
      local_path TEXT NOT NULL,
      duration REAL NOT NULL DEFAULT 0,
      sample_rate INTEGER NOT NULL DEFAULT 44100,
      file_size_bytes INTEGER NOT NULL DEFAULT 0,
      created_at TEXT NOT NULL,
      transfer_status TEXT NOT NULL DEFAULT 'local'
        CHECK (transfer_status IN ('local', 'sending', 'sent', 'failed')),
      last_sent_at TEXT
    );
  `);

  initialized = true;
}

export async function insertLocalRecording(
  input: NewLocalRecordingInput
): Promise<LocalRecording> {
  await initRecordingsDb();
  const db = getDb();
  const sampleRate = input.sample_rate ?? 44100;

  await db.execute(
    `INSERT INTO local_recordings
      (id, title, local_path, duration, sample_rate, file_size_bytes, created_at, transfer_status, last_sent_at)
     VALUES (?, ?, ?, ?, ?, ?, ?, 'local', NULL);`,
    [
      input.id,
      input.title,
      input.local_path,
      input.duration,
      sampleRate,
      input.file_size_bytes,
      input.created_at,
    ]
  );

  return {
    id: input.id,
    title: input.title,
    local_path: input.local_path,
    duration: input.duration,
    sample_rate: sampleRate,
    file_size_bytes: input.file_size_bytes,
    created_at: input.created_at,
    transfer_status: 'local',
    last_sent_at: null,
  };
}

export async function listLocalRecordings(): Promise<LocalRecording[]> {
  await initRecordingsDb();
  const db = getDb();
  const result = await db.execute(
    `SELECT id, title, local_path, duration, sample_rate, file_size_bytes, created_at, transfer_status, last_sent_at
     FROM local_recordings
     ORDER BY created_at DESC;`
  );

  const rows = (result.rows ?? []) as unknown as LocalRecording[];
  return rows.map((row) => ({
    ...row,
    duration: Number(row.duration ?? 0),
    sample_rate: Number(row.sample_rate ?? 44100),
    file_size_bytes: Number(row.file_size_bytes ?? 0),
    last_sent_at: row.last_sent_at ?? null,
  }));
}

export async function updateRecordingTransferStatus(
  id: string,
  status: TransferStatus,
  lastSentAt?: string | null
): Promise<void> {
  await initRecordingsDb();
  const db = getDb();

  if (lastSentAt !== undefined) {
    await db.execute(
      `UPDATE local_recordings
       SET transfer_status = ?, last_sent_at = ?
       WHERE id = ?;`,
      [status, lastSentAt, id]
    );
  } else {
    await db.execute(
      `UPDATE local_recordings
       SET transfer_status = ?
       WHERE id = ?;`,
      [status, id]
    );
  }
}

export async function deleteLocalRecordingRow(id: string): Promise<void> {
  await initRecordingsDb();
  const db = getDb();
  await db.execute(`DELETE FROM local_recordings WHERE id = ?;`, [id]);
}
