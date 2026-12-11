-- Keep patient-photos private (no public bucket or anonymous object read policy).
INSERT INTO storage.buckets (id, name, public)
VALUES ('patient-photos', 'patient-photos', false)
ON CONFLICT (id) DO UPDATE SET public = false;
