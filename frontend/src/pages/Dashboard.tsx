import { useEffect, useState } from "react";
import { Link, useNavigate } from "react-router-dom";
import { TopNav } from "@/components/medpassport/TopNav";
import { PatientView } from "@/components/medpassport/PatientView";
import { lookupPatient, type Patient } from "@/lib/patientApi";
import {
  clearStoredSessionToken,
  getStoredSessionToken,
  otpBridgeApi,
} from "@/lib/bridgeApi";
import { Button } from "@/components/ui/button";

const Dashboard = () => {
  const navigate = useNavigate();
  const [patient, setPatient] = useState<Patient | null>(null);
  const [expiresAt, setExpiresAt] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    let cancelled = false;

    const loadAuthorizedPatient = async () => {
      const token = getStoredSessionToken();
      if (!token) {
        setError("Unauthorized: complete RFID + PIN + OTP verification first.");
        return;
      }

      try {
        const session = await otpBridgeApi.verifySession(token);
        if (!session.valid) {
          clearStoredSessionToken();
          if (!cancelled) {
            setError("Session expired or invalid. Please re-authenticate.");
          }
          return;
        }
        if (!cancelled) {
          setExpiresAt(session.expires_at ?? null);
        }
      } catch {
        clearStoredSessionToken();
        if (!cancelled) {
          setError("Unable to verify active authentication session.");
        }
        return;
      }

      const res = await lookupPatient(token);
      if (cancelled) return;
      if (res.status === "found") {
        setPatient(res.patient);
      } else if (res.status === "not_found") {
        setError(`No patient profile found for UID ${res.uid}`);
      } else {
        setError(res.message);
      }
    };

    void loadAuthorizedPatient();
    return () => {
      cancelled = true;
    };
  }, []);

  const handleEndSession = async () => {
    const token = getStoredSessionToken();
    if (token) {
      try {
        await otpBridgeApi.logoutSession(token);
      } catch {
        /* ignore */
      }
    }
    clearStoredSessionToken();
    navigate("/");
  };

  return (
    <div className="min-h-screen bg-background">
      <TopNav serverOnline={!error} />
      <main className="pt-24 pb-16 px-4 max-w-3xl mx-auto">
        {patient ? (
          <PatientView patient={patient} sessionExpiresAt={expiresAt} onEnd={handleEndSession} />
        ) : error ? (
          <div className="rounded-2xl bg-card border border-border shadow-card p-8 text-center">
            <p className="text-destructive font-semibold">{error}</p>
            <Button asChild className="mt-4">
              <Link to="/">Back to authentication</Link>
            </Button>
          </div>
        ) : (
          <p className="text-muted-foreground text-center">Verifying session & loading patient…</p>
        )}
      </main>
    </div>
  );
};

export default Dashboard;
