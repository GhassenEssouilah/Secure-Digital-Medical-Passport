import { useCallback, useEffect, useRef, useState } from "react";
import { Power, Mail, Cpu, Loader2, Info } from "lucide-react";
import { TopNav } from "@/components/medpassport/TopNav";
import { ShieldPulse } from "@/components/medpassport/ShieldPulse";
import { RfidScanner } from "@/components/medpassport/RfidScanner";
import { SecurityBadges } from "@/components/medpassport/SecurityBadges";
import { StepperHeader } from "@/components/medpassport/StepperHeader";
import { PatientView } from "@/components/medpassport/PatientView";
import { HardwareInputCard } from "@/components/medpassport/HardwareInputCard";
import { CircularCountdown } from "@/components/medpassport/CircularCountdown";
import { ParticleBackground } from "@/components/medpassport/ParticleBackground";
import { SystemLog, type LogEntry } from "@/components/medpassport/SystemLog";
import { ProgressBar } from "@/components/medpassport/ProgressBar";
import { LiveBridgePanel } from "@/components/medpassport/LiveBridgePanel";
import { Button } from "@/components/ui/button";
import { lookupPatient, type Patient } from "@/lib/patientApi";
import {
  clearStoredSessionToken,
  getStoredSessionToken,
  otpBridgeApi,
  setStoredSessionToken,
  type BackendEvent,
} from "@/lib/bridgeApi";
import { toast } from "sonner";

type Phase = "idle" | "scanning" | "pin" | "otp" | "access";

const PIN_LEN = 4;
const OTP_LEN = 6;
const EVENT_POLL_MS = 1200;

const ts = () => new Date().toLocaleTimeString("en-GB", { hour12: false });

const eventKey = (ev: BackendEvent) =>
  `${ev.id ?? ""}|${ev.time ?? ""}|${ev.event ?? ""}|${ev.uid ?? ""}|${ev.status ?? ""}|${ev.reason ?? ""}|${ev.detail ?? ""}`;

const normalizeUid = (uid: string | undefined | null) =>
  (uid ?? "").trim().toUpperCase().replace(/[^0-9A-F]/g, "");

const parseProgressDetail = (detail: string | undefined, defaultTotal: number): { count: number; total: number } => {
  const raw = (detail ?? "").trim();
  const m = raw.match(/^(\d+)\s*\/\s*(\d+)$/);
  if (!m) return { count: 0, total: defaultTotal };
  const count = Number(m[1] ?? "0");
  const total = Number(m[2] ?? String(defaultTotal));
  if (!Number.isFinite(count) || !Number.isFinite(total)) return { count: 0, total: defaultTotal };
  return {
    count: Math.max(0, Math.min(12, Math.floor(count))),
    total: Math.max(1, Math.min(12, Math.floor(total))),
  };
};

const Index = () => {
  const [serverOn, setServerOn] = useState(false);
  const [activating, setActivating] = useState(false);
  const [ripple, setRipple] = useState(false);
  const [phase, setPhase] = useState<Phase>("idle");
  const [scannedUid, setScannedUid] = useState<string | null>(null);
  const [pinTotal, setPinTotal] = useState(PIN_LEN);
  const [pinDigits, setPinDigits] = useState(0);
  const [otpTotal, setOtpTotal] = useState(OTP_LEN);
  const [otpDigits, setOtpDigits] = useState(0);
  const [otpResetKey, setOtpResetKey] = useState(0);
  const [otpExpired, setOtpExpired] = useState(false);
  const [otpTtlSeconds, setOtpTtlSeconds] = useState(180);
  const [patient, setPatient] = useState<Patient | null>(null);
  const [sessionExpiresAt, setSessionExpiresAt] = useState<number | null>(null);
  const [accessFlash, setAccessFlash] = useState(false);
  const [sessionStartAt, setSessionStartAt] = useState<number | null>(null);
  const [logs, setLogs] = useState<LogEntry[]>([]);
  const [wipe, setWipe] = useState(false);

  const processedEventsRef = useRef<Set<string>>(new Set());
  const pollTimerRef = useRef<number | null>(null);
  const pinAnimTimerRef = useRef<number | null>(null);
  const pinToOtpTimerRef = useRef<number | null>(null);

  const progress =
    phase === "idle"
      ? serverOn
        ? 10
        : 0
      : phase === "scanning"
        ? 25
        : phase === "pin"
          ? 50
          : phase === "otp"
            ? 75
            : 100;

  const log = useCallback((msg: string) => {
    setLogs((l) => [...l, { ts: ts(), msg }].slice(-120));
  }, []);

  const clearPinFlowTimers = useCallback(() => {
    if (pinAnimTimerRef.current !== null) {
      window.clearInterval(pinAnimTimerRef.current);
      pinAnimTimerRef.current = null;
    }
    if (pinToOtpTimerRef.current !== null) {
      window.clearTimeout(pinToOtpTimerRef.current);
      pinToOtpTimerRef.current = null;
    }
  }, []);

  const fallbackPatient = useCallback((uid: string): Patient => {
    return {
      id: uid,
      uid,
      name: `Patient ${uid}`,
      blood_group: "Unknown",
      allergies: "Not synchronized yet",
      treatments: "Not synchronized yet",
      emergency_notes: "No hospital profile found in Supabase for this UID.",
    };
  }, []);

  const ensurePatient = useCallback(
    async (uid: string, token: string): Promise<Patient> => {
      const normalized = normalizeUid(uid);
      if (!normalized) {
        return fallbackPatient("UNKNOWN");
      }

      const res = await lookupPatient(token);
      if (res.status === "found") {
        return res.patient;
      }
      return fallbackPatient(normalized);
    },
    [fallbackPatient],
  );

  const reset = useCallback(() => {
    clearPinFlowTimers();
    const token = getStoredSessionToken();
    if (token) {
      void otpBridgeApi.logoutSession(token).catch(() => undefined);
    }
    clearStoredSessionToken();
    setWipe(true);
    setTimeout(() => {
      setPhase("idle");
      setScannedUid(null);
      setPatient(null);
      setSessionExpiresAt(null);
      setPinTotal(PIN_LEN);
      setPinDigits(0);
      setOtpTotal(OTP_LEN);
      setOtpDigits(0);
      setOtpExpired(false);
      setSessionStartAt(null);
      setWipe(false);
      log("Session ended and system locked");
    }, 450);
  }, [clearPinFlowTimers, log]);

  const applyBackendEvent = useCallback(
    async (ev: BackendEvent) => {
      const uid = normalizeUid(ev.uid);

      if (ev.event === "uid_scanned") {
        if (ev.status === "scanned" && uid) {
          clearPinFlowTimers();
          setScannedUid(uid);
          setSessionStartAt(Date.now());
          setPinDigits(0);
          setOtpDigits(0);
          setOtpExpired(false);
          setPhase("pin");
          log(`RFID card scanned on STM32: UID=${uid}`);
          log("Enter PIN on STM32");
          return;
        }
        if (ev.status === "unknown_uid") {
          log(`Rejected unregistered RFID UID=${uid || "unknown"}`);
          toast.error("Unregistered RFID card");
          return;
        }
      }

      if (ev.event === "pin_progress" && uid) {
        const parsed = parseProgressDetail(typeof ev.detail === "string" ? ev.detail : "", PIN_LEN);
        const safeTotal = parsed.total > 0 ? parsed.total : PIN_LEN;
        const safeCount = Math.max(0, Math.min(parsed.count, safeTotal));

        if (phase === "idle" || phase === "scanning") {
          clearPinFlowTimers();
          setScannedUid(uid);
          setSessionStartAt(Date.now());
          setPhase("pin");
          setOtpDigits(0);
          setOtpExpired(false);
          log(`RFID detected from STM32: UID=${uid}`);
          log("Enter PIN on STM32");
        }

        setPinTotal(safeTotal);
        setPinDigits(safeCount);
        return;
      }

      if (ev.event === "auth_uid_pin" && uid) {
        if (ev.status === "access_granted") {
          setScannedUid(uid);
          setPinDigits(pinTotal);
          log(`PIN verified for UID=${uid}`);
          return;
        }
        if (ev.status === "access_denied") {
          const reason = ev.reason || "bad_pin";
          setPinDigits(0);
          log(`PIN denied for UID=${uid} (${reason})`);
          toast.error(`PIN denied: ${reason}`);
          setPhase("scanning");
          return;
        }
      }

      if (ev.event === "otp_progress" && uid) {
        const parsed = parseProgressDetail(typeof ev.detail === "string" ? ev.detail : "", OTP_LEN);
        const safeTotal = parsed.total > 0 ? parsed.total : OTP_LEN;
        const safeCount = Math.max(0, Math.min(parsed.count, safeTotal));

        if (phase === "pin" || phase === "scanning" || phase === "idle") {
          setScannedUid(uid);
          setPhase("otp");
        }

        setOtpTotal(safeTotal);
        setOtpDigits(safeCount);
        return;
      }

      if (ev.event === "generate_otp" && uid) {
        if (ev.status === "otp_sent") {
          log("PIN verified on STM32, requesting OTP");

          clearPinFlowTimers();
          setScannedUid(uid);
          setPinDigits((d) => (d > 0 ? d : pinTotal));
          setOtpTotal(OTP_LEN);
          setOtpDigits(0);
          setOtpExpired(false);

          setPhase("otp");
          setOtpResetKey((k) => k + 1);
          log("OTP generated by backend and sent to email");
          toast.success("OTP sent to registered email");
          return;
        }
        if (ev.status === "access_denied") {
          const reason = ev.reason || "otp_send_failed";
          log(`OTP request denied for UID=${uid} (${reason})`);
          toast.error(`OTP request failed: ${reason}`);
          setPhase("scanning");
          return;
        }
      }

      if (ev.event === "verify_otp") {
        clearPinFlowTimers();
        const currentUid = uid || scannedUid || "";
        if (ev.status === "access_granted") {
          log(`OTP verified for UID=${currentUid}`);
          setPinDigits(pinTotal);
          setOtpDigits(otpTotal);
          setAccessFlash(true);
          setTimeout(() => setAccessFlash(false), 900);

          try {
            const session = await otpBridgeApi.claimSession(currentUid);
            setStoredSessionToken(session.token);
            setSessionExpiresAt(session.expires_at);
            const p = await ensurePatient(currentUid, session.token);
            setPatient(p);
            setScannedUid(currentUid);
            setPhase("access");
          } catch {
            log(`Session claim failed for UID=${currentUid}`);
            toast.error("Failed to establish authorized session");
            setPhase("scanning");
          }
          return;
        }

        if (ev.status === "access_denied") {
          setPinDigits(pinTotal);
          setOtpDigits(0);
          const reason = ev.reason || "access_denied";
          log(`OTP denied for UID=${currentUid} (${reason})`);
          toast.error(`OTP denied: ${reason}`);
          if (reason === "wrong_otp") {
            setPhase("otp");
          } else {
            setPhase("scanning");
          }
        }
      }
    },
    [clearPinFlowTimers, ensurePatient, log, otpTotal, phase, pinTotal, scannedUid],
  );

  const pollBackend = useCallback(async () => {
    try {
      const health = await otpBridgeApi.health();
      const ok = health.status === "ok";
      const ttl = Number(health?.otp_ttl_seconds);
      if (Number.isFinite(ttl) && ttl >= 30 && ttl <= 600) {
        setOtpTtlSeconds(ttl);
      }
      setServerOn(ok);
      if (ok && phase === "idle") {
        setPhase("scanning");
      }
    } catch {
      setServerOn(false);
      return;
    }

    try {
      const { events } = await otpBridgeApi.events(120);
      for (const ev of events) {
        const key = eventKey(ev);
        if (processedEventsRef.current.has(key)) {
          continue;
        }
        processedEventsRef.current.add(key);
        await applyBackendEvent(ev);
      }
    } catch (err: unknown) {
      const msg = err instanceof Error ? err.message : "unknown";
      log(`Event polling error: ${msg}`);
    }
  }, [applyBackendEvent, log, phase]);

  const seedEventCache = useCallback(async () => {
    try {
      const { events } = await otpBridgeApi.events(120);
      events.forEach((ev) => processedEventsRef.current.add(eventKey(ev)));
    } catch {
      // ignore
    }
  }, []);

  const handleActivate = useCallback(async () => {
    if (activating) {
      return;
    }

    setActivating(true);
    setRipple(true);
    setTimeout(() => setRipple(false), 1000);
    log("Starting Flask OTP server...");

    try {
      const local = await otpBridgeApi.startFlaskLocal({});
      if (local.running) {
        log(`Flask process running (pid=${local.pid ?? "n/a"})`);
      }
    } catch (err: unknown) {
      const msg = err instanceof Error ? err.message : "error";
      log(`Auto-start endpoint unavailable, checking existing server (${msg})`);
    }

    let ok = false;
    for (let i = 0; i < 10; i++) {
      try {
        const health = await otpBridgeApi.health();
        if (health.status === "ok") {
          ok = true;
          break;
        }
      } catch {
        // wait and retry
      }
      await new Promise((resolve) => setTimeout(resolve, 700));
    }

    if (ok) {
      await seedEventCache();
      setServerOn(true);
      setPhase("scanning");
      log("Flask server is online, waiting STM32 scan events");
      toast.success("Server active");
    } else {
      setServerOn(false);
      log("Unable to reach Flask server");
      toast.error("Server not reachable. Check Flask terminal.");
    }

    setActivating(false);
  }, [activating, log, seedEventCache]);

  useEffect(() => {
    if (!serverOn) {
      if (pollTimerRef.current !== null) {
        window.clearTimeout(pollTimerRef.current);
        pollTimerRef.current = null;
      }
      return;
    }

    let cancelled = false;
    const tick = async () => {
      if (cancelled) {
        return;
      }
      await pollBackend();
      if (!cancelled) {
        pollTimerRef.current = window.setTimeout(tick, EVENT_POLL_MS);
      }
    };

    tick();

    return () => {
      cancelled = true;
      if (pollTimerRef.current !== null) {
        window.clearTimeout(pollTimerRef.current);
        pollTimerRef.current = null;
      }
    };
  }, [pollBackend, serverOn]);

  useEffect(() => {
    if (otpExpired) {
      toast.message("OTP expired");
      log("OTP expired");
    }
  }, [otpExpired, log]);

  useEffect(() => () => clearPinFlowTimers(), [clearPinFlowTimers]);

  const pinStatus =
    pinDigits === 0
      ? "waiting"
      : pinDigits < pinTotal
        ? "receiving"
        : "done";

  const otpStatus =
    otpDigits === 0
      ? "waiting"
      : otpDigits < otpTotal
        ? "receiving"
        : "verifying";

  return (
    <div className="min-h-screen bg-background relative">
      <ParticleBackground intensity={serverOn ? 1.4 : 0.7} />
      <TopNav serverOnline={serverOn} sessionStartAt={sessionStartAt} />
      <ProgressBar value={progress} />

      <main className={`pt-24 pb-20 px-4 flex justify-center ${wipe ? "animate-wipe-out" : ""}`}>
        {phase === "idle" || phase === "scanning" ? (
          <section className="w-full max-w-[480px] animate-slide-up-fade">
            <div className={`rounded-2xl bg-card border border-border shadow-card p-7 space-y-6 ${serverOn ? "active-glow" : ""}`}>
              <p className="text-[11px] font-semibold uppercase tracking-[0.2em] text-muted-foreground text-center">
                Secure Medical Access System
              </p>

              <ShieldPulse rotating={!serverOn} />

              <div className="relative">
                {ripple ? (
                  <span className="absolute inset-0 rounded-md bg-accent/40 animate-ripple pointer-events-none" />
                ) : null}

                <Button
                  onClick={handleActivate}
                  disabled={activating || serverOn}
                  className={`relative w-full h-12 text-base font-semibold press ${serverOn ? "bg-success hover:bg-success text-success-foreground" : ""}`}
                >
                  {activating ? (
                    <>
                      <Loader2 className="h-5 w-5 animate-spin" />
                      Starting Flask server...
                    </>
                  ) : serverOn ? (
                    <>
                      <Power className="h-5 w-5" /> Server Active
                    </>
                  ) : (
                    <>
                      <Power className="h-5 w-5" /> Activate Flask Server
                    </>
                  )}
                </Button>
              </div>

              {phase === "scanning" ? (
                <RfidScanner
                  showDemoButton={false}
                  statusText="Listening for real UID events from STM32 -> ESP32 -> Flask"
                />
              ) : null}

              <div className="pt-2 border-t border-border">
                <SecurityBadges active={serverOn} />
              </div>

              <div className="pt-2">
                <LiveBridgePanel />
              </div>
            </div>
          </section>
        ) : null}

        {phase === "pin" ? (
          <section className="w-full max-w-[480px] animate-slide-up-fade space-y-4">
            <div className="rounded-xl bg-success/10 text-success px-4 py-2.5 text-sm font-semibold text-center">
              Card Detected - Step 1 Complete
            </div>
            <div className="rounded-2xl bg-card border border-border shadow-card p-7 space-y-6 active-glow">
              <StepperHeader current="pin" />
              <div className="flex flex-col items-center gap-3">
                <div className="relative flex h-20 w-20 items-center justify-center rounded-2xl bg-primary/10 text-primary border border-primary/20">
                  <Cpu className="h-10 w-10" strokeWidth={1.8} />
                </div>
                <div className="text-center">
                  <h2 className="text-xl font-bold text-foreground">
                    {pinDigits < pinTotal ? "Enter PIN on STM32" : "PIN Verified on STM32"}
                  </h2>
                  <p className="text-xs text-muted-foreground mt-1 max-w-[320px]">
                    UID: <span className="font-mono">{scannedUid ?? "-"}</span>
                  </p>
                </div>
              </div>
              <HardwareInputCard
                total={pinTotal}
                filled={pinDigits}
                status={pinStatus as "waiting" | "receiving" | "verifying" | "done"}
                statusText={pinDigits < pinTotal ? "PIN digits arriving from STM32..." : "PIN verified by embedded flow"}
              />
              <button type="button" onClick={reset} className="block mx-auto text-xs text-muted-foreground hover:text-foreground">
                Cancel Session
              </button>
            </div>
          </section>
        ) : null}

        {phase === "otp" ? (
          <section className="w-full max-w-[480px] animate-slide-up-fade space-y-4">
            <div className="rounded-xl bg-success/10 text-success px-4 py-2.5 text-sm font-semibold text-center">
              PIN Verified - OTP Step Active
            </div>
            <div className="rounded-2xl bg-card border border-border shadow-card p-7 space-y-6 active-glow">
              <StepperHeader current="otp" />
              <div className="flex flex-col items-center gap-2">
                <div className="relative">
                  <div className="flex h-14 w-14 items-center justify-center rounded-2xl bg-primary/10 text-primary animate-float">
                    <Mail className="h-6 w-6" />
                  </div>
                </div>
                <h2 className="text-xl font-bold text-foreground text-center">
                  Enter OTP on STM32 Device
                </h2>
                <p className="text-xs text-muted-foreground text-center max-w-[340px]">
                  Waiting backend verification for UID <span className="font-mono">{scannedUid ?? "-"}</span>
                </p>
              </div>

              <HardwareInputCard
                total={otpTotal}
                filled={otpDigits}
                status={otpStatus as "waiting" | "receiving" | "verifying" | "done"}
                statusText={otpDigits === 0 ? "Waiting OTP digits from STM32..." : otpDigits < otpTotal ? "OTP digits arriving from STM32..." : "Processing OTP result"}
              />

              <div className="flex items-center justify-between gap-3">
                <div className="flex items-center gap-2">
                  <CircularCountdown
                    seconds={otpTtlSeconds}
                    resetKey={otpResetKey}
                    onExpire={() => setOtpExpired(true)}
                    size={56}
                  />
                  <span className="text-xs text-muted-foreground">Code expires</span>
                </div>
              </div>

              <div className="flex items-center justify-center gap-1.5 text-[10px] text-muted-foreground">
                <Info className="h-3 w-3" />
                OTP is entered on STM32 and verified by Flask
              </div>

              <button type="button" onClick={reset} className="block mx-auto text-xs text-muted-foreground hover:text-foreground">
                Cancel Session
              </button>
            </div>
          </section>
        ) : null}

        {phase === "access" && patient ? (
          <section className={`w-full max-w-3xl ${accessFlash ? "animate-flash-success" : ""}`}>
            <div className="rounded-xl bg-success/10 text-success px-4 py-2.5 text-sm font-semibold text-center mb-4">
              Access Granted - All Steps Verified
            </div>
            <div className="mb-5 rounded-2xl bg-card border border-border shadow-card p-4">
              <StepperHeader current="access" />
            </div>
            <PatientView patient={patient} sessionExpiresAt={sessionExpiresAt} onEnd={reset} />
          </section>
        ) : null}
      </main>

      <SystemLog entries={logs} />
    </div>
  );
};

export default Index;
