// Authenticated /patient Edge Function
// Requires Authorization: Bearer <HMAC-signed session token issued by Flask backend>
// Never accepts a raw UID without a verified session token.

import { createClient } from "https://esm.sh/@supabase/supabase-js@2.45.0";

const allowedOrigin = Deno.env.get("ALLOWED_ORIGIN") ?? "http://localhost:8080";
const corsHeaders = {
  "Access-Control-Allow-Origin": allowedOrigin,
  "Access-Control-Allow-Headers": "authorization, x-client-info, apikey, content-type",
  "Access-Control-Allow-Methods": "POST, OPTIONS",
};

function b64UrlToBytes(input: string): Uint8Array {
  const b64 = input.replace(/-/g, "+").replace(/_/g, "/") + "=".repeat((4 - (input.length % 4)) % 4);
  const bin = atob(b64);
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
  return bytes;
}

function timingSafeEqual(a: Uint8Array, b: Uint8Array): boolean {
  if (a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
  return diff === 0;
}

async function verifySessionToken(
  token: string,
  secret: string,
): Promise<{ uid: string; jti: string; exp: number } | null> {
  const parts = token.trim().split(".");
  if (parts.length !== 2) return null;
  const [bodyB64, sigB64] = parts;

  const key = await crypto.subtle.importKey(
    "raw",
    new TextEncoder().encode(secret),
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"],
  );
  const expectedSig = new Uint8Array(
    await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(bodyB64)),
  );
  const providedSig = b64UrlToBytes(sigB64);
  if (!timingSafeEqual(expectedSig, providedSig)) return null;

  try {
    const payload = JSON.parse(new TextDecoder().decode(b64UrlToBytes(bodyB64)));
    if (!payload || typeof payload !== "object") return null;
    if (typeof payload.uid !== "string" || !payload.uid) return null;
    if (typeof payload.exp !== "number" || payload.exp <= Math.floor(Date.now() / 1000)) return null;
    return {
      uid: payload.uid.trim().toUpperCase(),
      jti: String(payload.jti ?? ""),
      exp: payload.exp,
    };
  } catch {
    return null;
  }
}

Deno.serve(async (req) => {
  if (req.method === "OPTIONS") {
    return new Response("ok", { headers: corsHeaders });
  }

  if (req.method !== "POST") {
    return new Response(
      JSON.stringify({ status: "error", message: "Method not allowed" }),
      { status: 405, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  }

  const sessionSecret = Deno.env.get("SESSION_SECRET") ?? "";
  if (!sessionSecret) {
    return new Response(
      JSON.stringify({ status: "error", message: "Server session secret not configured" }),
      { status: 500, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  }

  const authHeader = req.headers.get("Authorization") ?? "";
  const token = authHeader.toLowerCase().startsWith("bearer ") ? authHeader.slice(7).trim() : "";
  if (!token) {
    return new Response(
      JSON.stringify({ status: "error", message: "Missing bearer session token" }),
      { status: 401, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  }

  const verified = await verifySessionToken(token, sessionSecret);
  if (!verified) {
    return new Response(
      JSON.stringify({ status: "error", message: "Invalid or expired session token" }),
      { status: 401, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  }

  try {
    const supabase = createClient(
      Deno.env.get("SUPABASE_URL")!,
      Deno.env.get("SUPABASE_SERVICE_ROLE_KEY")!,
    );

    const { data: patient, error } = await supabase
      .from("patients")
      .select("id, uid, name, blood_group, allergies, treatments, emergency_notes")
      .eq("uid", verified.uid)
      .maybeSingle();

    if (error) {
      return new Response(
        JSON.stringify({ status: "error", message: "Database lookup failed" }),
        { status: 500, headers: { ...corsHeaders, "Content-Type": "application/json" } },
      );
    }

    if (!patient) {
      return new Response(
        JSON.stringify({ status: "not_found", uid: verified.uid }),
        { status: 404, headers: { ...corsHeaders, "Content-Type": "application/json" } },
      );
    }

    let photo_url: string | null = null;
    const { data: signed } = await supabase.storage
      .from("patient-photos")
      .createSignedUrl(`${patient.id}.jpeg`, 120);
    if (signed?.signedUrl) {
      photo_url = signed.signedUrl;
    }

    return new Response(
      JSON.stringify({ status: "found", patient: { ...patient, photo_url } }),
      { status: 200, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  } catch {
    return new Response(
      JSON.stringify({ status: "error", message: "Request processing failed" }),
      { status: 400, headers: { ...corsHeaders, "Content-Type": "application/json" } },
    );
  }
});
