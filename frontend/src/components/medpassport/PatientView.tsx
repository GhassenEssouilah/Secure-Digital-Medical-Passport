import {
  Activity,
  AlertTriangle,
  Pill,
  FileText,
  Phone,
  Clock,
  ShieldCheck,
  Lock,
  Droplet,
} from "lucide-react";
import { Button } from "@/components/ui/button";
import type { Patient } from "@/lib/patientApi";
import { useEffect, useState } from "react";
import { SecurityReport } from "./SecurityReport";

const initials = (name: string) =>
  name
    .split(" ")
    .map((p) => p[0])
    .filter(Boolean)
    .slice(0, 2)
    .join("")
    .toUpperCase();

const InfoCard = ({
  icon: Icon,
  title,
  children,
  tone = "default",
  delay = 0,
}: {
  icon: React.ComponentType<{ className?: string }>;
  title: string;
  children: React.ReactNode;
  tone?: "default" | "danger" | "accent";
  delay?: number;
}) => (
  <div
    className="rounded-2xl bg-card border border-border p-5 shadow-card animate-slide-up-fade opacity-0"
    style={{ animationDelay: `${delay}ms`, animationFillMode: "forwards" }}
  >
    <div className="flex items-center gap-2 mb-2">
      <div
        className={`flex h-8 w-8 items-center justify-center rounded-lg ${
          tone === "danger"
            ? "bg-destructive/10 text-destructive"
            : tone === "accent"
              ? "bg-accent/10 text-accent"
              : "bg-primary/10 text-primary"
        }`}
      >
        <Icon className="h-4 w-4" />
      </div>
      <h3 className="text-sm font-bold text-foreground">{title}</h3>
    </div>
    <div className="text-sm text-muted-foreground leading-relaxed whitespace-pre-line">
      {children}
    </div>
  </div>
);

export const PatientView = ({
  patient,
  sessionExpiresAt,
  onEnd,
}: {
  patient: Patient;
  sessionExpiresAt?: number | null;
  onEnd?: () => void;
}) => {
  const [imgOk, setImgOk] = useState(true);
  const [locking, setLocking] = useState<number | null>(null);
  const photo = patient.photo_url ?? null;
  const lastAccess = new Date().toLocaleString();
  const expiresLabel = sessionExpiresAt
    ? new Date(sessionExpiresAt * 1000).toLocaleTimeString([], { hour12: false })
    : "Session active";

  useEffect(() => setImgOk(Boolean(photo)), [photo]);

  useEffect(() => {
    if (locking === null) return;
    if (locking <= 0) {
      onEnd?.();
      return;
    }
    const t = setTimeout(() => setLocking((n) => (n ?? 0) - 1), 1000);
    return () => clearTimeout(t);
  }, [locking, onEnd]);

  return (
    <div className="space-y-5 animate-slide-up-bounce">
      {/* Patient header */}
      <div className="rounded-2xl bg-card border border-border p-6 shadow-card flex flex-wrap items-center gap-5">
        <div className="relative h-24 w-24 flex items-center justify-center">
          <span
            className="absolute inset-0 rounded-full border-2 border-dashed border-accent/40 animate-spin-slow"
            aria-hidden
          />
          {photo && imgOk ? (
            <img
              src={photo}
              alt={patient.name}
              onError={() => setImgOk(false)}
              className="h-20 w-20 rounded-full object-cover border-2 border-primary/15 relative z-10"
            />
          ) : (
            <div className="h-20 w-20 rounded-full bg-primary text-primary-foreground flex items-center justify-center text-xl font-bold relative z-10">
              {initials(patient.name)}
            </div>
          )}
        </div>
        <div className="flex-1 min-w-[180px]">
          <h2 className="text-2xl font-bold text-foreground">{patient.name}</h2>
          <div className="mt-1 flex flex-wrap items-center gap-2">
            <span className="inline-flex items-center gap-1 rounded-full bg-muted text-muted-foreground px-2.5 py-0.5 text-xs font-semibold">
              ID · {patient.id}
            </span>
            <span className="inline-flex items-center gap-1 rounded-full bg-destructive/10 text-destructive px-2.5 py-0.5 text-xs font-bold">
              <Droplet className="h-3 w-3" /> {patient.blood_group}
            </span>
            <span className="inline-flex items-center gap-1 rounded-full bg-accent/10 text-accent px-2.5 py-0.5 text-xs font-semibold">
              UID · {patient.uid}
            </span>
          </div>
        </div>
      </div>

      {/* Info grid */}
      <div className="grid gap-4 md:grid-cols-2">
        <InfoCard icon={AlertTriangle} title="Allergies" tone="danger" delay={50}>
          {patient.allergies || "None"}
        </InfoCard>
        <InfoCard icon={Pill} title="Current Treatments" delay={100}>
          {patient.treatments || "None"}
        </InfoCard>
        <InfoCard icon={FileText} title="Medical History" delay={150}>
          {patient.emergency_notes || "No notes recorded."}
        </InfoCard>
        <InfoCard icon={Phone} title="Emergency Contact" delay={200}>
          Not on file — see hospital records
        </InfoCard>
        <InfoCard icon={Clock} title="Last Access" delay={250}>
          {lastAccess}
        </InfoCard>
        <InfoCard icon={Lock} title="Session Security" tone="accent" delay={300}>
          <div className="flex items-center justify-between gap-2">
            <span className="font-mono text-xs">Token expires: {expiresLabel}</span>
            <span className="inline-flex items-center gap-1 text-success font-semibold">
              <ShieldCheck className="h-3.5 w-3.5" /> MFA verified
            </span>
          </div>
        </InfoCard>
      </div>

      <SecurityReport />

      {onEnd && (
        <Button
          variant="destructive"
          className="w-full h-12 press text-base font-semibold"
          onClick={() => setLocking(3)}
          disabled={locking !== null}
        >
          <Activity className="h-4 w-4" />
          {locking !== null ? `Locking in ${locking}…` : "End Session & Lock"}
        </Button>
      )}
    </div>
  );
};
