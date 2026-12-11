CREATE TABLE public.patients (
  id TEXT PRIMARY KEY,
  uid TEXT UNIQUE NOT NULL,
  name TEXT NOT NULL,
  blood_group TEXT NOT NULL,
  allergies TEXT NOT NULL DEFAULT 'None',
  treatments TEXT NOT NULL DEFAULT 'None',
  emergency_notes TEXT NOT NULL DEFAULT '',
  created_at TIMESTAMPTZ NOT NULL DEFAULT now()
);

ALTER TABLE public.patients ENABLE ROW LEVEL SECURITY;

-- Deny all direct anon/public reads; only authenticated service-role Edge Functions
-- (after verifying the backend-signed session token) may access patient records.
REVOKE ALL ON public.patients FROM anon, public;

CREATE INDEX idx_patients_uid ON public.patients(uid);
