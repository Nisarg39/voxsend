-- =============================================================================
-- VoxSend Ephemeral Relay: Cleanup Policies & Safety TTL Sweep
-- =============================================================================
-- Run this in: Supabase Dashboard -> SQL Editor -> New Query
-- Purpose:
--   1. Confirms DELETE policies exist on both public.audio_memos and
--      storage.objects (bucket_id = 'memos') so the desktop plugin can
--      immediately delete delivered transfers after verified local save.
--   2. Provides a safety TTL cleanup function to purge any undelivered relay
--      files/rows older than a chosen threshold (default: 72 hours), preventing
--      storage cost buildup if the desktop plugin is never opened.
-- =============================================================================

-- 1. Ensure DELETE policies exist for ephemeral relay cleanup (idempotent)
-- -------------------------------------------------------------------------
-- Note: Phase 4 will replace permissive POC policies with auth.uid() = user_id.

DO $$
BEGIN
    IF NOT EXISTS (
        SELECT 1 FROM pg_policies
        WHERE schemaname = 'public'
          AND tablename = 'audio_memos'
          AND cmd = 'DELETE'
    ) THEN
        CREATE POLICY "poc_allow_all_delete"
            ON public.audio_memos FOR DELETE
            USING (true);
    END IF;
END $$;

DO $$
BEGIN
    IF NOT EXISTS (
        SELECT 1 FROM pg_policies
        WHERE schemaname = 'storage'
          AND tablename = 'objects'
          AND cmd = 'DELETE'
          AND policyname = 'poc_allow_delete'
    ) THEN
        CREATE POLICY "poc_allow_delete"
            ON storage.objects FOR DELETE
            USING (bucket_id = 'memos');
    END IF;
END $$;

-- Ensure UPDATE/INSERT keep accepting existing 'uploaded' default while
-- documenting that rows in public.audio_memos represent transient relay jobs.
COMMENT ON TABLE public.audio_memos IS
    'Transient ephemeral relay queue for mobile->plugin WAV transfers. Rows and matching storage objects are deleted immediately by the desktop plugin after verified local save.';

-- 2. Safety TTL Cleanup Function (undelivered transfers only)
-- -----------------------------------------------------------
-- Deletes storage objects and queue rows older than max_age (default 72h).
-- Call manually or schedule via pg_cron below.

CREATE OR REPLACE FUNCTION public.cleanup_stale_relay_memos(
    max_age INTERVAL DEFAULT interval '72 hours'
)
RETURNS TABLE (
    deleted_db_rows INTEGER,
    deleted_storage_objects INTEGER
)
LANGUAGE plpgsql
SECURITY DEFINER
SET search_path = public, storage
AS $$
DECLARE
    v_cutoff TIMESTAMPTZ := now() - max_age;
    v_deleted_storage INTEGER := 0;
    v_deleted_orphans INTEGER := 0;
    v_deleted_rows INTEGER := 0;
BEGIN
    -- Delete storage objects referenced by stale audio_memos rows
    DELETE FROM storage.objects
    WHERE bucket_id = 'memos'
      AND name IN (
          SELECT storage_path
          FROM public.audio_memos
          WHERE created_at < v_cutoff
      );
    GET DIAGNOSTICS v_deleted_storage = ROW_COUNT;

    -- Also catch any orphaned objects in the 'memos' bucket older than max_age
    DELETE FROM storage.objects
    WHERE bucket_id = 'memos'
      AND created_at < v_cutoff;
    GET DIAGNOSTICS v_deleted_orphans = ROW_COUNT;
    v_deleted_storage := v_deleted_storage + v_deleted_orphans;

    -- Delete stale relay queue rows
    DELETE FROM public.audio_memos
    WHERE created_at < v_cutoff;
    GET DIAGNOSTICS v_deleted_rows = ROW_COUNT;

    RETURN QUERY SELECT v_deleted_rows, v_deleted_storage;
END;
$$;

-- 3. Optional pg_cron Schedule (run once if pg_cron extension is enabled)
-- -----------------------------------------------------------------------
-- In Supabase Dashboard -> Database -> Extensions, enable "pg_cron", then run:
--
--   SELECT cron.schedule(
--       'voxsend-relay-ttl-sweep',
--       '0 */6 * * *', -- every 6 hours
--       $$SELECT public.cleanup_stale_relay_memos(interval '72 hours');$$
--   );
--
-- To verify scheduled jobs:
--   SELECT * FROM cron.job;
--
-- To test manually (dry preview first):
--   SELECT id, storage_path, created_at
--   FROM public.audio_memos
--   WHERE created_at < now() - interval '72 hours';
--
--   SELECT * FROM public.cleanup_stale_relay_memos(interval '72 hours');
-- =============================================================================
