import { useMemo, useState } from "react";
import { Activity } from "lucide-react";
import { Button } from "@/components/ui/button";
import { otpBridgeApi, getFlaskBaseUrl } from "@/lib/bridgeApi";

type StatusTone = "idle" | "ok" | "err";

const toneClass: Record<StatusTone, string> = {
  idle: "bg-muted text-muted-foreground",
  ok: "bg-success/10 text-success",
  err: "bg-destructive/10 text-destructive",
};

const shortJson = (value: unknown) => {
  try {
    return JSON.stringify(value, null, 2);
  } catch {
    return String(value);
  }
};

export const LiveBridgePanel = () => {
  const [busy, setBusy] = useState(false);
  const [healthTone, setHealthTone] = useState<StatusTone>("idle");
  const [healthLabel, setHealthLabel] = useState("Not checked");
  const [lastReply, setLastReply] = useState<unknown>(null);

  const base = useMemo(() => getFlaskBaseUrl(), []);

  const checkHealth = async () => {
    setBusy(true);
    try {
      const res = await otpBridgeApi.health();
      setLastReply(res);
      setHealthTone("ok");
      setHealthLabel("Flask reachable");
    } catch (e: unknown) {
      const err = e as { payload?: unknown; message?: string };
      setLastReply(err?.payload ?? err?.message ?? "health request failed");
      setHealthTone("err");
      setHealthLabel("Flask not reachable");
    } finally {
      setBusy(false);
    }
  };

  return (
    <div className="rounded-2xl bg-card border border-border shadow-card p-6 space-y-4">
      <div className="flex items-center justify-between gap-3">
        <div>
          <p className="text-[11px] font-semibold uppercase tracking-[0.2em] text-muted-foreground">
            Backend Connectivity
          </p>
          <p className="text-sm text-muted-foreground">
            Read-only Flask health check (authentication must occur via STM32 hardware)
          </p>
        </div>
        <span className={`text-xs font-semibold px-3 py-1.5 rounded-full ${toneClass[healthTone]}`}>
          {healthLabel}
        </span>
      </div>

      <div className="text-xs text-muted-foreground terminal">
        Flask URL: <span className="text-foreground">{base}</span>
      </div>

      <div className="flex flex-wrap gap-2">
        <Button type="button" onClick={checkHealth} disabled={busy}>
          <Activity className="h-4 w-4" /> Check Health
        </Button>
      </div>

      <div className="rounded-xl border border-border bg-muted/40 p-3">
        <p className="text-xs font-semibold text-muted-foreground mb-2">Last Server Response</p>
        <pre className="terminal text-xs overflow-auto whitespace-pre-wrap break-all">
          {lastReply ? shortJson(lastReply) : "No response yet"}
        </pre>
      </div>
    </div>
  );
};
