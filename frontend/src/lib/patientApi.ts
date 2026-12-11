import { supabase } from "@/integrations/supabase/client";

export type Patient = {
  id: string;
  uid: string;
  name: string;
  blood_group: string;
  allergies: string;
  treatments: string;
  emergency_notes: string;
  photo_url?: string | null;
};

export type LookupResult =
  | { status: "found"; patient: Patient }
  | { status: "not_found"; uid: string }
  | { status: "error"; message: string };

/**
 * Calls the authenticated /patient Edge Function using a backend-signed
 * session bearer token. Raw UID lookups without an active session are rejected.
 */
export async function lookupPatient(sessionToken: string): Promise<LookupResult> {
  if (!sessionToken || !sessionToken.trim()) {
    return { status: "error", message: "Authentication session token required." };
  }

  if (!supabase) {
    return { status: "error", message: "Supabase client is not configured (.env missing)." };
  }

  const { data, error } = await supabase.functions.invoke("patient", {
    headers: {
      Authorization: `Bearer ${sessionToken.trim()}`,
    },
    body: {},
  });

  if (error) {
    try {
      const body = await (error as { context?: { json?: () => Promise<unknown> } }).context?.json?.();
      if (body && typeof body === "object" && "status" in body) {
        return body as LookupResult;
      }
    } catch {
      /* ignore */
    }
    return { status: "error", message: error.message };
  }

  return data as LookupResult;
}
