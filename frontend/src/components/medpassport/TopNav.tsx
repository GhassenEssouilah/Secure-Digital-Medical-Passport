import { ShieldCheck, ShieldAlert, Clock } from "lucide-react";
import { useEffect, useState } from "react";

export const TopNav = ({
  serverOnline,
  sessionStartAt,
}: {
  serverOnline: boolean;
  sessionStartAt?: number | null;
}) => {
  const [now, setNow] = useState(Date.now());
  useEffect(() => {
    if (!sessionStartAt) return;
    const t = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(t);
  }, [sessionStartAt]);

  const elapsed = sessionStartAt ? Math.floor((now - sessionStartAt) / 1000) : 0;
  const m = Math.floor(elapsed / 60).toString().padStart(2, "0");
  const s = (elapsed % 60).toString().padStart(2, "0");

  return (
    <header className="fixed top-0 inset-x-0 z-40 bg-card/90 backdrop-blur border-b border-border">
      <div className="container flex h-16 items-center justify-between">
        <div className="flex items-center gap-2.5">
          <div className="flex h-9 w-9 items-center justify-center rounded-xl bg-primary text-primary-foreground shadow-soft">
            <ShieldCheck className="h-5 w-5" strokeWidth={2.5} />
          </div>
          <span className="text-lg font-bold tracking-tight text-foreground">MedPassport</span>
        </div>
        <div className="flex items-center gap-2">
          {sessionStartAt && (
            <div className="hidden sm:flex items-center gap-1.5 rounded-full bg-accent/10 text-accent px-3 py-1.5 text-xs font-bold font-mono">
              <Clock className="h-3.5 w-3.5" />
              Session: {m}:{s}
            </div>
          )}
          <div
            className={`flex items-center gap-2 rounded-full px-3.5 py-1.5 text-xs font-semibold transition-colors ${
              serverOnline
                ? "bg-success/10 text-success"
                : "bg-destructive/10 text-destructive"
            }`}
          >
            <span
              className={`inline-block h-2 w-2 rounded-full ${
                serverOnline ? "bg-success animate-pulse" : "bg-destructive"
              }`}
            />
            {serverOnline ? "Online" : "Offline"}
            {serverOnline ? null : <ShieldAlert className="h-3.5 w-3.5" />}
          </div>
        </div>
      </div>
    </header>
  );
};
